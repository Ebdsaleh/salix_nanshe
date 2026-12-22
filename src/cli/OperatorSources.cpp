// Operator-named local sources: see OperatorSources.h.
#include <cli/OperatorSources.h>
#include <core/Utf8Path.h>
#include <cstring>
#include <fstream>
#include <optional>

namespace nanshe::operator_sources {

// Resolves an operator-named path strictly inside the source root (every link resolved; the
// named entry itself must not be a link). Returns an error, or "" with `out` set.
std::string resolve_in_root(const std::string& arg, const std::string& root_opt, bool want_dir, std::string& out) {
    namespace fs = std::filesystem;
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
