#include "WinLaunch.h"
#include "Startup.h"
#include <mutex>
#include <algorithm>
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
// Serialize only model admission in this controller. A timed-out process
// retains its reservation until the kernel confirms exit on that very handle.
struct ModelSlot {
    static inline std::mutex mutex;
    static inline Handle pending{nullptr};
    static inline bool active = false;
    Handle &process;
    explicit ModelSlot(Handle &value) : process(value) {
        std::lock_guard<std::mutex> guard(mutex);
        if (active || (pending && WaitForSingleObject(pending.get(), 0) != WAIT_OBJECT_0))
            throw LocalFailure("Nanshe model_busy");
        pending = Handle{};
        active = true;
    }
    ~ModelSlot() {
        std::lock_guard<std::mutex> guard(mutex);
        if (process && WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0)
            pending = std::move(process);
        active = false;
    }
};
Handle launchOne(const std::wstring &exe, std::wstring command, HANDLE inherited) {
    DWORD flags = 0;
    NSH_LOCAL_CHECK(std::filesystem::path(exe).is_absolute() && !command.empty() && command.size() < 32767 &&
                    GetHandleInformation(inherited, &flags) && (flags & HANDLE_FLAG_INHERIT));
    Attributes attrs;
    NSH_LOCAL_CHECK(UpdateProcThreadAttribute(attrs.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &inherited,
                                              sizeof inherited, nullptr, nullptr) != 0);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = attrs.list;
    PROCESS_INFORMATION pi{};
    NSH_LOCAL_CHECK(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                   EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                                   &si.StartupInfo, &pi) != 0);
    Handle thread(pi.hThread);
    return Handle(pi.hProcess);
}
Child::Child(const Options &o) : path(o.residentPath.empty() ? fresh() : o.residentPath), name(token()), key(o.key) {
    NSH_LOCAL_CHECK(std::filesystem::path(o.executable).is_absolute() && key.size() == 32 &&
                    key.find_first_not_of("0123456789abcdef") == key.npos && key != std::string(32, '0') &&
                    (o.pin == "new" ||
                     (o.pin.size() == 64 && o.pin.find_first_not_of("0123456789abcdef") == o.pin.npos)));
    const bool research = o.route == "page" || o.route == "search-open-first";
    NSH_LOCAL_CHECK((o.route == "chat" || research) &&
                    (o.network == "offline" ||
                     (research && (o.model.empty() ? o.network == "scripted" : o.network == "online"))));
    NSH_LOCAL_CHECK(!o.supervised || !o.model.empty());
    NSH_LOCAL_CHECK(!o.report || o.supervised);
    persistent = !o.residentPath.empty();
    NSH_LOCAL_CHECK(!persistent || (o.supervised && !o.report && !research && !o.policy.gpuLayers));
    measure = o.report;
    const auto settings = o.policy.arguments(o.model.empty());
    auto parent = duplicate(GetCurrentProcess(), rights, true);
    HANDLE inherited = parent.get();
    auto cmd = argument(o.executable) + (persistent ? L" --windows-resident " : L" --windows ") + argument(wide(path)) + L" " + wide(key) + L" " +
               wide(persistent || o.pin == "new" ? o.pin : "supply:" + o.pin) + L" " + argument(wide(o.route)) + L" " +
               argument(wide(o.network)) +
               (o.model.empty() ? L" fixture "
                : o.policy.qwen ? L" qwen4 "
                                : L" granite ") +
               wide(name) + L" " + std::to_wstring(reinterpret_cast<uintptr_t>(inherited));
    if (!o.model.empty()) {
        NSH_LOCAL_CHECK(std::filesystem::path(o.model).is_absolute());
        slot = std::make_unique<ModelSlot>(child);
        cmd += L" " + argument(o.model);
        if (o.supervised)
            cmd += L" --startup-v1";
        if (measure)
            cmd += L" --resources-v1";
    }
    for (const auto &option : settings)
        cmd += L" " + wide(option);
    bool created = false;
    try {
        {
            Store store(path, !persistent || !std::filesystem::exists(wide(path)));
            created = true;
            if (o.supervised)
                permit = store.holdStartup();
        }
        if (o.supervised)
            startupLimit = now() + o.policy.loadMs;
        child = launchOne(o.executable, std::move(cmd), inherited);
    } catch (...) {
        permit = Handle{};
        if (created && !persistent)
            RemoveDirectoryW(wide(path).c_str());
        throw;
    }
}
void Child::collect(const Store &store) noexcept {
    if (!measure)
        return;
    try {
        metrics = store.takeReport();
        measure = false;
    } catch (...) {
    }
}
Child::~Child() {
    disconnect();
    if (persistent) {
        if (!retired && child)
            WaitForSingleObject(child.get(), 1000);
        return;
    }
    // The VCCC client can abandon a turn before retire(), e.g. a journal
    // refusal. Close both ends first, then give the cooperative child a bounded
    // chance to exit. A timeout or unexpected exit never confirms a receipt.
    if (!retired && child && WaitForSingleObject(child.get(), 1000) == WAIT_OBJECT_0) {
        DWORD code = 0;
        if (GetExitCodeProcess(child.get(), &code) &&
            (code == 2 || (startupLimit && code >= 40 && code <= 61))) {
            try {
                bool empty = false;
                {
                    Store store(path);
                    collect(store);
                    empty = store.load(key + ".sdp").empty();
                }
                if (empty)
                    RemoveDirectoryW(wide(path).c_str());
                return;
            } catch (...) {
                return;
            }
        }
    }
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
Link &Child::connect(Id limit, const std::atomic<bool> *stop) {
    NSH_LOCAL_CHECK(!channel && !retired && !name.empty());
    auto launch = std::exchange(name, {});
    if (startupLimit)
        limit = std::min(limit, startupLimit);
    try {
        channel = std::make_unique<Link>(duplicate(child.get(), rights, false), launch, false, limit, stop);
        permit = Handle{};
    } catch (...) {
        if (!startupLimit)
            throw;
        permit = Handle{};
        DWORD code = 0;
        if (WaitForSingleObject(child.get(), 250) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(), &code))
            throw LocalFailure("Nanshe startup unconfirmed, process quarantined");
        if (measure)
            try {
                collect(Store(path));
            } catch (...) {
            }
        if (code < 40 || code > 61)
            throw;
        throw LocalFailure(std::string("Nanshe startup ") + reason(static_cast<Start>(code)) +
                           " exit=" + std::to_string(code));
    }
    return *channel;
}
Link &Child::link() {
    NSH_LOCAL_CHECK(channel != nullptr);
    return *channel;
}
void Child::disconnect() {
    permit = Handle{};
    channel.reset();
}
Bytes Child::retire(Id limit, DWORD expectedExit) {
    NSH_LOCAL_CHECK(!retired);
    auto t = now();
    DWORD code = 0;
    NSH_LOCAL_CHECK(t < limit && limit - t <= 300000);
    auto wait = WaitForSingleObject(child.get(), static_cast<DWORD>(limit - t));
    if (wait != WAIT_OBJECT_0)
        fail(__FILE__, __LINE__, wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError());
    NSH_LOCAL_CHECK(GetExitCodeProcess(child.get(), &code));
    if (code != expectedExit)
        throw LocalFailure("Nanshe child exit=" + std::to_string(code) +
                           " expected=" + std::to_string(expectedExit));
    NSH_LOCAL_CHECK(now() < limit);
    disconnect();
    Store store(path);
    collect(store);
    Bytes saved = store.load(key + ".sdp");
    NSH_LOCAL_CHECK(now() < limit);
    retired = true;
    slot.reset();
    return saved;
}
} // namespace interop::win
