// Operator-named local sources: see OperatorSources.h.
#include <cli/OperatorSources.h>
#include <core/Utf8Path.h>
#include <cstring>
#include <fstream>
#include <optional>

namespace nanshe::operator_sources {

bool is_windows_reserved_device_name(std::string_view c) noexcept {
    const std::size_t cut = c.find_first_of(".:");
    if (cut != std::string_view::npos) c = c.substr(0, cut);
    while (!c.empty() && c.back() == ' ') c.remove_suffix(1);
    auto upper = [](char ch) noexcept { return (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 'a' + 'A') : ch; };
    auto is = [&](std::string_view want) noexcept {
        if (c.size() != want.size()) return false;
        for (std::size_t i = 0; i < c.size(); ++i)
            if (upper(c[i]) != want[i]) return false;
        return true;
    };
    if (is("CON") || is("PRN") || is("AUX") || is("NUL") || is("CONIN$") || is("CONOUT$")) return true;
    if (c.size() < 3) return false;
    const std::string_view head = c.substr(0, 3);
    const bool com = upper(head[0]) == 'C' && upper(head[1]) == 'O' && upper(head[2]) == 'M';
    const bool lpt = upper(head[0]) == 'L' && upper(head[1]) == 'P' && upper(head[2]) == 'T';
    if (!com && !lpt) return false;
    const std::string_view tail = c.substr(3);
    if (tail.size() == 1 && tail[0] >= '0' && tail[0] <= '9') return true;
    // Superscript one, two and three in UTF-8: C2 B9, C2 B2, C2 B3.
    return tail.size() == 2 && static_cast<unsigned char>(tail[0]) == 0xC2 &&
           (static_cast<unsigned char>(tail[1]) == 0xB9 || static_cast<unsigned char>(tail[1]) == 0xB2 ||
            static_cast<unsigned char>(tail[1]) == 0xB3);
}

std::string reserved_device_component(const std::string& path_utf8) {
    // Split on both separators by hand: on Linux a backslash is not a separator for
    // std::filesystem, but the same typed path must give the same answer everywhere.
    std::size_t start = 0;
    for (std::size_t i = 0; i <= path_utf8.size(); ++i) {
        if (i == path_utf8.size() || path_utf8[i] == '/' || path_utf8[i] == '\\') {
            const std::string_view part(path_utf8.data() + start, i - start);
            std::string_view name = part;
            // A leading drive: "C:" is a root name; "C:nul" (drive-relative) names "nul".
            if (start == 0 && part.size() >= 2 && part[1] == ':' &&
                ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= 'a' && part[0] <= 'z')))
                name = part.substr(2);
            if (!name.empty() && is_windows_reserved_device_name(name)) return std::string(part);
            start = i + 1;
        }
    }
    return {};
}

namespace {
std::string device_refusal(const std::string& component) {
    return "Windows reserved device name (" + nanshe::bicp::sanitize_label(component) + "), not a file";
}
} // namespace

// Resolves an operator-named path strictly inside the source root (every link resolved; the
// named entry itself must not be a link). Returns an error, or "" with `out` set.
std::string resolve_in_root(const std::string& arg, const std::string& root_opt, bool want_dir, std::string& out) {
    namespace fs = std::filesystem;
    if (const std::string dev = reserved_device_component(arg); !dev.empty()) return device_refusal(dev);
    std::error_code ec;
    const fs::path root = fs::canonical(root_opt.empty() ? fs::current_path(ec) : nanshe::core::utf8_path(root_opt), ec);
    if (ec) return "source root is not accessible";
    fs::path p = nanshe::core::utf8_path(arg);
    if (p.is_relative()) p = root / p;
    const auto ls = fs::symlink_status(p, ec);
    if (ec || !fs::exists(ls)) return "not found";
    if (fs::is_symlink(ls)) return "symbolic links are not followed";
    const fs::path canon = fs::canonical(p, ec);
    if (ec) return "not accessible";
    const fs::path rel = canon.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") return "outside the source root (" + nanshe::core::path_utf8(root) + ")";
    if (want_dir ? !fs::is_directory(canon, ec) : !fs::is_regular_file(canon, ec)) return want_dir ? "not a folder" : "not a regular file";
    out = nanshe::core::path_utf8(canon);
    return {};
}

bool read_bounded(const std::filesystem::path& p, std::uint64_t limit, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(static_cast<std::size_t>(limit + 1), '\0');
    f.read(out.data(), static_cast<std::streamsize>(limit + 1));
    out.resize(static_cast<std::size_t>(f.gcount()));
    return !f.bad() && out.size() <= limit;
}

// Admission rules: path given by the operator, inside the source root after resolving every
// link, a regular file that is not itself a symbolic link, at most 128 KiB, and UTF-8 text
// that passes BICP snapshot admission. No directory scanning, globbing or following of links.
std::string admit_local_source(const std::string& arg, const std::string& root_opt, LocalSource& out) {
    namespace fs = std::filesystem;
    std::string spec = arg;
    std::optional<nanshe::bicp::Modality> forced;
    for (const auto& pre : {std::make_pair("cxx:", nanshe::bicp::Modality::CxxText), std::make_pair("md:", nanshe::bicp::Modality::Markdown),
                            std::make_pair("text:", nanshe::bicp::Modality::PlainText)})
        if (spec.rfind(pre.first, 0) == 0) { forced = pre.second; spec = spec.substr(std::strlen(pre.first)); }
    if (spec.empty()) return "no path given";
    if (const std::string dev = reserved_device_component(spec); !dev.empty()) return device_refusal(dev);
    std::error_code ec;
    const fs::path root = fs::canonical(root_opt.empty() ? fs::current_path(ec) : nanshe::core::utf8_path(root_opt), ec);
    if (ec) return "source root is not accessible";
    fs::path p = nanshe::core::utf8_path(spec);
    if (p.is_relative()) p = root / p;
    const auto ls = fs::symlink_status(p, ec);
    if (ec || !fs::exists(ls)) return "file not found";
    if (fs::is_symlink(ls)) return "symbolic links are not followed";
    const fs::path canon = fs::canonical(p, ec);
    if (ec) return "file not accessible";
    const fs::path rel = canon.lexically_relative(root);
    if (rel.empty() || *rel.begin() == "..") return "outside the source root (" + nanshe::core::path_utf8(root) + ")";
    if (!fs::is_regular_file(canon, ec)) return "not a regular file";
    const auto size = fs::file_size(canon, ec);
    if (ec || size > kLocalSourceLimit) return "larger than 128 KiB";
    std::string bytes;
    if (!read_bounded(canon, kLocalSourceLimit, bytes)) return "cannot read (or grew past 128 KiB)";
    const auto modality = forced ? *forced : nanshe::bicp::modality_from_name(nanshe::core::path_utf8(canon.filename()));
    nanshe::bicp::SourceSet probe;
    const auto e = probe.admit(modality, nanshe::core::path_utf8(canon.filename()), "local file", bytes);
    if (e != nanshe::bicp::Error::None) return std::string("refused: ") + nanshe::bicp::error_name(e);
    out.path = nanshe::core::path_utf8(canon);
    out.label = nanshe::bicp::sanitize_label(nanshe::core::path_utf8(canon.filename()));
    out.modality = modality;
    out.digest = probe.find(1)->digest;
    out.bytes = std::move(bytes);
    return {};
}

} // namespace nanshe::operator_sources
