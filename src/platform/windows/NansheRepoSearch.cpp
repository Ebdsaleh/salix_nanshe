// Bounded operator-selected local repository discovery and cited evidence.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <platform/windows/NansheRepoSearch.h>
#include <platform/windows/NansheLocalReadCore.h>
#include <algorithm>
#include <cstddef>
#include <cwctype>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr std::size_t MaxFolders = 96;
constexpr std::size_t MaxFiles = 512;
constexpr std::size_t MaxDepth = 5;
constexpr std::size_t MaxEvidence = 700;
struct SearchState {
    const std::wstring& root;
    std::size_t dirs = 0;
    std::size_t files = 0;
    bool truncated = false;
    // Collect a bounded set before reading contents. Searching docs first
    // previously mistook a sentence *about* a function for its definition.
    std::vector<std::wstring> code_candidates;
    std::vector<std::wstring> text_candidates;
};
struct Entry {
    std::wstring name;
    DWORD attrs = 0;
    DWORD high = 0;
    DWORD low = 0;
};
bool is_dots(const std::wstring& name) noexcept {
    return name == L"." || name == L"..";
}
bool safe_component(const std::wstring& name) {
    if(name.empty() || name.size()>120 ||
       name.back()==L'.' || name.back()==L' ') return false;
    for(wchar_t c:name) {
        if(c<0x20 || c==0x7f || c==L'\\' ||
           c==L'/' || c==L':' || c==L'|' ||
           c==L'<' || c==L'>' || c==L'"') return false;
    }
    return true;
}
std::wstring lower(std::wstring text) {
    for (wchar_t& c : text) c = static_cast<wchar_t>(std::towlower(c));
    return text;
}
bool skip_dir(const std::wstring& name) {
    const auto value = lower(name);
    return value == L".git" || value == L".vs" || value == L"out" ||
        value == L"vendor" || value == L"node_modules" ||
        value == L"build" || value == L"cmakefiles" ||
        value == L".venv" || value == L"venv" ||
        value == L".cache" || value == L"__pycache__";
}
bool readable_extension(const std::wstring& name) {
    const auto period = name.rfind(L'.');
    if(period == std::wstring::npos) return false;
    const auto ext = lower(name.substr(period));
    return ext == L".h" || ext == L".hpp" || ext == L".c" ||
           ext == L".cc" || ext == L".cpp" || ext == L".md" ||
           ext == L".txt" || ext == L".py" || ext == L".lua" ||
           ext == L".cmake" || ext == L".bat" || ext == L".yaml" ||
           ext == L".yml" || ext == L".json";
}
bool source_extension(const std::wstring& name) {
    const auto period = name.rfind(L'.');
    if(period == std::wstring::npos) return false;
    const auto ext = lower(name.substr(period));
    return ext == L".h" || ext == L".hpp" || ext == L".c" ||
           ext == L".cc" || ext == L".cpp" || ext == L".py" ||
           ext == L".lua" || ext == L".cmake" || ext == L".bat";
}
bool root_is_plain_directory(const std::wstring& root) {
    if(root.empty() || root.size() > 4096) return false;
    HANDLE h=CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if(h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool valid=GetFileInformationByHandle(h,&info)!=0 &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)!=0 &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)==0;
    CloseHandle(h);
    return valid;
}
bool entry_order(const Entry& a,const Entry& b) {
    return lower(a.name)<lower(b.name);
}
bool source_order(const std::wstring& a,const std::wstring& b) {
    // Prefer real project source over fixtures, scripts or documentation.
    const bool a_src=a.rfind(L"src\\",0)==0;
    const bool b_src=b.rfind(L"src\\",0)==0;
    if(a_src!=b_src) return a_src;
    return lower(a)<lower(b);
}
std::wstring base_name_without_extension(const std::wstring& path) {
    const auto slash=path.find_last_of(L'\\');
    const auto dot=path.find_last_of(L'.');
    const std::size_t start=slash==std::wstring::npos?0:slash+1;
    const std::size_t end=dot==std::wstring::npos||dot<start?
        path.size():dot;
    return lower(path.substr(start,end-start));
}
bool ranked_source_order(const std::wstring& a,const std::wstring& b,
                         const std::wstring& class_name) {
    if(!class_name.empty()) {
        const bool a_named=base_name_without_extension(a)==class_name;
        const bool b_named=base_name_without_extension(b)==class_name;
        if(a_named!=b_named)return a_named;
    }
    return source_order(a,b);
}
void scan(SearchState& state, const std::wstring& relative,
          std::size_t depth) {
    if(state.truncated) return;
    if(depth>MaxDepth || state.dirs>=MaxFolders) {
        state.truncated=true; return;
    }
    ++state.dirs;
    std::wstring dir=state.root;
    if(!dir.empty() && dir.back()!=L'\\' && dir.back()!=L'/')
        dir+=L'\\';
    dir+=relative;
    const std::wstring pattern=dir+L"\\*";
    WIN32_FIND_DATAW data{};
    HANDLE search=FindFirstFileW(pattern.c_str(),&data);
    if(search==INVALID_HANDLE_VALUE) return;
    std::vector<Entry> files,folders;
    constexpr std::size_t MaxEntriesPerDirectory=2048;
    std::size_t visited_entries=0;
    do {
        if(++visited_entries>MaxEntriesPerDirectory) {
            state.truncated=true;break;
        }
        const std::wstring name=data.cFileName;
        if(is_dots(name) || !safe_component(name) ||
           (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            continue;
        Entry e{name,data.dwFileAttributes,data.nFileSizeHigh,data.nFileSizeLow};
        if(e.attrs & FILE_ATTRIBUTE_DIRECTORY) {
            if(!skip_dir(name)) folders.push_back(std::move(e));
        } else if(readable_extension(name)) {
            files.push_back(std::move(e));
        }
    } while(FindNextFileW(search,&data));
    FindClose(search);
    std::sort(files.begin(),files.end(),entry_order);
    std::sort(folders.begin(),folders.end(),entry_order);
    for(const auto& file:files) {
        if(state.files>=MaxFiles) {state.truncated=true;return;}
        ++state.files;
        const unsigned long long length =
            (static_cast<unsigned long long>(file.high)<<32) | file.low;
        if(length>65536) continue;
        std::wstring rel=relative;
        if(!rel.empty())rel+=L'\\';
        rel+=file.name;
        if(source_extension(file.name))
            state.code_candidates.push_back(std::move(rel));
        else
            state.text_candidates.push_back(std::move(rel));
    }
    for(const auto& folder:folders) {
        if(state.truncated)return;
        std::wstring rel=relative;
        if(!rel.empty())rel+=L'\\';
        rel+=folder.name;
        scan(state,rel,depth+1);
    }
}
} // namespace

namespace nanshe::platform::windows {
RepositoryEvidence search_local_repository(const std::wstring& allowed_root,
                                           const std::wstring& literal) {
    if(!root_is_plain_directory(allowed_root) ||
       literal.empty() || literal.size()>96) return {2,{}};
    for(wchar_t c:literal) {
        if(c<0x20 || c>0x7e) return {2,{}};
    }
    SearchState state{allowed_root};
    scan(state,L"",0);
    // A cap hit means the candidate set is incomplete: do not claim the
    // first match is the best one or that the repository was fully searched.
    if(state.truncated) return {7,{}};
    std::wstring class_name;
    const auto separator=literal.find(L"::");
    if(separator!=std::wstring::npos && separator>0) {
        class_name=lower(literal.substr(0,separator));
        for(wchar_t c:class_name) {
            if(!((c>=L'a'&&c<=L'z')||(c>=L'0'&&c<=L'9')||
                 c==L'_')) {class_name.clear();break;}
        }
    }
    std::sort(state.code_candidates.begin(),state.code_candidates.end(),
              [&class_name](const std::wstring& a,const std::wstring& b) {
                  return ranked_source_order(a,b,class_name);
              });
    std::sort(state.text_candidates.begin(),state.text_candidates.end(),
              source_order);
    const auto find_first=[&](const std::vector<std::wstring>& candidates)
        -> RepositoryEvidence {
        for(const auto& rel:candidates) {
            const auto excerpt =
                nanshe::platform::windows::collect_local_evidence(
                    state.root,rel,literal);
            if(excerpt.status==0 && !excerpt.source_lines.empty() &&
               excerpt.source_lines.size()<=MaxEvidence)
                return {0,excerpt.source_lines};
        }
        return {6,{}};
    };
    const auto source=find_first(state.code_candidates);
    if(source.status==0) return source;
    return find_first(state.text_candidates);
}
}
