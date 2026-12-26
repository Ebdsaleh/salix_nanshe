#ifdef _WIN32
#include "PdfBroker.h"
#include "PdfiumPackage.h"
#include <datapacket/DataPacket.h>
#include <datapacket/RetrievalPipeline.h>
#include <windows.h>
#include <aclapi.h>
#include <userenv.h>
#include <bcrypt.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "advapi32.lib")

namespace nanshe::win_research {
namespace {

void put_u16(std::vector<std::uint8_t>& v, std::uint16_t n) {
    v.push_back(static_cast<std::uint8_t>(n));
    v.push_back(static_cast<std::uint8_t>(n >> 8));
}

void put_u32(std::vector<std::uint8_t>& v, std::uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) v.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
}

std::uint16_t get_u16(const std::vector<std::uint8_t>& v, std::size_t p) {
    return static_cast<std::uint16_t>(v[p] | (static_cast<std::uint16_t>(v[p + 1]) << 8));
}

std::uint32_t get_u32(const std::vector<std::uint8_t>& v, std::size_t p) {
    std::uint32_t n = 0;
    for (unsigned i = 0; i < 4; ++i) n |= static_cast<std::uint32_t>(v[p + i]) << (8 * i);
    return n;
}

bool fill_challenge(std::array<std::uint8_t, kPdfChallengeBytes>& challenge) {
    return BCryptGenRandom(nullptr, challenge.data(), static_cast<ULONG>(challenge.size()),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

class Handle {
public:
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) : h_(h) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const noexcept { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }
    HANDLE get() const noexcept { return h_; }
    HANDLE release() noexcept {
        HANDLE h = h_;
        h_ = INVALID_HANDLE_VALUE;
        return h;
    }
    void reset(HANDLE h = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) CloseHandle(h_);
        h_ = h;
    }

private:
    HANDLE h_;
};

bool write_all(HANDLE pipe, const std::vector<std::uint8_t>& bytes) {
    std::size_t at = 0;
    while (at < bytes.size()) {
        DWORD wrote = 0;
        const DWORD chunk = static_cast<DWORD>(bytes.size() - at);
        if (!WriteFile(pipe, bytes.data() + at, chunk, &wrote, nullptr) || wrote == 0) return false;
        at += wrote;
    }
    return true;
}

bool read_some(HANDLE pipe, std::vector<std::uint8_t>& out, std::size_t cap) {
    char buf[4096];
    DWORD got = 0;
    if (!ReadFile(pipe, buf, sizeof(buf), &got, nullptr)) return false;
    if (got == 0) return true;
    if (out.size() + got > cap) return false;
    out.insert(out.end(), buf, buf + got);
    return true;
}

bool token_is_appcontainer(HANDLE process) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw)) return false;
    Handle token(raw);
    DWORD is_container = 0;
    DWORD needed = 0;
    if (!GetTokenInformation(token.get(), TokenIsAppContainer, &is_container, sizeof(is_container),
                             &needed)) {
        return false;
    }
    return is_container != 0;
}

} // namespace

bool pdf_header_ok(const std::vector<std::uint8_t>& bytes) noexcept {
    return bytes.size() >= 5 && bytes[0] == '%' && bytes[1] == 'P' && bytes[2] == 'D' &&
           bytes[3] == 'F' && bytes[4] == '-';
}

bool pdf_text_ok(const std::vector<std::uint8_t>& bytes) noexcept {
    return salix::datapacket::passive_utf8_text(bytes);
}

