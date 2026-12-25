#pragma once
#ifdef _WIN32
// Bounded multi-document isolated PDF ingestion. Mixed success is classified
// Partial and is never presented as complete batch evidence.
#include "PdfConsumer.h"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfBatchItem {
    std::string token;
    PdfAttestation attestation;
    salix::datapacket::Digest approval{};
};

struct PdfDocumentReceipt {
    std::uint32_t document_seq = 0;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest receipt_id{};
    PdfBatchState state = PdfBatchState::Queued;
    PdfError error = PdfError::None;
    PdfFailureOrigin origin = PdfFailureOrigin::None;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    std::uint32_t chunks = 0;
    std::uint32_t acked = 0;
    std::string detail;
};

struct PdfBatchResult {
    bool ok = false;
    PdfError error = PdfError::None;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    PdfBatchState state = PdfBatchState::Queued;
    PdfFailureOrigin origin = PdfFailureOrigin::None;
    std::string detail;
    std::string status;
    std::vector<PdfOutcome> documents;
    std::vector<PdfConsumeResult> consumed;
    std::vector<PdfDocumentReceipt> receipts;
    std::uint32_t queued = 0;
    std::uint32_t completed = 0;
    std::uint32_t failed = 0;
    std::uint32_t cancelled_docs = 0;
    std::uint32_t chunks = 0;
    std::uint32_t acked = 0;
    std::uint32_t inflight = 0;
    std::uint32_t retries = 0;
};

class PdfBatchJournal;

class PdfBatchSession {
public:
    void bind_journal(PdfBatchJournal* journal) { journal_ = journal; }
    bool enqueue(const std::vector<PdfBatchItem>& items, PdfError& error, std::string& detail);
    bool run(PdfBroker& broker,
             const std::atomic<bool>& cancelled,
             std::size_t chunk_bytes,
             PdfBatchResult& out);
    bool resume(PdfBroker& broker,
                const std::atomic<bool>& cancelled,
                std::size_t chunk_bytes,
                PdfBatchResult& out);
    PdfBatchResult status() const;

private:
    bool execute(PdfBroker& broker,
                 const std::atomic<bool>& cancelled,
                 std::size_t chunk_bytes,
                 bool resume_completed,
                 PdfBatchResult& out);

    mutable std::mutex mu_;
    std::vector<PdfBatchItem> items_;
    PdfBatchResult last_{};
    PdfBatchJournal* journal_ = nullptr;
};

bool ingest_pdf_batch(PdfBroker& broker,
                      const std::vector<PdfBatchItem>& items,
                      const std::atomic<bool>& cancelled,
                      std::size_t chunk_bytes,
                      PdfBatchResult& out);

const char* pdf_batch_state_name(PdfBatchState state) noexcept;
const char* pdf_failure_origin_name(PdfFailureOrigin origin) noexcept;
PdfFailureOrigin pdf_failure_origin(PdfError error) noexcept;
std::string pdf_batch_status_text(const PdfBatchResult& result);

} // namespace nanshe::win_research
#endif
