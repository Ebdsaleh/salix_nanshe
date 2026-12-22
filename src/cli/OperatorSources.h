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

namespace nanshe::operator_sources {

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
