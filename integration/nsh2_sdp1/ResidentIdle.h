#pragma once
#include <array>
#include <cerrno>
#include <cstdint>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace interop {
// Local operator preference. It cannot extend supervision, leases or turn deadlines.
struct ResidentIdle {
    bool enabled = false;
    unsigned seconds = 3600;
    const char *source = "default";
    enum class Decision { Stay, Governor, Contention, Idle };
    Decision decide(std::uint64_t elapsedMs, bool waiting, bool healthy) const noexcept {
        if (!healthy) return Decision::Governor;
        if (waiting) return Decision::Contention;
        return enabled && elapsedMs >= std::uint64_t{seconds} * 1000
                   ? Decision::Idle : Decision::Stay;
    }
    static ResidentIdle parse(std::string_view bytes) {
        constexpr std::string_view tag = "nanshe.idle/2 ";
        const bool legacy = bytes.substr(0, tag.size()) == "nanshe.idle/1 ";
        ResidentIdle invalid{false, 3600, "invalid"};
        if (bytes.size() < tag.size()+4 || (!legacy && bytes.substr(0, tag.size()) != tag) ||
            bytes.back() != '\n') return invalid;
        bytes.remove_prefix(tag.size());
        bytes.remove_suffix(1);
        if ((bytes.front() != '0' && bytes.front() != '1') || bytes[1] != ' ' || bytes[2] == '0')
            return invalid;
        unsigned value = 0;
        auto end = bytes.data()+bytes.size();
        auto r = std::from_chars(bytes.data()+2, end, value);
        if (r.ec != std::errc{} || r.ptr != end || !value || value > (legacy ? 600u : 86400u)) return invalid;
        return {bytes.front() == '1', value, legacy ? "legacy" : "saved"};
    }
    static ResidentIdle read() noexcept try {
        ResidentIdle invalid{false, 3600, "invalid"};
        std::array<char, 48> buf{};
#ifdef _WIN32
        wchar_t home[32768];
        auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", home, 32768);
        if (!n || n >= 32768) return invalid;
        std::filesystem::path base(home);
        if (!base.is_absolute() || base.native().rfind(L"\\\\", 0) == 0) return invalid;
        auto path = base / L"SalixNanshe" / L"resident.idle";
        auto h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            auto error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ResidentIdle{} : invalid;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        DWORD size = 0;
        bool ok = GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
                  !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
                  ReadFile(h, buf.data(), static_cast<DWORD>(buf.size()), &size, nullptr);
        CloseHandle(h);
        if (!ok || size == buf.size()) return invalid;
#else
        const char *home = std::getenv("HOME");
        if (!home || *home != '/') return invalid;
        auto path = std::filesystem::path(home) / ".config/SalixNanshe/resident.idle";
        int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) return errno == ENOENT ? ResidentIdle{} : invalid;
        struct stat st{};
        auto size = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid()
                    ? ::read(fd, buf.data(), buf.size()) : -1;
        close(fd);
        if (size < 0 || static_cast<size_t>(size) == buf.size()) return invalid;
#endif
        return parse({buf.data(), static_cast<size_t>(size)});
    } catch (...) { return {false, 3600, "invalid"}; }
};
} // namespace interop
