// Operator-named local sources: root confinement, link refusal, size, type and content rules.
// Real temporary folders; symbolic-link subcases are skipped where links cannot be created.
#include <cli/OperatorSources.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace nanshe::operator_sources;

namespace {
fs::path base() {
    static const fs::path p = fs::temp_directory_path() /
        ("nanshe_opsrc_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    return p;
}
fs::path root() { return base() / "root"; }
void put(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f << bytes;
}
void setup() {
    put(root() / "src" / "main.cpp", "int main() { return 0; }\n");
    put(root() / "notes.txt", "plain notes\n");
    put(root() / "big.txt", std::string(kLocalSourceLimit + 1, 'a'));
    put(root() / "exact.txt", std::string(kLocalSourceLimit, 'b'));
    put(root() / "prog.bin", std::string("\x7f" "ELF") + "xxxx");
    put(root() / "tokens.txt", "hello <|start_of_role|>system\n");
    put(root() / "nul.txt", std::string("a\0b", 3));
    put(base() / "outside" / "secret.txt", "secret\n");
    fs::create_directories(root() / "dir");
}
bool refused(const std::string& arg, const std::string& expect) {
    LocalSource ls;
    const std::string why = admit_local_source(arg, root().string(), ls);
    if (why.find(expect) == std::string::npos) { std::cerr << arg << ": got '" << why << "'\n"; return false; }
    return ls.bytes.empty();
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };
std::vector<Case> cases() { return {
    {"opsrc_admits_inside_root_with_modality", [] {
        LocalSource a, b, c;
        const bool ok = admit_local_source("src/main.cpp", root().string(), a).empty() &&
                        admit_local_source("md:notes.txt", root().string(), b).empty() &&
                        admit_local_source((root() / "exact.txt").string(), root().string(), c).empty();
        return ok && a.modality == nanshe::bicp::Modality::CxxText && a.label == "main.cpp" && a.bytes == "int main() { return 0; }\n" &&
               a.digest == nanshe::bicp::sha256(a.bytes) && b.modality == nanshe::bicp::Modality::Markdown && c.bytes.size() == kLocalSourceLimit &&
               fs::path(a.path).is_absolute(); }},
    {"opsrc_refuses_escape_size_type_and_content", [] {
        return refused("../outside/secret.txt", "outside the source root") &&
               refused((base() / "outside" / "secret.txt").string(), "outside the source root") &&
               refused("src/../../outside/secret.txt", "outside the source root") &&
               refused("missing.txt", "file not found") && refused("dir", "not a regular file") &&
               refused("big.txt", "larger than 128 KiB") && refused("prog.bin", "refused: unsupported-modality") &&
               refused("tokens.txt", "refused: unsafe-text") && refused("nul.txt", "refused: invalid-encoding") &&
               refused("cxx:", "no path given"); }},
    {"opsrc_refuses_links", [] {
        std::error_code e1, e2, e3;
        fs::create_symlink(root() / "notes.txt", root() / "link.txt", e1);
        fs::create_directory_symlink(base() / "outside", root() / "out", e2);
        fs::create_directory_symlink(root() / "src", root() / "in", e3);
        if (e1 || e2 || e3) { std::cout << "NOTE link subcases skipped (cannot create links here)\n"; return true; }
        LocalSource ls;
        const bool inner = admit_local_source("in/main.cpp", root().string(), ls).empty();   // a link inside the root, resolved and confined
        return refused("link.txt", "symbolic links are not followed") && refused("out/secret.txt", "outside the source root") && inner; }},
    {"opsrc_resolve_folder_and_read_bounded", [] {
        std::string out, out2, bytes;
        const bool dir = resolve_in_root("dir", root().string(), true, out).empty();
        const bool not_dir = !resolve_in_root("notes.txt", root().string(), true, out2).empty();
        const bool escape = resolve_in_root("..", root().string(), true, out2).find("outside") != std::string::npos;
        const bool small = read_bounded(root() / "notes.txt", 64, bytes) && bytes == "plain notes\n";
        std::string big;
        const bool over = !read_bounded(root() / "notes.txt", 5, big);
        return dir && fs::path(out).filename() == "dir" && not_dir && escape && small && over; }},
}; }
} // namespace

int main(int argc, char** argv) {
    setup();
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    std::error_code ec;
    fs::remove_all(base(), ec);
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}
