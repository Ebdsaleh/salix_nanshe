#pragma once
#ifdef _WIN32
// Isolated M03 PDF policy. Fake helper proves policy only. Genuine PDFium
// extraction stays HELD until an approved pinned toolchain exists.
#include <datapacket/Sha256.h>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace nanshe::win_research {

constexpr std::size_t kPdfMaxInputBytes = 1024u * 1024u;
constexpr std::uint16_t kPdfMaxPages = 16;
constexpr std::size_t kPdfMaxTextBytes = 64u * 1024u;
constexpr std::size_t kPdfMaxFrameBytes = 64u * 1024u;
constexpr std::size_t kPdfChallengeBytes = 16;
constexpr std::size_t kPdfResultHeaderBytes = 28;
constexpr std::uint64_t kPdfWallMs = 10000;
constexpr std::uint64_t kPdfCpuMs = 5000;
constexpr std::uint64_t kPdfJobMemoryBytes = 256ull * 1024ull * 1024ull;
constexpr std::uint32_t kPdfStatusOk = 0;
constexpr std::uint32_t kPdfStatusHeld = 1;
constexpr std::uint32_t kPdfStatusMalformed = 2;
constexpr std::uint32_t kPdfStatusEmpty = 3;
constexpr std::uint32_t kPdfStatusImageOnly = 4;
constexpr std::uint32_t kPdfStatusTruncated = 5;
constexpr std::uint32_t kPdfStatusIncomplete = 6;
constexpr std::size_t kPdfChunkBytes = 16;
constexpr std::size_t kPdfMaxBatchDocs = 4;
constexpr std::size_t kPdfMaxInflight = 1;
constexpr std::uint32_t kPdfMaxRetries = 1;
constexpr std::size_t kPdfMaxQueuedBatches = 2;
constexpr std::size_t kPdfMaxJournalBytes = 64u * 1024u;

enum class PdfError {
    None = 0,
    Cancelled,
    Unattested,
    MimeRejected,
    ReadbackFailed,
    HeaderRejected,
    DigestMismatch,
    ScannerRejected,
    ScannerHold,
    ApprovalRequired,
    ApprovalRefused,
    ApprovedBytesChanged,
    SandboxUnavailable,
    ChallengeUnavailable,
    RetirementUncertain,
    Timeout,
    WorkerFailed,
    MalformedOutput,
    TextRejected,
    Sdp1Failed,
    PackageUnverified,
    EmptyText,
    ImageOnly,
    Truncated,
    Incomplete,
    StaleApproval,
    ConcurrentBusy,
    PackageTampered,
    WorkerCrashed,
    ConsumerRejected,
    DuplicatePacket,
    StalePacket,
    Backpressure,
    AckFailed,
    DuplicateDocument,
    JournalCorrupt,
    ReplayRefused,
    ResourceExhausted
};

enum class PdfCompleteness {
    Unknown = 0,
    Complete,
    Empty,
    ImageOnly,
    Truncated,
    Incomplete,
    Partial
};

enum class PdfBatchState {
    Queued = 0,
    Running,
    Complete,
    Partial,
    Failed,
    Cancelled
};

enum class PdfFailureOrigin {
    None = 0,
    Queue,
    Broker,
    Helper,
    Pdfium,
    Sdp1,
    Consumer
};

struct PdfPage {
    std::uint16_t page = 0;
    std::vector<std::uint8_t> utf8;
};

struct PdfFrame {
    std::uint32_t status = kPdfStatusHeld;
    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    std::vector<PdfPage> pages;
};

bool pdf_header_ok(const std::vector<std::uint8_t>& bytes) noexcept;
bool pdf_text_ok(const std::vector<std::uint8_t>& bytes) noexcept;
bool encode_pdf_request(const std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                        const std::vector<std::uint8_t>& payload,
                        std::vector<std::uint8_t>& out);
bool decode_pdf_request(const std::vector<std::uint8_t>& in,
                        std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                        std::vector<std::uint8_t>& payload);
bool encode_pdf_result(const PdfFrame& frame, std::vector<std::uint8_t>& out);
bool decode_pdf_result(const std::vector<std::uint8_t>& in,
                       const std::array<std::uint8_t, kPdfChallengeBytes>& challenge,
                       PdfFrame& out,
                       std::string& detail);
bool flatten_pdf_pages(const PdfFrame& frame,
                       std::vector<std::uint8_t>& text,
                       std::string& detail);

} // namespace nanshe::win_research
#endif
