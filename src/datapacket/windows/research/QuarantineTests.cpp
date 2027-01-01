#ifdef _WIN32
#include "InspectionBroker.h"
#include "PrivateQuarantine.h"
#include <datapacket/Sha256.h>
#include <windows.h>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace nanshe::win_research;
using salix::datapacket::ScanResult;
using salix::datapacket::sha256;

namespace {

std::wstring make_root() {
    wchar_t buf[1024]{};
    const DWORD n = GetTempPathW(1024, buf);
    if (n == 0 || n >= 1024) return {};
    const std::wstring root = std::wstring(buf) + L"NansheM02_" + std::to_wstring(GetCurrentProcessId()) +
                              L"_" + std::to_wstring(GetTickCount64());
    if (!CreateDirectoryW(root.c_str(), nullptr)) return {};
    return root;
}

void remove_root(const std::wstring& root) {
    if (root.empty()) return;
    WIN32_FIND_DATAW fd{};
    const std::wstring glob = root + L"\\*";
    HANDLE find = FindFirstFileW(glob.c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            const std::wstring path = root + L"\\" + fd.cFileName;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) RemoveDirectoryW(path.c_str());
            else DeleteFileW(path.c_str());
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    RemoveDirectoryW(root.c_str());
}

std::vector<std::uint8_t> sample_bytes() {
    const std::string path = std::string(NANSHE_WIN_RESEARCH_FIXTURES) + "/quarantine_sample.txt";
    std::ifstream in(path, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

std::wstring token_path(const std::wstring& root, const std::string& token) {
    return root + L"\\" + std::wstring(token.begin(), token.end()) + L".quarantine";
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };

std::vector<Case> cases() {
    return {
        {"exact_readback", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = sample_bytes();
                std::string token;
                std::vector<std::uint8_t> out;
                FileIdentity id;
                ok = store.valid() && store.stage(input, token) && store.read_immutable(token, out) &&
                     out == input && store.identity(token, id) &&
                     salix::datapacket::equal_digest(id.digest, sha256(input)) &&
                     store.pending() == 1 && store.bytes_held() == input.size();
            }
            remove_root(root);
            return ok;
        }},
        {"nonregular_refusal", [] {
            PrivateQuarantine unc(L"\\\\localhost\\c$\\Windows");
            PrivateQuarantine ads(L"C:\\Windows:stream");
            PrivateQuarantine missing(L"C:\\NansheM02MissingRootDoesNotExist");
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = !unc.valid() && !ads.valid() && !missing.valid();
            {
                PrivateQuarantine store(root);
                const std::string fake(32, 'a');
                const std::wstring dir = token_path(root, fake);
                ok = ok && store.valid() && CreateDirectoryW(dir.c_str(), nullptr);
                std::vector<std::uint8_t> out;
                ok = ok && !store.read_immutable(fake, out) && out.empty() &&
                     !store.read_immutable("../escape", out);
            }
            remove_root(root);
            return ok;
        }},
        {"collision_no_overwrite", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const std::string token(32, 'b');
                const std::wstring path = token_path(root, token);
                const std::vector<std::uint8_t> original{'O', 'L', 'D'};
                HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
                DWORD written = 0;
                ok = store.valid() && file != INVALID_HANDLE_VALUE &&
                     WriteFile(file, original.data(), 3, &written, nullptr) && written == 3;
                if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                std::string staged;
                const auto input = sample_bytes();
                ok = ok && store.force_next_token_for_test(token) && !store.stage(input, staged) && staged.empty();
                HANDLE read = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
                std::vector<std::uint8_t> observed(3);
                DWORD got = 0;
                ok = ok && read != INVALID_HANDLE_VALUE &&
                     ReadFile(read, observed.data(), 3, &got, nullptr) && got == 3 && observed == original;
                if (read != INVALID_HANDLE_VALUE) CloseHandle(read);
            }
            remove_root(root);
            return ok;
        }},
        {"identity_mismatch", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = sample_bytes();
                std::string token;
                std::vector<std::uint8_t> out;
                ok = store.valid() && store.stage(input, token);
                const std::vector<std::uint8_t> mutated{'M', 'U', 'T', 'E'};
                ok = ok && store.replace_backing_for_test(token, mutated) &&
                     !store.read_immutable(token, out) && out.empty();
            }
            remove_root(root);
            return ok;
        }},
        {"scanner_categories", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = sample_bytes();
                std::string token;
                ok = store.valid() && store.stage(input, token);
                salix::datapacket::SteadyClock clock;
                std::atomic<bool> cancel{false};
                FixtureScanner clean(ScanResult::Clean);
                InspectionBroker broker(store, clean, clock, 2000);
                auto scanned = broker.inspect(token, cancel);
                ok = ok && scanned.disposition == BrokerDisposition::CleanPendingApproval &&
                     scanned.bytes.empty();
                FileIdentity id;
                store.identity(token, id);
                auto admitted = broker.approve_exact_hash(token, id.digest);
                ok = ok && admitted.disposition == BrokerDisposition::Admitted && admitted.bytes == input;
                FixtureScanner mal(ScanResult::Malicious);
                InspectionBroker rejector(store, mal, clock, 2000);
                auto rejected = rejector.inspect(token, cancel);
                ok = ok && rejected.disposition == BrokerDisposition::Rejected && rejected.bytes.empty();
                auto refused = rejector.approve_exact_hash(token, id.digest);
                ok = ok && refused.disposition != BrokerDisposition::Admitted && refused.bytes.empty();
                FixtureScanner err(ScanResult::Error);
                InspectionBroker holder(store, err, clock, 2000);
                auto held = holder.inspect(token, cancel);
                ok = ok && held.disposition == BrokerDisposition::Held && held.bytes.empty();
            }
            remove_root(root);
            return ok;
        }},
        {"unavailable_holds", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = sample_bytes();
                std::string token;
                ok = store.valid() && store.stage(input, token);
                FixtureScanner unavailable(ScanResult::Unavailable);
                salix::datapacket::SteadyClock clock;
                InspectionBroker broker(store, unavailable, clock, 2000);
                std::atomic<bool> cancel{false};
                auto held = broker.inspect(token, cancel);
                FileIdentity id;
                store.identity(token, id);
                auto approved = broker.approve_exact_hash(token, id.digest);
                ok = ok && held.disposition == BrokerDisposition::Held && held.bytes.empty() &&
                     approved.disposition != BrokerDisposition::Admitted && approved.bytes.empty();
            }
            remove_root(root);
            return ok;
        }},
        {"deadline_cleanup", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = sample_bytes();
                std::string token;
                ok = store.valid() && store.stage(input, token);
                FixtureScanner slow(ScanResult::Clean, 250);
                salix::datapacket::SteadyClock clock;
                InspectionBroker broker(store, slow, clock, 20);
                std::atomic<bool> cancel{false};
                auto timed = broker.inspect(token, cancel);
                FileIdentity id;
                store.identity(token, id);
                auto approved = broker.approve_exact_hash(token, id.digest);
                std::atomic<bool> stop{true};
                FixtureScanner clean(ScanResult::Clean);
                InspectionBroker canceller(store, clean, clock, 2000);
                auto cancelled = canceller.inspect(token, stop);
                ok = ok && timed.disposition == BrokerDisposition::Held && timed.bytes.empty() &&
                     timed.worker_retired && approved.bytes.empty() &&
                     cancelled.disposition == BrokerDisposition::Held && cancelled.bytes.empty() &&
                     cancelled.worker_retired;
            }
            remove_root(root);
            return ok;
        }},
    };
}

} // namespace

int main(int argc, char** argv) {
    const auto all = cases();
    int failed = 0, ran = 0;
    for (const auto& c : all) {
        if (argc == 2 && std::string(argv[1]) != c.name) continue;
        ++ran;
        const bool ok = c.fn();
        std::cout << (ok ? "PASS " : "FAIL ") << c.name << "\n";
        if (!ok) ++failed;
    }
    if (ran == 0) { std::cerr << "unknown case\n"; return 2; }
    return failed ? 1 : 0;
}
#endif
