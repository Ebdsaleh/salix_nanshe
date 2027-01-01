// UTF-8 <-> std::filesystem::path for operator-named paths. Nanshe carries paths as UTF-8
// std::string; on Windows a narrow std::filesystem::path is interpreted in the ANSI code page,
// which would misread (or refuse) non-ASCII names. These two helpers keep one encoding end to
// end. On other platforms they are the identity.
#pragma once
#include <filesystem>
#include <string>

namespace nanshe::core {
inline std::filesystem::path utf8_path(const std::string& utf8) {
#ifdef _WIN32
    return std::filesystem::u8path(utf8);
#else
    return std::filesystem::path(utf8);
#endif
}
inline std::string path_utf8(const std::filesystem::path& p) {
#ifdef _WIN32
    return p.u8string();
#else
    return p.string();
#endif
}
} // namespace nanshe::core
