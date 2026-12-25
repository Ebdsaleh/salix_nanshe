#include "WinLaunch.h"
#include <filesystem>

namespace interop::win {
namespace {
struct Attributes {
    Bytes data;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    Attributes() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        NSH_LOCAL_CHECK(size > 0 && size <= 65536);
        data.resize(size);
        list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(data.data());
        NSH_LOCAL_CHECK(InitializeProcThreadAttributeList(list, 1, 0, &size) != 0);
    }
    ~Attributes() { DeleteProcThreadAttributeList(list); }
};
Handle duplicate(HANDLE process, DWORD rights, bool inherit) {
    HANDLE result = nullptr;
    NSH_LOCAL_CHECK(
        DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &result, rights, inherit, 0) != 0);
    return Handle(result);
}
std::wstring argument(const std::wstring &s) {
    NSH_LOCAL_CHECK(!s.empty() && s.back() != L'\\' && s.find_first_of(L"\"\r\n") == s.npos &&
                    s.find(L'\0') == s.npos);
    return L"\"" + s + L"\"";
}
std::string fresh() {
    wchar_t temp[MAX_PATH + 1]{};
    DWORD n = GetTempPathW(MAX_PATH, temp);
    NSH_LOCAL_CHECK(n > 0 && n < MAX_PATH);
    return utf8(temp) + "Nanshe-" + token();
}
constexpr DWORD rights = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
} // namespace
Child::Child(const Options &o) : path(fresh()), name(token()), key(o.key) {
    NSH_LOCAL_CHECK(std::filesystem::path(o.executable).is_absolute() && key.size() == 32 &&
                    key.find_first_not_of("0123456789abcdef") == key.npos && key != std::string(32, '0') &&
                    (o.pin == "new" ||
                     (o.pin.size() == 64 && o.pin.find_first_not_of("0123456789abcdef") == o.pin.npos)));
    auto parent = duplicate(GetCurrentProcess(), rights, true);
    HANDLE inherited = parent.get();
    Attributes attrs;
    NSH_LOCAL_CHECK(UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited,
                                              sizeof inherited, nullptr, nullptr) != 0);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = attrs.list;
    auto cmd = argument(o.executable) + L" --windows " + argument(wide(path)) + L" " + wide(key) + L" " +
               wide(o.pin == "new" ? o.pin : "supply:" + o.pin) + L" " + argument(wide(o.route)) + L" " +
               argument(wide(o.network)) + (o.model.empty() ? L" fixture " : L" granite ") + wide(name) +
               L" " + std::to_wstring(reinterpret_cast<uintptr_t>(inherited));
    if (!o.model.empty()) {
        NSH_LOCAL_CHECK(std::filesystem::path(o.model).is_absolute());
        cmd += L" " + argument(o.model);
    }
    Store(path, true);
    PROCESS_INFORMATION pi{};
    NSH_LOCAL_CHECK(CreateProcessW(o.executable.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                   EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si.StartupInfo, &pi) != 0);
    Handle thread(pi.hThread);
    child = Handle(pi.hProcess);
}
Child::~Child() {
    disconnect();
    // Preserve quarantined state on an inconclusive exit. Never kill a model.
    if (retired) {
        try {
            Store store(path);
            auto data = store.load(key + ".sdp");
            if (!data.empty())
                DeleteFileW(wide(path + "\\" + key + ".sdp").c_str());
        } catch (...) {
            return;
        }
        RemoveDirectoryW(wide(path).c_str());
    }
}
Link &Child::connect(Id limit) {
    NSH_LOCAL_CHECK(!channel && !retired && !name.empty());
    auto launch = std::exchange(name, {});
    channel = std::make_unique<Link>(duplicate(child.get(), rights, false), launch, false, limit);
    return *channel;
}
Link &Child::link() {
    NSH_LOCAL_CHECK(channel != nullptr);
    return *channel;
}
void Child::disconnect() { channel.reset(); }
Bytes Child::retire(Id limit, DWORD expectedExit) {
    NSH_LOCAL_CHECK(!retired);
    auto t = now();
    DWORD code = 0;
    NSH_LOCAL_CHECK(t < limit && limit - t <= 300000 &&
                    WaitForSingleObject(child.get(), static_cast<DWORD>(limit - t)) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child.get(), &code) && code == expectedExit && now() < limit);
    disconnect();
    Store store(path);
    Bytes saved = store.load(key + ".sdp");
    NSH_LOCAL_CHECK(now() < limit);
    retired = true;
    return saved;
}
} // namespace interop::win
