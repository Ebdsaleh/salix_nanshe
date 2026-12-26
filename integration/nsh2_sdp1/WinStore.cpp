#include "WinSecurity.h"
#include <algorithm>

namespace interop::win {
namespace {
void inspect(HANDLE h, bool directory, bool privateObject) {
    BY_HANDLE_FILE_INFORMATION st{};
    NSH_LOCAL_CHECK(GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &st) &&
                    !(st.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                    bool(st.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory &&
                    (directory || st.nNumberOfLinks == 1));
    if (privateObject)
        Security(false).verify(h);
}
std::wstring leaf(const std::string &name) {
    NSH_LOCAL_CHECK(name.size() == 36 && name.substr(32) == ".sdp" &&
                    name.find_first_not_of("0123456789abcdef") == 32 &&
                    name.substr(0, 32) != std::string(32, '0'));
    return wide(name);
}
} // namespace
Store::Store(const std::string &path, bool create) : Store(path, create, false) {}
Store::Store(const std::string &path, bool create, bool reader) {
    auto p = wide(path);
    NSH_LOCAL_CHECK(p.size() > 3 && p.size() <= 210 && p.substr(1, 2) == L":\\" &&
                    ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) &&
                    p.find_first_of(L":/*?\"<>|", 2) == p.npos &&
                    GetDriveTypeW(p.substr(0, 3).c_str()) == DRIVE_FIXED);
    directory = L"\\\\?\\" + p + L"\\";
    Security sec(false);
    // Extended local syntax, validate and pin every component without sharing
    // DELETE. Reject junctions even above the owner-only store.
    for (size_t start = 3;;) {
        auto end = p.find(L'\\', start);
        const auto part = p.substr(start, end - start);
        NSH_LOCAL_CHECK(!part.empty() && part.back() != L'.' && part.back() != L' ');
        const auto prefix = L"\\\\?\\" + p.substr(0, end);
        bool last = end == p.npos;
        if (create && last)
            NSH_LOCAL_CHECK(CreateDirectoryW(prefix.c_str(), sec.attributes()) != 0);
        pinned.emplace_back(CreateFileW(prefix.c_str(),
                                        FILE_TRAVERSE | FILE_READ_ATTRIBUTES | (last ? READ_CONTROL : 0),
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        NSH_LOCAL_CHECK(bool(pinned.back()));
        inspect(pinned.back().get(), true, last);
        if (last)
            break;
        start = end + 1;
    }
    if (reader)
        return; // Snapshot reader still pins every component and verifies owner ACLs.
    lock = Handle(CreateFileW((directory + L".turn.lock").c_str(), DELETE | GENERIC_READ, 0, sec.attributes(),
                              CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    NSH_LOCAL_CHECK(bool(lock));
    inspect(lock.get(), false, true);
}
// Optional local observations, never part of the snapshot. No replace or
// arbitrary filename. The controller reads only after confirmed process exit.
void Store::publishReport(const std::string &data) const {
    NSH_LOCAL_CHECK(!data.empty() && data.size() <= 2048);
    Security sec(false);
    Handle file(CreateFileW((directory + L".resources").c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                            sec.attributes(), CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    NSH_LOCAL_CHECK(bool(file));
    inspect(file.get(), false, true);
    DWORD bytes = 0;
    NSH_LOCAL_CHECK(WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr) &&
                    bytes == data.size());
}
std::string Store::takeReport() const {
    Handle file(CreateFileW((directory + L".resources").c_str(), GENERIC_READ | DELETE, 0, nullptr,
                            OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        NSH_LOCAL_CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
        return {};
    }
    inspect(file.get(), false, true);
    LARGE_INTEGER n{};
    NSH_LOCAL_CHECK(GetFileSizeEx(file.get(), &n) && n.QuadPart > 0 && n.QuadPart <= 2048);
    std::string data(static_cast<size_t>(n.QuadPart), '\0');
    DWORD bytes = 0;
    NSH_LOCAL_CHECK(ReadFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr) &&
                    bytes == data.size());
    FILE_DISPOSITION_INFO disposition{TRUE};
    NSH_LOCAL_CHECK(
        SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition, sizeof disposition));
    return data;
}
// Only the launching controller owns the startup permit. No extra inherited
// handle, user content, signalling pipe or access to the parent's address space.
Handle Store::holdStartup() const {
    Security sec(false);
    Handle file(CreateFileW((directory + L".startup").c_str(), GENERIC_READ | DELETE,
                            FILE_SHARE_READ | FILE_SHARE_DELETE, sec.attributes(), CREATE_NEW,
                            FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    NSH_LOCAL_CHECK(bool(file));
    inspect(file.get(), false, true);
    return file;
}
bool Store::startupHeld() const {
    Handle file(CreateFileW((directory + L".startup").c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file)
        return false;
    inspect(file.get(), false, true);
    return true;
}
Bytes Store::load(const std::string &name) const {
    auto path = directory + leaf(name);
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        NSH_LOCAL_CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
        return {};
    }
    inspect(file.get(), false, true);
    LARGE_INTEGER size{};
    NSH_LOCAL_CHECK(GetFileSizeEx(file.get(), &size) && size.QuadPart > 0 && size.QuadPart <= 72 * 1024);
    Bytes b(static_cast<size_t>(size.QuadPart));
    DWORD n = 0;
    NSH_LOCAL_CHECK(ReadFile(file.get(), b.data(), static_cast<DWORD>(b.size()), &n, nullptr) &&
                    n == b.size());
    return b;
}
void Store::discardPending(const std::string &name) const {
    const auto stage = directory + leaf(name) + L".pending";
    Handle file(CreateFileW(stage.c_str(), DELETE | GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        NSH_LOCAL_CHECK(GetLastError() == ERROR_FILE_NOT_FOUND);
        return;
    }
    inspect(file.get(), false, true);
    LARGE_INTEGER size{};
    NSH_LOCAL_CHECK(GetFileSizeEx(file.get(), &size) && size.QuadPart <= 72 * 1024);
    FILE_DISPOSITION_INFO disposition{TRUE};
    NSH_LOCAL_CHECK(SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition,
                                               sizeof disposition));
}
void Store::publish(const std::string &name, Id id, const Bytes &bytes,
                    const std::function<bool()> &authorize) const {
    NSH_LOCAL_CHECK(id && !bytes.empty() && bytes.size() <= 72 * 1024);
    auto path = directory + leaf(name);
    auto tmp = path + L".pending";
    Security sec(false);
    Handle file(CreateFileW(tmp.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, sec.attributes(), CREATE_NEW,
                            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
    NSH_LOCAL_CHECK(bool(file));
    try {
        inspect(file.get(), false, true);
        DWORD n = 0;
        NSH_LOCAL_CHECK(WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) &&
                        n == bytes.size() && FlushFileBuffers(file.get()));
        LARGE_INTEGER start{};
        Bytes check(bytes.size());
        NSH_LOCAL_CHECK(SetFilePointerEx(file.get(), start, nullptr, FILE_BEGIN) &&
                        ReadFile(file.get(), check.data(), static_cast<DWORD>(check.size()), &n, nullptr) &&
                        n == check.size() && check == bytes);
        // Keep exclusive access through the receipt check.
        NSH_LOCAL_CHECK(authorize());
        file = Handle{};
        NSH_LOCAL_CHECK(
            MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0);
    } catch (...) {
        // Never delete an unverified name after losing the handle. On a
        // failed move, leave orphan handling to validated store recovery.
        if (file) {
            FILE_DISPOSITION_INFO disposition{TRUE};
            SetFileInformationByHandle(file.get(), FileDispositionInfo, &disposition, sizeof disposition);
        }
        throw;
    }
    NSH_LOCAL_CHECK(load(name) == bytes);
}
} // namespace interop::win
