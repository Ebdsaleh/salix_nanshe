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
    // Holds a NUL byte. The file name must not be a Windows device name: at fddb2c4 this was
    // "nul.txt", which on Windows writes to the NUL device, so no file existed (ERIDU R02).
    put(root() / "nulbyte.txt", std::string("a\0b", 3));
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
               refused("tokens.txt", "refused: unsafe-text") && refused("nulbyte.txt", "refused: invalid-encoding") &&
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
    {"opsrc_windows_reserved_device_names_classified", [] {
        // Microsoft's reserved names: case-insensitive, with or without an extension, trailing
        // spaces or a stream colon; superscript-digit COM/LPT; console devices.
        const char* reserved[] = {"NUL", "nul", "Nul.txt", "nul.tar.gz", "NUL ", "NUL .txt", "NUL.", "nul:", "CON", "con.md",
                                  "PRN", "prn.log", "AUX", "aux.cpp", "COM0", "COM1", "com9.txt", "LPT0", "lpt1", "LPT9.md",
                                  "COM\xC2\xB9", "lpt\xC2\xB2.txt", "COM\xC2\xB3", "CONIN$", "conout$.txt"};
        const char* ordinary[] = {"", "nulbyte.txt", "null", "nul_", "console.txt", "con-x.md", "aux1", "auxiliary.md", "COM", "COM10",
                                  "com1x.txt", "LPT", "LPT10.md", "lpt\xC2\xB4", "COM\xC2", "CONIN", "conin$x", "prn2", ".nul", " nul",
                                  "notes.txt", "main.cpp"};
        bool ok = true;
        for (const char* r : reserved)
            if (!is_windows_reserved_device_name(r)) { std::cerr << "not classified reserved: '" << r << "'\n"; ok = false; }
        for (const char* o : ordinary)
            if (is_windows_reserved_device_name(o)) { std::cerr << "classified reserved: '" << o << "'\n"; ok = false; }
        struct P { const char* path; const char* component; };
        const P paths[] = {{"nul.txt", "nul.txt"}, {"src/aux/notes.txt", "aux"}, {"src\\COM1.cpp", "COM1.cpp"},
                           {"C:\\Users\\x\\root\\con", "con"}, {"C:nul", "C:nul"}, {"/home/x/root/LPT3.md", "LPT3.md"},
                           {"C:\\Users\\x\\root\\notes.txt", ""}, {"src/main.cpp", ""}, {"C:", ""}, {"/", ""},
                           {"nulbyte.txt", ""}, {"../outside/secret.txt", ""}};
        for (const auto& p : paths)
            if (reserved_device_component(p.path) != p.component) {
                std::cerr << "component of '" << p.path << "': got '" << reserved_device_component(p.path) << "'\n";
                ok = false;
            }
        return ok; }},
    {"opsrc_reserved_device_names_refused_before_filesystem", [] {
#ifndef _WIN32
        // On Linux these are ordinary files. They exist and are valid text, so only the name
        // rule can refuse them: proof that the rule runs before any filesystem access, and
        // that the refusal is identical on both platforms. (Creating them on Windows would
        // write to the devices, which is the defect this guards against.)
        put(root() / "con.txt", "would be the console on Windows\n");
        put(root() / "NUL", "would be the null device\n");
        put(root() / "aux" / "notes.txt", "inside a folder named aux\n");
        put(root() / "drop" / "COM1", "x\n");
#endif
        const std::string expect = "Windows reserved device name";
        bool ok = refused("con.txt", expect) && refused("NUL", expect) && refused("nul.txt", expect) && refused("md:aux/notes.txt", expect) &&
                  refused("Com1.log", expect) && refused("LPT1", expect) && refused("CONOUT$", expect) && refused("aux .md", expect) &&
                  refused((root() / "con.txt").string(), expect);
        std::string out;
        const std::string a = resolve_in_root("aux", root().string(), true, out);
        const std::string b = resolve_in_root("drop/COM1", root().string(), false, out);
        const std::string c = resolve_in_root("nul.sdp1", root().string(), false, out);
        ok = ok && a.find(expect) == 0 && b.find(expect) == 0 && c.find(expect) == 0 && out.empty();
        // The refusal names the component, sanitised; ordinary neighbours still work.
        LocalSource ls;
        const std::string msg = admit_local_source("src/aux/x.txt", root().string(), ls);
        LocalSource fine;
        const bool neighbour = admit_local_source("nulbyte.txt", root().string(), fine).find("invalid-encoding") != std::string::npos &&
                               admit_local_source("notes.txt", root().string(), fine).empty();
        if (msg != "Windows reserved device name (aux), not a file") { std::cerr << "message: " << msg << "\n"; ok = false; }
        return ok && neighbour; }},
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
