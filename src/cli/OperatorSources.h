#ifndef SALIX_NANSHE_OPERATOR_SOURCES_H
#define SALIX_NANSHE_OPERATOR_SOURCES_H
// Operator-named local files and folders for staged reading and consignment import. Shared by
// nanshe-research and future operator front ends. Authority is exactly what the operator names:
// one path at a time, strictly inside one source root after every link is resolved, the named
// entry itself never a link, regular files of at most 128 KiB, read-only. No directory scanning,
// globbing or link following.
#include <bicp/Bicp.h>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace nanshe::operator_sources {

// Windows reserved device names (NANSHE-ERIDU-R02). On Windows, "NUL", "nul.txt", "Com1.log",
// "AUX " or "lpt\xC2\xB9.md" in any path component names a device, not a file: opening
// it reads or writes the device, and no file is created. True when `component`, before its
// first '.' or ':' and without trailing spaces, is CON, PRN, AUX, NUL, COM0-COM9, LPT0-LPT9,
// COM/LPT followed by superscript 1, 2 or 3, CONIN$ or CONOUT$ (ASCII case-insensitive).
bool is_windows_reserved_device_name(std::string_view component) noexcept;
// The first component of an operator-typed path that is a reserved device name, or "" when
// none is. Root name and root directory ("C:", "/", "\\") are not components. Checked before
// any filesystem call, on every platform, so the refusal is identical on Windows and Linux.
std::string reserved_device_component(const std::string& path_utf8);

struct LocalSource {
    std::string path;                          // canonical path, used only to detect changes
    std::string label;
    nanshe::bicp::Modality modality = nanshe::bicp::Modality::PlainText;
    std::string bytes;
    nanshe::bicp::Digest digest{};
};
inline constexpr std::uint64_t kLocalSourceLimit = 128 * 1024;
inline constexpr std::size_t kMaxStagedSources = 8;

// Reads at most `limit` bytes; false when unreadable or larger than `limit`.
bool read_bounded(const std::filesystem::path& p, std::uint64_t limit, std::string& out);
// "" with `out` set, or a plain-language refusal. Empty `root_opt` = the current directory.
std::string resolve_in_root(const std::string& arg, const std::string& root_opt, bool want_dir, std::string& out);
// Optional prefix cxx:, md: or text: forces the modality; otherwise the extension is a hint and
// BICP snapshot admission still validates the bytes.
std::string admit_local_source(const std::string& arg, const std::string& root_opt, LocalSource& out);

} // namespace nanshe::operator_sources
#endif
