// Operator-owned private checkpoint IO, fixed directory, CREATE_NEW.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <platform/windows/NansheCheckpointStore.h>
#include <core/ConversationCheckpoint.h>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace {
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE value) noexcept:h(value){}
    ~Handle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
    bool valid() const noexcept {return h!=INVALID_HANDLE_VALUE;}
};
bool final_directory(const std::wstring& path,std::wstring& out) {
    if(path.empty()||path.size()>4096)return false;
    Handle handle(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
        nullptr,OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!handle.valid())return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(handle.h,&info) ||
       (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)==0 ||
       (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)!=0)
        return false;
    const DWORD need=GetFinalPathNameByHandleW(handle.h,nullptr,0,
        FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(need==0||need>32768)return false;
    std::wstring result(static_cast<std::size_t>(need),L'\0');
    const DWORD written=GetFinalPathNameByHandleW(handle.h,result.data(),need,
        FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    if(written==0||written>=need)return false;
    result.resize(static_cast<std::size_t>(written));
    while(result.size()>7 && result.back()==L'\\')result.pop_back();
    out=std::move(result);
    return true;
}
bool same_or_under(const std::wstring& parent,
                   const std::wstring& child) noexcept {
    if(parent.empty()||child.size()<parent.size())return false;
    const int prefix=static_cast<int>(parent.size());
    if(CompareStringOrdinal(parent.c_str(),prefix,child.c_str(),prefix,TRUE)
       !=CSTR_EQUAL)return false;
    return child.size()==parent.size() ||
           parent.back()==L'\\' || child[parent.size()]==L'\\';
}
bool valid_id(std::wstring_view id) noexcept {
    if(id.empty()||id.size()>48)return false;
    for(wchar_t c:id) {
        if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
             (c>=L'0'&&c<=L'9')||c==L'_'||c==L'-'))return false;
    }
    return true;
}
std::wstring file_path(const std::wstring& root,
                       const std::wstring& id) {
    std::wstring path=root;
    if(path.back()!=L'\\'&&path.back()!=L'/')path+=L'\\';
    path+=id;
    path+=L".nshc";
    return path;
}
} // namespace

namespace nanshe::platform::windows {
bool checkpoint_storage_allowed(const std::wstring& source_root,
                                const std::wstring& checkpoint_root) {
    std::wstring source,checkpoint;
    if(!final_directory(source_root,source) ||
       !final_directory(checkpoint_root,checkpoint))return false;
    // Prevent accidental check-in and keeping source under writable store.
    if(same_or_under(source,checkpoint) ||
       same_or_under(checkpoint,source))return false;
    return true;
}
bool save_conversation_checkpoint(const std::wstring& source_root,
                                  const std::wstring& checkpoint_root,
                                  const std::wstring& id,
                                  const nanshe::core::ConversationHistory& history) {
    if(!valid_id(id) ||
       !checkpoint_storage_allowed(source_root,checkpoint_root))return false;
    std::string bytes;
    if(!nanshe::core::encode_conversation_checkpoint(history,bytes) ||
       bytes.empty()||bytes.size()>8192)return false;
    const std::wstring name=file_path(checkpoint_root,id);
    Handle file(CreateFileW(name.c_str(),GENERIC_WRITE,0,nullptr,
        CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    if(!file.valid())return false;
    DWORD count=0;
    if(!WriteFile(file.h,bytes.data(),static_cast<DWORD>(bytes.size()),
                  &count,nullptr) || count!=bytes.size())return false;
    return FlushFileBuffers(file.h)!=0;
}
bool load_conversation_checkpoint(const std::wstring& source_root,
                                  const std::wstring& checkpoint_root,
                                  const std::wstring& id,
                                  nanshe::core::ConversationHistory& history) {
    if(!valid_id(id) ||
       !checkpoint_storage_allowed(source_root,checkpoint_root))return false;
    const std::wstring name=file_path(checkpoint_root,id);
    Handle file(CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!file.valid())return false;
    BY_HANDLE_FILE_INFORMATION info{};
    if(!GetFileInformationByHandle(file.h,&info) ||
       (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT|
                                 FILE_ATTRIBUTE_DIRECTORY))!=0)return false;
    LARGE_INTEGER size{};
    if(!GetFileSizeEx(file.h,&size) || size.QuadPart<11 ||
       size.QuadPart>8192)return false;
    std::string data(static_cast<std::size_t>(size.QuadPart),'\0');
    DWORD count=0;
    if(!ReadFile(file.h,data.data(),static_cast<DWORD>(data.size()),
                 &count,nullptr) || count!=data.size())return false;
    return nanshe::core::decode_conversation_checkpoint(data,history);
}
} // namespace nanshe::platform::windows