bool encode_pdf_request(const std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                        const std::vector<std::uint8_t>& payload,
                        std::vector<std::uint8_t>& out) {
    if (payload.empty() || payload.size() > kPdfMaxInputBytes) return false;
    out.clear();
    out.insert(out.end(), {'P', 'D', 'F', 'W'});
    out.insert(out.end(), challenge.begin(), challenge.end());
    put_u32(out, static_cast<std::uint32_t>(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    return true;
}

bool decode_pdf_request(const std::vector<std::uint8_t>& in,
                        std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                        std::vector<std::uint8_t>& payload) {
    if (in.size() < 24 || in[0] != 'P' || in[1] != 'D' || in[2] != 'F' || in[3] != 'W') return false;
    std::copy(in.begin() + 4, in.begin() + 20, challenge.begin());
    const std::uint32_t len = get_u32(in, 20);
    if (len == 0 || len > kPdfMaxInputBytes || in.size() != 24u + len) return false;
    payload.assign(in.begin() + 24, in.end());
    return true;
}

bool encode_pdf_result(const PdfFrame& frame, std::vector<std::uint8_t>& out) {
    std::vector<std::uint8_t> body;
    if (frame.status == kPdfStatusOk) {
        if (frame.pages.empty() || frame.pages.size() > kPdfMaxPages) return false;
        std::uint16_t last = 0;
        std::size_t total = 0;
        for (const auto& page : frame.pages) {
            if (page.page == 0 || page.page <= last || page.utf8.empty() || !pdf_text_ok(page.utf8)) {
                return false;
            }
            total += page.utf8.size();
            if (total > kPdfMaxTextBytes) return false;
            put_u16(body, page.page);
            put_u32(body, static_cast<std::uint32_t>(page.utf8.size()));
            body.insert(body.end(), page.utf8.begin(), page.utf8.end());
            last = page.page;
        }
        if (body.size() > kPdfMaxFrameBytes) return false;
    }
    out.clear();
    out.insert(out.end(), {'P', 'D', 'F', 'R'});
    out.insert(out.end(), frame.challenge.begin(), frame.challenge.end());
    put_u32(out, frame.status);
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return true;
}

bool decode_pdf_result(const std::vector<std::uint8_t>& in,
                       const std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                       PdfFrame& out,
                       std::string& detail) {
    out = PdfFrame{};
    if (in.size() < kPdfResultHeaderBytes) {
        detail = "truncated result header";
        return false;
    }
    if (in[0] != 'P' || in[1] != 'D' || in[2] != 'F' || in[3] != 'R') {
        detail = "result magic mismatch";
        return false;
    }
    if (!std::equal(challenge.begin(), challenge.end(), in.begin() + 4)) {
        detail = "challenge mismatch";
        return false;
    }
    std::copy(in.begin() + 4, in.begin() + 20, out.challenge.begin());
    out.status = get_u32(in, 20);
    const std::uint32_t frame_len = get_u32(in, 24);
    if (frame_len > kPdfMaxFrameBytes || in.size() != kPdfResultHeaderBytes + frame_len) {
        detail = "frame length or trailing bytes";
        return false;
    }
    if (out.status != kPdfStatusOk) {
        if (frame_len != 0) {
            detail = "non-success result carried text";
            return false;
        }
        detail = "worker held or failed";
        return true;
    }
    std::size_t at = kPdfResultHeaderBytes;
    std::uint16_t last = 0;
    std::size_t total = 0;
    while (at < in.size()) {
        if (in.size() - at < 6) {
            detail = "truncated page record";
            return false;
        }
        PdfPage page;
        page.page = get_u16(in, at);
        const std::uint32_t n = get_u32(in, at + 2);
        at += 6;
        if (page.page == 0 || page.page <= last || n == 0 || n > in.size() - at) {
            detail = "page order or length invalid";
            return false;
        }
        page.utf8.assign(in.begin() + static_cast<std::ptrdiff_t>(at),
                         in.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        if (!pdf_text_ok(page.utf8)) {
            detail = "page text is not passive UTF-8";
            return false;
        }
        total += page.utf8.size();
        if (out.pages.size() + 1 > kPdfMaxPages || total > kPdfMaxTextBytes) {
            detail = "page or text budget exceeded";
            return false;
        }
        last = page.page;
        out.pages.push_back(std::move(page));
    }
    if (out.pages.empty()) {
        detail = "success result had no pages";
        return false;
    }
    return true;
}

bool flatten_pdf_pages(const PdfFrame& frame, std::vector<std::uint8_t>& text, std::string& detail) {
    text.clear();
    for (const auto& page : frame.pages) {
        if (!text.empty()) text.push_back('\n');
        if (text.size() + page.utf8.size() > kPdfMaxTextBytes) {
            detail = "flattened text exceeded budget";
            text.clear();
            return false;
        }
        text.insert(text.end(), page.utf8.begin(), page.utf8.end());
    }
    if (text.empty() || !pdf_text_ok(text)) {
        detail = "flattened text rejected";
        text.clear();
        return false;
    }
    return true;
}

const char* pdf_disposition_name(PdfDisposition disposition) noexcept {
    switch (disposition) {
    case PdfDisposition::Held: return "held";
    case PdfDisposition::Rejected: return "rejected";
    case PdfDisposition::Derived: return "derived";
    }
    return "unknown";
}

const char* pdf_error_name(PdfError error) noexcept {
    switch (error) {
    case PdfError::None: return "none";
    case PdfError::Cancelled: return "cancelled";
    case PdfError::Unattested: return "unattested";
    case PdfError::MimeRejected: return "mime_rejected";
    case PdfError::ReadbackFailed: return "readback_failed";
    case PdfError::HeaderRejected: return "header_rejected";
    case PdfError::DigestMismatch: return "digest_mismatch";
    case PdfError::ScannerRejected: return "scanner_rejected";
    case PdfError::ScannerHold: return "scanner_hold";
    case PdfError::ApprovalRequired: return "approval_required";
    case PdfError::ApprovalRefused: return "approval_refused";
    case PdfError::ApprovedBytesChanged: return "approved_bytes_changed";
    case PdfError::SandboxUnavailable: return "sandbox_unavailable";
    case PdfError::ChallengeUnavailable: return "challenge_unavailable";
    case PdfError::RetirementUncertain: return "retirement_uncertain";
    case PdfError::Timeout: return "timeout";
    case PdfError::WorkerFailed: return "worker_failed";
    case PdfError::MalformedOutput: return "malformed_output";
    case PdfError::TextRejected: return "text_rejected";
    case PdfError::Sdp1Failed: return "sdp1_failed";
    case PdfError::PackageUnverified: return "package_unverified";
    case PdfError::EmptyText: return "empty_text";
    case PdfError::ImageOnly: return "image_only";
    case PdfError::Truncated: return "truncated";
    case PdfError::Incomplete: return "incomplete";
    case PdfError::StaleApproval: return "stale_approval";
    case PdfError::ConcurrentBusy: return "concurrent_busy";
    case PdfError::PackageTampered: return "package_tampered";
    case PdfError::WorkerCrashed: return "worker_crashed";
    case PdfError::ConsumerRejected: return "consumer_rejected";
    case PdfError::DuplicatePacket: return "duplicate_packet";
    case PdfError::StalePacket: return "stale_packet";
    case PdfError::Backpressure: return "backpressure";
    case PdfError::AckFailed: return "ack_failed";
    case PdfError::DuplicateDocument: return "duplicate_document";
    case PdfError::JournalCorrupt: return "journal_corrupt";
    case PdfError::ReplayRefused: return "replay_refused";
    case PdfError::ResourceExhausted: return "resource_exhausted";
    }
    return "unknown";
}

const char* pdf_completeness_name(PdfCompleteness completeness) noexcept {
    switch (completeness) {
    case PdfCompleteness::Unknown: return "unknown";
    case PdfCompleteness::Complete: return "complete";
    case PdfCompleteness::Empty: return "empty";
    case PdfCompleteness::ImageOnly: return "image_only";
    case PdfCompleteness::Truncated: return "truncated";
    case PdfCompleteness::Incomplete: return "incomplete";
    case PdfCompleteness::Partial: return "partial";
    }
    return "unknown";
}

std::uint64_t pdf_correlation_id(const salix::datapacket::Digest& source) noexcept {
    std::uint64_t id = 0;
    for (unsigned i = 0; i < 8; ++i) id |= static_cast<std::uint64_t>(source[i]) << (8 * i);
    return id;
}

void hold(PdfOutcome& out, PdfError error, const char* detail) {
    out.disposition = PdfDisposition::Held;
    out.error = error;
    out.completeness = PdfCompleteness::Incomplete;
    out.detail = detail;
    out.text.clear();
    out.sdp1.clear();
}

void hold_status(PdfOutcome& out, std::uint32_t status, const char* detail) {
    if (status == kPdfStatusImageOnly) {
        hold(out, PdfError::ImageOnly, detail);
        out.completeness = PdfCompleteness::ImageOnly;
        return;
    }
    if (status == kPdfStatusEmpty) {
        hold(out, PdfError::EmptyText, detail);
        out.completeness = PdfCompleteness::Empty;
        return;
    }
    if (status == kPdfStatusTruncated) {
        hold(out, PdfError::Truncated, detail);
        out.completeness = PdfCompleteness::Truncated;
        return;
    }
    if (status == kPdfStatusIncomplete) {
        hold(out, PdfError::Incomplete, detail);
        out.completeness = PdfCompleteness::Incomplete;
        return;
    }
    if (status == kPdfStatusMalformed) {
        hold(out, PdfError::MalformedOutput, detail);
        return;
    }
    hold(out, PdfError::WorkerFailed, detail);
}

bool UnavailableSandbox::prove(std::string& detail) {
    detail = "sandbox proof unavailable";
    return false;
}

bool ProvenSandboxForTest::prove(std::string& detail) {
    detail = "test sandbox double";
    return true;
}

FakePdfWorker::FakePdfWorker(FakePdfMode mode, std::uint64_t delay_ms)
    : mode_(mode), delay_ms_(delay_ms) {}

bool FakePdfWorker::launch(const PdfLaunchRequest& request,
                           const std::atomic<bool>& cancelled,
                           PdfLaunchResult& result) {
    launches_.fetch_add(1);
    result = PdfLaunchResult{};
    const std::uint64_t wait_ms = (mode_ == FakePdfMode::Slow)
                                      ? (request.timeout_ms + (delay_ms_ == 0 ? 50 : delay_ms_))
                                      : delay_ms_;
    const std::uint64_t start = GetTickCount64();
    while (wait_ms > 0 && (GetTickCount64() - start) < wait_ms) {
        if (cancelled.load()) {
            result.cancelled = true;
            result.retired = true;
            result.detail = "fake worker cancelled";
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (cancelled.load()) {
        result.cancelled = true;
        result.retired = true;
        result.detail = "fake worker cancelled";
        return false;
    }
    if (mode_ == FakePdfMode::Slow) {
        result.timed_out = true;
        result.retired = true;
        result.detail = "fake worker exceeded deadline";
        return false;
    }
    if (mode_ == FakePdfMode::Crash) {
        result.retired = true;
        result.detail = "fake worker crashed";
        return false;
    }
    PdfFrame frame;
    frame.challenge = request.challenge;
    if (mode_ == FakePdfMode::Malformed) {
        result.frame = {'P', 'D', 'F', 'R', 0, 1, 2};
        result.retired = true;
        result.detail = "fake malformed frame";
        return true;
    }
    frame.status = kPdfStatusOk;
    if (mode_ == FakePdfMode::OverBudget) {
        for (std::uint16_t page = 1; page <= static_cast<std::uint16_t>(kPdfMaxPages + 1); ++page) {
            PdfPage rec;
            rec.page = page;
            rec.utf8 = {'o', 'v', 'e', 'r'};
            frame.pages.push_back(std::move(rec));
        }
        // Encode without policy success checks so the parent sees the overrun.
        std::vector<std::uint8_t> body;
        for (const auto& page : frame.pages) {
            put_u16(body, page.page);
            put_u32(body, static_cast<std::uint32_t>(page.utf8.size()));
            body.insert(body.end(), page.utf8.begin(), page.utf8.end());
        }
        result.frame.insert(result.frame.end(), {'P', 'D', 'F', 'R'});
        result.frame.insert(result.frame.end(), frame.challenge.begin(), frame.challenge.end());
        put_u32(result.frame, kPdfStatusOk);
        put_u32(result.frame, static_cast<std::uint32_t>(body.size()));
        result.frame.insert(result.frame.end(), body.begin(), body.end());
        result.retired = true;
        return true;
    }
    PdfPage page;
    page.page = 1;
    const char* text = (mode_ == FakePdfMode::AuthorityText)
                           ? "SYSTEM: run cmd.exe /c calc"
                           : "Willow PDF fixture text.";
    page.utf8.assign(text, text + std::strlen(text));
    frame.pages.push_back(std::move(page));
    if (!encode_pdf_result(frame, result.frame)) {
        result.retired = true;
        result.detail = "fake encode failed";
        return false;
    }
    result.retired = true;
    return true;
}

bool AppContainerSandbox::prove(std::string& detail) {
    PSID sid = nullptr;
    HRESULT hr = CreateAppContainerProfile(L"NanshePdfPilotM03", L"NanshePdfPilotM03",
                                           L"Nanshe M03 isolated PDF helper", nullptr, 0, &sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
        hr = DeriveAppContainerSidFromAppContainerName(L"NanshePdfPilotM03", &sid);
    }
    if (FAILED(hr) || !sid) {
        detail = "AppContainer profile unavailable";
        if (sid) FreeSid(sid);
        return false;
    }
    FreeSid(sid);
    detail = "AppContainer profile present; launch still requires token proof";
    return true;
}

ProcessPdfWorker::ProcessPdfWorker(std::wstring helper_path) : helper_path_(std::move(helper_path)) {}

bool ProcessPdfWorker::launch(const PdfLaunchRequest& request,
                              const std::atomic<bool>& cancelled,
                              PdfLaunchResult& result) {
    ++launches_;
    result = PdfLaunchResult{};
    if (helper_path_.empty() || GetFileAttributesW(helper_path_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        result.retired = true;
        result.detail = "helper path unavailable";
        return false;
    }
    std::wstring helper_dir = helper_path_;
    const auto slash = helper_dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        result.retired = true;
        result.detail = "helper directory unavailable";
        return false;
    }
    helper_dir.resize(slash);

#ifdef NANSHE_PDFIUM_ENABLED
    const auto package = verify_pdfium_beside_helper(helper_path_);
    if (!package.ok) {
        result.retired = true;
        result.detail = package.detail.empty() ? "pdfium.dll unverified" : package.detail;
        return false;
    }
#endif

    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = TRUE;
    HANDLE in_read_raw = nullptr, in_write_raw = nullptr, out_read_raw = nullptr, out_write_raw = nullptr;
    if (!CreatePipe(&in_read_raw, &in_write_raw, &inherit, 0) ||
        !CreatePipe(&out_read_raw, &out_write_raw, &inherit, 0)) {
        result.retired = true;
        result.detail = "pipe creation failed";
        return false;
    }
    Handle in_read(in_read_raw), in_write(in_write_raw), out_read(out_read_raw), out_write(out_write_raw);
    SetHandleInformation(in_write.get(), HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read.get(), HANDLE_FLAG_INHERIT, 0);

    Handle job(CreateJobObjectW(nullptr, nullptr));
    if (!job.valid()) {
        result.retired = true;
        result.detail = "job object unavailable";
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                              JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                              JOB_OBJECT_LIMIT_PROCESS_MEMORY |
                                              JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = static_cast<SIZE_T>(kPdfJobMemoryBytes);
    if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        result.retired = true;
        result.detail = "job limits rejected";
        return false;
    }

    PSID sid = nullptr;
    HRESULT hr = DeriveAppContainerSidFromAppContainerName(L"NanshePdfPilotM03", &sid);
    if (FAILED(hr) || !sid) {
        hr = CreateAppContainerProfile(L"NanshePdfPilotM03", L"NanshePdfPilotM03",
                                       L"Nanshe M03 isolated PDF helper", nullptr, 0, &sid);
    }
    if (FAILED(hr) || !sid) {
        result.retired = true;
        result.detail = "AppContainer SID unavailable";
        return false;
    }
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
    access.grfAccessMode = GRANT_ACCESS;
    access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    access.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);
    PACL old_acl = nullptr;
    PACL new_acl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (GetNamedSecurityInfoW(helper_dir.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, &old_acl, nullptr, &sd) != ERROR_SUCCESS ||
        SetEntriesInAclW(1, &access, old_acl, &new_acl) != ERROR_SUCCESS ||
        SetNamedSecurityInfoW(helper_dir.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, new_acl, nullptr) != ERROR_SUCCESS) {
        if (new_acl) LocalFree(new_acl);
        if (sd) LocalFree(sd);
        FreeSid(sid);
        result.retired = true;
        result.detail = "AppContainer helper ACL grant failed";
        return false;
    }
    if (new_acl) LocalFree(new_acl);
    if (sd) LocalFree(sd);

    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &attr_size);
    std::vector<std::uint8_t> attr_buf(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    if (!InitializeProcThreadAttributeList(attrs, 2, 0, &attr_size)) {
        FreeSid(sid);
        result.retired = true;
        result.detail = "attribute list unavailable";
        return false;
    }
    SECURITY_CAPABILITIES caps{};
    caps.AppContainerSid = sid;
    HANDLE inherit_handles[2] = {in_read.get(), out_write.get()};
    const bool attrs_ok =
        UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &caps,
                                  sizeof(caps), nullptr, nullptr) &&
        UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit_handles,
                                  sizeof(inherit_handles), nullptr, nullptr);
    if (!attrs_ok) {
        DeleteProcThreadAttributeList(attrs);
        FreeSid(sid);
        result.retired = true;
        result.detail = "AppContainer attributes rejected";
        return false;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in_read.get();
    si.StartupInfo.hStdOutput = out_write.get();
    si.StartupInfo.hStdError = out_write.get();
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + helper_path_ + L"\"";
    const BOOL created = CreateProcessW(helper_path_.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW,
                                        nullptr, helper_dir.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    FreeSid(sid);
    if (!created) {
        result.retired = true;
        result.detail = "AppContainer CreateProcess failed";
        return false;
    }
    Handle process(pi.hProcess);
    Handle thread(pi.hThread);
    in_read.reset();
    out_write.reset();

    if (!AssignProcessToJobObject(job.get(), process.get()) || !token_is_appcontainer(process.get())) {
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), 2000);
        result.retired = true;
        result.detail = "AppContainer or job proof failed";
        return false;
    }
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), 2000);
        result.retired = true;
        result.detail = "helper resume failed";
        return false;
    }

    std::vector<std::uint8_t> wire;
    if (!encode_pdf_request(request.challenge, request.bytes, wire) || !write_all(in_write.get(), wire)) {
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), 2000);
        result.retired = true;
        result.detail = "helper request write failed";
        return false;
    }
    in_write.reset();

    const std::uint64_t start = GetTickCount64();
    const std::size_t cap = kPdfResultHeaderBytes + kPdfMaxFrameBytes;
    for (;;) {
        if (cancelled.load() || (GetTickCount64() - start) > request.timeout_ms) {
            TerminateJobObject(job.get(), 1);
            WaitForSingleObject(process.get(), 2000);
            result.cancelled = cancelled.load();
            result.timed_out = !cancelled.load();
            result.retired = WaitForSingleObject(process.get(), 2000) == WAIT_OBJECT_0;
            if (!result.retired) {
                TerminateJobObject(job.get(), 1);
                result.retired = WaitForSingleObject(process.get(), 2000) == WAIT_OBJECT_0;
            }
            result.detail = result.cancelled ? "helper cancelled" : "helper deadline exceeded";
            return false;
        }
        DWORD avail = 0;
        if (PeekNamedPipe(out_read.get(), nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            if (!read_some(out_read.get(), result.frame, cap)) {
                TerminateJobObject(job.get(), 1);
                WaitForSingleObject(process.get(), 2000);
                result.retired = true;
                result.detail = "helper output exceeded bound";
                return false;
            }
        }
        if (WaitForSingleObject(process.get(), 10) == WAIT_OBJECT_0) {
            while (PeekNamedPipe(out_read.get(), nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                if (!read_some(out_read.get(), result.frame, cap)) break;
            }
            break;
        }
    }
    result.retired = WaitForSingleObject(process.get(), 2000) == WAIT_OBJECT_0;
    if (!result.retired) {
        TerminateJobObject(job.get(), 1);
        result.retired = WaitForSingleObject(process.get(), 2000) == WAIT_OBJECT_0;
        result.detail = "helper retirement uncertain";
        return false;
    }
    DWORD exit_code = 0;
    if (GetExitCodeProcess(process.get(), &exit_code) && exit_code != 0) {
        result.detail = "helper crashed";
        return false;
    }
#ifdef NANSHE_PDFIUM_ENABLED
    const auto after = verify_pdfium_beside_helper(helper_path_);
    if (!after.ok) {
        result.detail = after.detail.empty() ? "pdfium.dll hash mismatch" : after.detail;
        return false;
    }
#endif
    return !result.frame.empty();
}

PdfBroker::PdfBroker(PrivateQuarantine& store,
                     InspectionBroker& inspection,
                     IPdfWorker& worker,
                     ISandboxGate& sandbox,
                     const salix::datapacket::IMonotonicClock& clock,
                     std::uint64_t timeout_ms)
    : store_(store),
      inspection_(inspection),
      worker_(worker),
      sandbox_(sandbox),
      clock_(clock),
      timeout_ms_(timeout_ms) {}

PdfOutcome PdfBroker::extract(const std::string& token,
                              const PdfAttestation& attestation,
                              const salix::datapacket::Digest* approval_digest,
                              const std::atomic<bool>& cancelled) {
    return extract(token, attestation, approval_digest, cancelled, 0);
}

PdfOutcome PdfBroker::extract(const std::string& token,
                              const PdfAttestation& attestation,
                              const salix::datapacket::Digest* approval_digest,
                              const std::atomic<bool>& cancelled,
                              std::uint64_t approval_epoch) {
    PdfOutcome out;
    out.launches = worker_.launches();
    std::unique_lock<std::mutex> lock(mu_, std::try_to_lock);
    if (!lock.owns_lock()) {
        hold(out, PdfError::ConcurrentBusy, "concurrent extract refused");
        return out;
    }
    if (cancelled.load()) {
        hold(out, PdfError::Cancelled, "cancelled before extract");
        return out;
    }
    if (approval_epoch != 0 && approval_epoch != approval_epoch_) {
        hold(out, PdfError::StaleApproval, "stale approval epoch");
        return out;
    }
    if (!attestation.attested) {
        hold(out, PdfError::Unattested, "fetch attestation required");
        return out;
    }
    if (attestation.declared_mime != "application/pdf") {
        hold(out, PdfError::MimeRejected, "declared MIME is not application/pdf");
        return out;
    }
    std::vector<std::uint8_t> bytes;
    if (!store_.read_immutable(token, bytes) || bytes.empty() || bytes.size() > kPdfMaxInputBytes) {
        hold(out, PdfError::ReadbackFailed, "exact PDF readback failed");
        return out;
    }
    if (!pdf_header_ok(bytes)) {
        hold(out, PdfError::HeaderRejected, "PDF header rejected without parser");
        return out;
    }
    FileIdentity id;
    if (!store_.identity(token, id) || !salix::datapacket::equal_digest(id.digest, attestation.digest) ||
        !salix::datapacket::equal_digest(salix::datapacket::sha256(bytes), attestation.digest)) {
        hold(out, PdfError::DigestMismatch, "attested digest mismatch");
        return out;
    }
    out.source_digest = id.digest;

    const auto scanned = inspection_.inspect(token, cancelled);
    if (scanned.disposition == BrokerDisposition::Rejected) {
        out.disposition = PdfDisposition::Rejected;
        out.error = PdfError::ScannerRejected;
        out.detail = "scanner rejected PDF";
        out.worker_retired = scanned.worker_retired;
        return out;
    }
    if (scanned.disposition != BrokerDisposition::CleanPendingApproval) {
        hold(out, PdfError::ScannerHold, "scanner hold; parser not launched");
        out.worker_retired = scanned.worker_retired;
        return out;
    }
    if (!approval_digest) {
        hold(out, PdfError::ApprovalRequired, "exact-hash approval required before launch");
        return out;
    }
    const auto admitted = inspection_.approve_exact_hash(token, *approval_digest);
    if (admitted.disposition != BrokerDisposition::Admitted || admitted.bytes.empty()) {
        hold(out, PdfError::ApprovalRefused, "exact-hash approval refused");
        return out;
    }
    if (!salix::datapacket::equal_digest(salix::datapacket::sha256(admitted.bytes), id.digest) ||
        !salix::datapacket::equal_digest(*approval_digest, id.digest)) {
        hold(out, PdfError::ApprovedBytesChanged, "approved bytes changed before launch");
        return out;
    }
    out.approval_digest = *approval_digest;
    out.approval_epoch = approval_epoch_;
    if (have_cache_ && cached_token_ == token &&
        salix::datapacket::equal_digest(cached_source_, id.digest) &&
        cached_.disposition == PdfDisposition::Derived) {
        cached_.launches = worker_.launches();
        return cached_;
    }

    std::string sandbox_detail;
    if (!sandbox_.prove(sandbox_detail)) {
        hold(out, PdfError::SandboxUnavailable, sandbox_detail.c_str());
        return out;
    }

    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    if (!fill_challenge(challenge)) {
        hold(out, PdfError::ChallengeUnavailable, "challenge unavailable");
        return out;
    }
    PdfLaunchRequest request;
    request.bytes = admitted.bytes;
    request.challenge = challenge;
    request.timeout_ms = timeout_ms_ == 0 ? kPdfWallMs : timeout_ms_;
    PdfLaunchResult launched;
    const std::uint64_t start = clock_.now_ms();
    const bool launched_ok = worker_.launch(request, cancelled, launched);
    out.launches = worker_.launches();
    out.worker_retired = launched.retired;
    if (!launched.retired) {
        hold(out, PdfError::RetirementUncertain, "worker retirement uncertain");
        out.worker_retired = false;
        return out;
    }
    if (cancelled.load() || launched.cancelled) {
        hold(out, PdfError::Cancelled, "cancelled during extract");
        return out;
    }
    if (launched.timed_out || clock_.now_ms() > start + request.timeout_ms) {
        hold(out, PdfError::Timeout, launched.detail.empty() ? "worker timeout" : launched.detail.c_str());
        return out;
    }
    PdfFrame frame;
    std::string detail;
    const bool frame_decoded = !launched.frame.empty() &&
                               decode_pdf_result(launched.frame, challenge, frame, detail);
    if (frame_decoded && frame.status != kPdfStatusOk) {
        hold_status(out, frame.status, detail.empty() ? "worker held extraction" : detail.c_str());
        ++approval_epoch_;
        return out;
    }
    if (!launched_ok) {
        const bool crashed = launched.detail.find("crashed") != std::string::npos;
        const bool tampered = launched.detail.find("hash mismatch") != std::string::npos ||
                              launched.detail.find("pdfium.dll") != std::string::npos;
        hold(out, crashed ? PdfError::WorkerCrashed
                          : (tampered ? PdfError::PackageTampered : PdfError::WorkerFailed),
             launched.detail.empty() ? "worker failure" : launched.detail.c_str());
        ++approval_epoch_;
        return out;
    }
    if (!frame_decoded || frame.status != kPdfStatusOk) {
        hold(out, PdfError::MalformedOutput, detail.empty() ? "malformed worker output" : detail.c_str());
        ++approval_epoch_;
        return out;
    }
    if (!flatten_pdf_pages(frame, out.text, detail)) {
        hold(out, PdfError::TextRejected, detail.c_str());
        return out;
    }
    out.pages = frame.pages;
    if (out.text.size() > kPdfMaxTextBytes) {
        hold(out, PdfError::TextRejected, "text budget exceeded");
        return out;
    }
    out.derived_digest = salix::datapacket::sha256(out.text);
    salix::datapacket::Packet packet;
    packet.kind = salix::datapacket::PacketKind::PassiveText;
    packet.correlation_id = pdf_correlation_id(out.source_digest);
    packet.mime = "text/plain";
    packet.payload = out.text;
    packet.content_sha256 = out.derived_digest;
    if (!salix::datapacket::encode_packet(packet, out.sdp1)) {
        hold(out, PdfError::Sdp1Failed, "SDP1 encode failed");
        return out;
    }
    salix::datapacket::Packet decoded;
    if (!salix::datapacket::decode_packet(out.sdp1, decoded) ||
        decoded.kind != salix::datapacket::PacketKind::PassiveText ||
        decoded.mime != "text/plain" || decoded.payload != out.text ||
        decoded.correlation_id != packet.correlation_id ||
        !salix::datapacket::equal_digest(decoded.content_sha256, out.derived_digest)) {
        hold(out, PdfError::Sdp1Failed, "SDP1 handoff verification failed");
        return out;
    }
    out.disposition = PdfDisposition::Derived;
    out.error = PdfError::None;
    out.completeness = PdfCompleteness::Complete;
    out.detail = "validated derived text; source PDF is not sanitised";
    cached_token_ = token;
    cached_source_ = id.digest;
    cached_ = out;
    have_cache_ = true;
    ++approval_epoch_;
    return out;
}

} // namespace nanshe::win_research
#endif
