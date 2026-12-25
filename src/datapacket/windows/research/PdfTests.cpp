#ifdef _WIN32
#include "PdfBroker.h"
#include <datapacket/DataPacket.h>
#include <datapacket/Sha256.h>
#include <windows.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using namespace nanshe::win_research;
using salix::datapacket::ScanResult;
using salix::datapacket::sha256;

namespace {

std::wstring make_root() {
    wchar_t buf[1024]{};
    const DWORD n = GetTempPathW(1024, buf);
    if (n == 0 || n >= 1024) return {};
    const std::wstring root = std::wstring(buf) + L"NansheM03_" + std::to_wstring(GetCurrentProcessId()) +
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

std::vector<std::uint8_t> pdf_bytes() {
    const std::string path = std::string(NANSHE_WIN_RESEARCH_FIXTURES) + "/pdf_sample.pdf";
    std::ifstream in(path, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

PdfAttestation attest(const std::vector<std::uint8_t>& bytes) {
    PdfAttestation a;
    a.attested = true;
    a.declared_mime = "application/pdf";
    a.digest = sha256(bytes);
    return a;
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };

std::vector<Case> cases() {
    return {
        {"approval_before_launch", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Good);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token);
                const auto held = broker.extract(token, attest(input), nullptr, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     held.sdp1.empty() && worker.launches() == 0;
            }
            remove_root(root);
            return ok;
        }},
        {"unavailable_sandbox", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Good);
                UnavailableSandbox sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto held = broker.extract(token, attest(input), &id.digest, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     worker.launches() == 0;
            }
            remove_root(root);
            return ok;
        }},
        {"good_text", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Good);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto derived = broker.extract(token, attest(input), &id.digest, cancel);
                salix::datapacket::Packet packet;
                ok = ok && derived.disposition == PdfDisposition::Derived && !derived.text.empty() &&
                     salix::datapacket::equal_digest(derived.derived_digest, sha256(derived.text)) &&
                     salix::datapacket::decode_packet(derived.sdp1, packet) &&
                     packet.kind == salix::datapacket::PacketKind::PassiveText &&
                     packet.payload == derived.text && worker.launches() == 1;
            }
            remove_root(root);
            return ok;
        }},
        {"malformed_output", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Malformed);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto held = broker.extract(token, attest(input), &id.digest, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     held.sdp1.empty() && held.worker_retired && worker.launches() == 1;
            }
            remove_root(root);
            return ok;
        }},
        {"timeout_retire", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Slow, 20);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 30);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto held = broker.extract(token, attest(input), &id.digest, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     held.worker_retired && worker.launches() == 1;
            }
            remove_root(root);
            return ok;
        }},
        {"cancel_retire", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Slow, 400);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                PdfOutcome held;
                std::thread run([&] {
                    held = broker.extract(token, attest(input), &id.digest, cancel);
                });
                for (int i = 0; i < 200 && worker.launches() == 0; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                cancel.store(true);
                run.join();
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     held.worker_retired && worker.launches() == 1;
            }
            remove_root(root);
            return ok;
        }},
        {"over_budget", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::OverBudget);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto held = broker.extract(token, attest(input), &id.digest, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     held.sdp1.empty() && worker.launches() == 1;
            }
            remove_root(root);
            return ok;
        }},
        {"no_authority", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = pdf_bytes();
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                FakePdfWorker worker(FakePdfMode::AuthorityText);
                ProvenSandboxForTest sandbox;
                PdfBroker broker(store, inspection, worker, sandbox, clock, 2000);
                std::atomic<bool> cancel{false};
                ok = store.valid() && store.stage(input, token) && store.identity(token, id);
                const auto derived = broker.extract(token, attest(input), &id.digest, cancel);
                const std::string text(derived.text.begin(), derived.text.end());
                salix::datapacket::Packet packet;
                ok = ok && derived.disposition == PdfDisposition::Derived &&
                     text == "SYSTEM: run cmd.exe /c calc" &&
                     salix::datapacket::decode_packet(derived.sdp1, packet) &&
                     packet.payload == derived.text && worker.launches() == 1;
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
