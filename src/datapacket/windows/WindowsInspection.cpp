#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <datapacket/windows/WindowsInspection.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
namespace salix::datapacket::windows {
namespace {
class Handle {
public:
    explicit Handle(HANDLE h=INVALID_HANDLE_VALUE):h_(h){}
    ~Handle(){if(h_!=INVALID_HANDLE_VALUE)CloseHandle(h_);}
    bool valid() const noexcept{return h_!=INVALID_HANDLE_VALUE;}
    HANDLE get() const noexcept{return h_;}
private:HANDLE h_;
};
bool safe_root(const std::wstring& path) {
    if(path.size()<4||path.size()>500||path[1]!=L':'||path[2]!=L'\\'||
       path.find(L"..")!=std::wstring::npos||path.find_first_of(L"\r\n\0",0,3)!=std::wstring::npos)
        return false;
    // Refuse any reparse point in the chosen path; parent directories must
    // already exist. This is not a cross-user hardening guarantee.
    std::wstring segment=path.substr(0,3);
    for(std::size_t i=3;i<=path.size();++i) {
        if(i!=path.size()&&path[i]!=L'\\')continue;
        if(i>3)segment=path.substr(0,i);
        DWORD attrs=GetFileAttributesW(segment.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES ||
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT)!=0 ||
           (attrs & FILE_ATTRIBUTE_DIRECTORY)==0)return false;
    }
    return true;
}
bool token_ok(const std::string& t) {
    if(t.size()!=32)return false;
    for(char c:t)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;
    return true;
}
std::wstring file_for(const std::wstring& root,const std::string& token) {
    return root+L"\\"
        +std::wstring(token.begin(),token.end())+L".quarantine";
}
}
WindowsQuarantine::WindowsQuarantine(std::wstring trusted_root)
    :root_(std::move(trusted_root)) {
    // Directory must be explicitly provisioned by the owner; no silent
    // creation anywhere in a repository or inherited untrusted path.
    valid_=safe_root(root_);
}
bool WindowsQuarantine::stage(const std::vector<std::uint8_t>& data,
                              std::string& token) {
    if(!valid_||data.empty()||data.size()>MaxItemBytes)return false;
    const char* hex="0123456789abcdef";
    for(int attempt=0;attempt<4;++attempt) {
        std::array<unsigned char,16> random{};
        if(BCryptGenRandom(nullptr,random.data(),
            static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)!=0)
            return false;
        std::string name;name.reserve(32);
        for(auto b:random){name.push_back(hex[b>>4]);name.push_back(hex[b&15]);}
        const std::wstring path=file_for(root_,name);
        Handle file(CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,
            nullptr,CREATE_NEW,
            FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_NOT_CONTENT_INDEXED|
            FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!file.valid()) {
            if(GetLastError()==ERROR_FILE_EXISTS||GetLastError()==ERROR_ALREADY_EXISTS)
                continue;
            return false;
        }
        DWORD written=0;
        const bool okay=WriteFile(file.get(),data.data(),
                        static_cast<DWORD>(data.size()),&written,nullptr)!=FALSE &&
                        written==data.size()&&FlushFileBuffers(file.get())!=FALSE;
        if(!okay){
            // Do not release a partial file; retain it in quarantine for
            // manual remediation (not a valid token).
            return false;
        }
        token=std::move(name);
        return true;
    }
    return false;
}
bool WindowsQuarantine::read_immutable(const std::string& token,
                                       std::vector<std::uint8_t>& data) {
    if(!valid_||!token_ok(token))return false;
    const std::wstring path=file_for(root_,token);
    Handle file(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                            OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!file.valid())return false;
    FILE_ATTRIBUTE_TAG_INFO info{};
    if(!GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,
                                     &info,sizeof(info)) ||
       (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)!=0)return false;
    LARGE_INTEGER length{};
    if(!GetFileSizeEx(file.get(),&length)||length.QuadPart<1||
       length.QuadPart>MaxItemBytes)return false;
    std::vector<std::uint8_t> candidate(static_cast<std::size_t>(length.QuadPart));
    DWORD read=0;
    if(!ReadFile(file.get(),candidate.data(),static_cast<DWORD>(candidate.size()),
                 &read,nullptr)||read!=candidate.size())return false;
    data=std::move(candidate);return true;
}
ScanResult classify_amsi_result(AMSI_RESULT value) noexcept {
    if(AmsiResultIsMalware(value) ||
       (value>=AMSI_RESULT_BLOCKED_BY_ADMIN_START &&
        value<=AMSI_RESULT_BLOCKED_BY_ADMIN_END))
        return ScanResult::Malicious;
    if(value==AMSI_RESULT_CLEAN||value==AMSI_RESULT_NOT_DETECTED)
        return ScanResult::Clean; // Negative result, NOT proof of provider identity.
    return ScanResult::Error; // Provider-specific nonzero risk: hold.
}
AmsiScanner::AmsiScanner() {
    if(FAILED(AmsiInitialize(L"SalixNanshe.DataPacket.Quarantine",&context_)))
        context_=nullptr;
}
AmsiScanner::~AmsiScanner(){if(context_)AmsiUninitialize(context_);}
ScanEvidence AmsiScanner::scan(const std::vector<std::uint8_t>& bytes) {
    ScanEvidence evidence;
    evidence.provider="Windows.AMSI";
    evidence.version="AMSI.API.v1"; // Not the installed AV signature version.
    if(!context_||bytes.empty()||bytes.size()>MaxItemBytes)return evidence;
    // AMSI's documented AmsiScanBuffer signature takes mutable PVOID,
    // despite the buffer being input-only. Use an isolated bounded copy so
    // neither a provider nor the Windows API can mutate the caller's bytes.
    std::vector<std::uint8_t> scan_buffer(bytes);
    AMSI_RESULT result=AMSI_RESULT_NOT_DETECTED;
    const auto hr=AmsiScanBuffer(context_,scan_buffer.data(),
         static_cast<ULONG>(scan_buffer.size()),L"PassiveQuarantine",
         nullptr,&result);
    if(FAILED(hr)){evidence.result=ScanResult::Error;return evidence;}
    evidence.result=classify_amsi_result(result);
    return evidence;
}
} // namespace
#endif
