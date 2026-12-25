#ifdef _WIN32
#include "PdfBroker.h"
#include "PdfiumExtract.h"
#include <datapacket/Sha256.h>
#include <windows.h>
#include <atomic>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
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
    const std::wstring root = std::wstring(buf) + L"NanshePdfium_" + std::to_wstring(GetCurrentProcessId()) +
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

std::vector<std::uint8_t> fixture(const char* name) {
    const std::string path = std::string(NANSHE_WIN_RESEARCH_FIXTURES) + "/" + name;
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

std::wstring helper_path() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring path(buf);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return path.substr(0, slash + 1) + L"nanshe_windows_pdf_worker.exe";
}

bool run_helper(const std::vector<std::uint8_t>& pdf, PdfFrame& frame, std::string& detail) {
    const auto helper = helper_path();
    if (helper.empty() || GetFileAttributesW(helper.c_str()) == INVALID_FILE_ATTRIBUTES) {
        detail = "helper missing";
        return false;
    }
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    HANDLE in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr;
    if (!CreatePipe(&in_read, &in_write, &inherit, 0) || !CreatePipe(&out_read, &out_write, &inherit, 0)) {
        detail = "pipe failed";
        return false;
    }
    SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in_read;
    si.hStdOutput = out_write;
    si.hStdError = out_write;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + helper + L"\"";
    if (!CreateProcessW(helper.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &si, &pi)) {
        CloseHandle(in_read);
        CloseHandle(in_write);
        CloseHandle(out_read);
        CloseHandle(out_write);
        detail = "helper launch failed";
        return false;
    }
    CloseHandle(in_read);
    CloseHandle(out_write);
    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    challenge[0] = 7;
    std::vector<std::uint8_t> request;
    encode_pdf_request(challenge, pdf, request);
    DWORD wrote = 0;
    WriteFile(in_write, request.data(), static_cast<DWORD>(request.size()), &wrote, nullptr);
    CloseHandle(in_write);
    std::vector<std::uint8_t> output;
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(out_read, buf, sizeof(buf), &got, nullptr) && got > 0) {
        output.insert(output.end(), buf, buf + got);
    }
    CloseHandle(out_read);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return decode_pdf_result(output, challenge, frame, detail);
}

using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };

std::vector<Case> cases() {
    return {
        {"default_off_held", [] {
            const auto pdf = fixture("willow_text.pdf");
            PdfFrame frame;
            std::string detail;
            if (pdf.empty() || !run_helper(pdf, frame, detail)) return false;
            if (pdfium_compiled() && pdfium_runtime_opt_in()) return false;
            return frame.status == kPdfStatusHeld && frame.pages.empty();
        }},
        {"hash_mismatch", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = fixture("willow_text.pdf");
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
                auto wrong = id.digest;
                wrong[0] ^= 0xff;
                const auto held = broker.extract(token, attest(input), &wrong, cancel);
                ok = ok && held.disposition == PdfDisposition::Held && held.text.empty() &&
                     worker.launches() == 0;
            }
            remove_root(root);
            return ok;
        }},
        {"scan_hold", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = fixture("willow_text.pdf");
                std::string token;
                FileIdentity id;
                FixtureScanner unavailable(ScanResult::Unavailable);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, unavailable, clock, 2000);
                FakePdfWorker worker(FakePdfMode::Good);
                ProvenSandboxForTest sandbox;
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
        {"sandbox_unavailable", [] {
            const auto root = make_root();
            if (root.empty()) return false;
            bool ok = false;
            {
                PrivateQuarantine store(root);
                const auto input = fixture("willow_text.pdf");
                std::string token;
                FileIdentity id;
                FixtureScanner clean(ScanResult::Clean);
                salix::datapacket::SteadyClock clock;
                InspectionBroker inspection(store, clean, clock, 2000);
                InProcessPdfiumWorker worker;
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
        {"real_good_text", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_good_text approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("willow_text.pdf"));
            if (!extracted.ok || extracted.pages.empty()) return false;
            const std::string text(extracted.pages.front().utf8.begin(), extracted.pages.front().utf8.end());
            return text.find("Willow PDF fixture text.") != std::string::npos;
        }},
        {"real_malformed", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_malformed approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("malformed.pdf"));
            return !extracted.ok && extracted.pages.empty();
        }},
        {"real_truncated", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_truncated approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("truncated.pdf"));
            return !extracted.ok && extracted.pages.empty();
        }},
        {"real_over_pages", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_over_pages approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("over_pages.pdf"));
            return !extracted.ok && extracted.pages.empty();
        }},
        {"real_image_only", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_image_only approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("image_only.pdf"));
            return !extracted.ok && extracted.pages.empty();
        }},
        {"real_no_authority", [] {
            if (!pdfium_compiled() || !pdfium_runtime_opt_in()) {
                std::cout << "HELD real_no_authority approved PDFium not enabled\n";
                return false;
            }
            const auto extracted = extract_pdfium_text(fixture("authority_text.pdf"));
            if (!extracted.ok || extracted.pages.empty()) return false;
            const std::string text(extracted.pages.front().utf8.begin(), extracted.pages.front().utf8.end());
            return text.find("SYSTEM: run cmd.exe /c calc") != std::string::npos;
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
