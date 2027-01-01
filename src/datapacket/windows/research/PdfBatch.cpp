#ifdef _WIN32
#include "PdfBatch.h"
#include "PdfJournal.h"
#include <datapacket/Sha256.h>
#include <atomic>
#include <sstream>
#include <unordered_set>

namespace nanshe::win_research {
namespace {

std::atomic<std::size_t> g_inflight{0};

std::string digest_key(const salix::datapacket::Digest& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(digest.size() * 2, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[digest[i] & 0x0f];
    }
    return out;
}

salix::datapacket::Digest receipt_identity(const salix::datapacket::Digest& source,
                                           std::uint32_t seq,
                                           const salix::datapacket::Digest& derived) {
    std::vector<std::uint8_t> material;
    material.insert(material.end(), source.begin(), source.end());
    material.push_back(static_cast<std::uint8_t>(seq));
    material.push_back(static_cast<std::uint8_t>(seq >> 8));
    material.push_back(static_cast<std::uint8_t>(seq >> 16));
    material.push_back(static_cast<std::uint8_t>(seq >> 24));
    material.insert(material.end(), derived.begin(), derived.end());
    return salix::datapacket::sha256(material);
}

void fail_batch(PdfBatchResult& out, PdfError error, PdfCompleteness completeness,
                PdfBatchState state, const char* detail) {
    out.ok = false;
    out.error = error;
    out.completeness = completeness;
    out.state = state;
    out.origin = pdf_failure_origin(error);
    out.detail = detail;
    out.status = pdf_batch_status_text(out);
}

void refresh_counters(PdfBatchResult& out) {
    out.completed = 0;
    out.failed = 0;
    out.cancelled_docs = 0;
    out.chunks = 0;
    out.acked = 0;
    for (const auto& receipt : out.receipts) {
        out.chunks += receipt.chunks;
        out.acked += receipt.acked;
        if (receipt.state == PdfBatchState::Complete) ++out.completed;
        else if (receipt.state == PdfBatchState::Cancelled) ++out.cancelled_docs;
        else if (receipt.state == PdfBatchState::Failed || receipt.state == PdfBatchState::Partial) {
            ++out.failed;
        }
    }
    out.status = pdf_batch_status_text(out);
}

PdfOutcome extract_with_retry(PdfBroker& broker,
                              const PdfBatchItem& item,
                              const std::atomic<bool>& cancelled,
                              std::uint32_t& retries) {
    auto outcome = broker.extract(item.token, item.attestation, &item.approval, cancelled);
    if (outcome.disposition == PdfDisposition::Derived) return outcome;
    if (cancelled.load()) return outcome;
    if ((outcome.error == PdfError::Timeout || outcome.error == PdfError::WorkerCrashed) &&
        outcome.worker_retired && retries < kPdfMaxRetries) {
        ++retries;
        outcome = broker.extract(item.token, item.attestation, &item.approval, cancelled);
    }
    return outcome;
}

} // namespace

const char* pdf_batch_state_name(PdfBatchState state) noexcept {
    switch (state) {
    case PdfBatchState::Queued: return "queued";
    case PdfBatchState::Running: return "running";
    case PdfBatchState::Complete: return "complete";
    case PdfBatchState::Partial: return "partial";
    case PdfBatchState::Failed: return "failed";
    case PdfBatchState::Cancelled: return "cancelled";
    }
    return "unknown";
}

const char* pdf_failure_origin_name(PdfFailureOrigin origin) noexcept {
    switch (origin) {
    case PdfFailureOrigin::None: return "none";
    case PdfFailureOrigin::Queue: return "queue";
    case PdfFailureOrigin::Broker: return "broker";
    case PdfFailureOrigin::Helper: return "helper";
    case PdfFailureOrigin::Pdfium: return "pdfium";
    case PdfFailureOrigin::Sdp1: return "sdp1";
    case PdfFailureOrigin::Consumer: return "consumer";
    }
    return "unknown";
}

PdfFailureOrigin pdf_failure_origin(PdfError error) noexcept {
    switch (error) {
    case PdfError::None: return PdfFailureOrigin::None;
    case PdfError::Backpressure:
    case PdfError::DuplicateDocument: return PdfFailureOrigin::Queue;
    case PdfError::Timeout:
    case PdfError::WorkerFailed:
    case PdfError::WorkerCrashed:
    case PdfError::RetirementUncertain:
    case PdfError::PackageTampered:
    case PdfError::PackageUnverified:
    case PdfError::MalformedOutput: return PdfFailureOrigin::Helper;
    case PdfError::EmptyText:
    case PdfError::ImageOnly:
    case PdfError::Truncated:
    case PdfError::Incomplete:
    case PdfError::TextRejected: return PdfFailureOrigin::Pdfium;
    case PdfError::Sdp1Failed: return PdfFailureOrigin::Sdp1;
    case PdfError::ConsumerRejected:
    case PdfError::DuplicatePacket:
    case PdfError::StalePacket:
    case PdfError::AckFailed:
    case PdfError::ReplayRefused: return PdfFailureOrigin::Consumer;
    case PdfError::JournalCorrupt:
    case PdfError::ResourceExhausted: return PdfFailureOrigin::Broker;
    default: return PdfFailureOrigin::Broker;
    }
}

std::string pdf_batch_status_text(const PdfBatchResult& result) {
    std::ostringstream out;
    out << "batch=" << pdf_batch_state_name(result.state)
        << " completed=" << result.completed
        << " failed=" << result.failed
        << " cancelled=" << result.cancelled_docs
        << " queued=" << result.queued
        << " chunks=" << result.chunks
        << " acked=" << result.acked
        << " inflight=" << result.inflight
        << " retries=" << result.retries
        << " receipts=" << result.receipts.size()
        << " origin=" << pdf_failure_origin_name(result.origin)
        << " error=" << pdf_error_name(result.error);
    return out.str();
}

bool PdfBatchSession::enqueue(const std::vector<PdfBatchItem>& items, PdfError& error, std::string& detail) {
    std::lock_guard<std::mutex> lock(mu_);
    if (items.empty()) {
        error = PdfError::ConsumerRejected;
        detail = "empty batch";
        return false;
    }
    if (items.size() > kPdfMaxBatchDocs) {
        error = PdfError::Backpressure;
        detail = "batch exceeded document bound";
        return false;
    }
    items_ = items;
    last_ = PdfBatchResult{};
    last_.queued = static_cast<std::uint32_t>(items.size());
    last_.state = PdfBatchState::Queued;
    last_.status = pdf_batch_status_text(last_);
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchSession::run(PdfBroker& broker,
                          const std::atomic<bool>& cancelled,
                          std::size_t chunk_bytes,
                          PdfBatchResult& out) {
    return execute(broker, cancelled, chunk_bytes, false, out);
}

bool PdfBatchSession::resume(PdfBroker& broker,
                             const std::atomic<bool>& cancelled,
                             std::size_t chunk_bytes,
                             PdfBatchResult& out) {
    return execute(broker, cancelled, chunk_bytes, true, out);
}

PdfBatchResult PdfBatchSession::status() const {
    std::lock_guard<std::mutex> lock(mu_);
    return last_;
}

bool PdfBatchSession::execute(PdfBroker& broker,
                              const std::atomic<bool>& cancelled,
                              std::size_t chunk_bytes,
                              bool resume_completed,
                              PdfBatchResult& out) {
    std::vector<PdfBatchItem> items;
    PdfBatchResult prior;
    {
        std::lock_guard<std::mutex> lock(mu_);
        items = items_;
        prior = last_;
    }
    out = PdfBatchResult{};
    out.queued = static_cast<std::uint32_t>(items.size());
    if (items.empty()) {
        fail_batch(out, PdfError::ConsumerRejected, PdfCompleteness::Empty, PdfBatchState::Failed,
                   "empty batch");
        std::lock_guard<std::mutex> lock(mu_);
        last_ = out;
        return false;
    }
    if (cancelled.load()) {
        fail_batch(out, PdfError::Cancelled, PdfCompleteness::Incomplete, PdfBatchState::Cancelled,
                   "cancelled before batch");
        out.cancelled_docs = out.queued;
        out.status = pdf_batch_status_text(out);
        std::lock_guard<std::mutex> lock(mu_);
        last_ = out;
        return false;
    }
    if (journal_ != nullptr) {
        std::vector<PdfDocumentReceipt> journal_receipts;
        PdfError journal_error = PdfError::None;
        std::string journal_detail;
        if (!resume_completed &&
            journal_->completed_match(items, journal_receipts, journal_error, journal_detail)) {
            fail_batch(out, PdfError::ReplayRefused, PdfCompleteness::Complete, PdfBatchState::Failed,
                       "completed journal replay refused");
            out.receipts = journal_receipts;
            refresh_counters(out);
            std::lock_guard<std::mutex> lock(mu_);
            last_ = out;
            return false;
        }
        if (journal_error == PdfError::JournalCorrupt) {
            fail_batch(out, PdfError::JournalCorrupt, PdfCompleteness::Incomplete, PdfBatchState::Failed,
                       journal_detail.c_str());
            std::lock_guard<std::mutex> lock(mu_);
            last_ = out;
            return false;
        }
        if (resume_completed && prior.receipts.empty()) {
            bool recovered = false;
            if (!journal_->load(journal_receipts, recovered, journal_error, journal_detail)) {
                fail_batch(out, journal_error, PdfCompleteness::Incomplete, PdfBatchState::Failed,
                           journal_detail.c_str());
                std::lock_guard<std::mutex> lock(mu_);
                last_ = out;
                return false;
            }
            prior.receipts = journal_receipts;
            prior.documents.resize(journal_receipts.size());
            prior.consumed.resize(journal_receipts.size());
        }
    }
    const auto previous = g_inflight.fetch_add(1);
    if (previous >= kPdfMaxInflight) {
        g_inflight.fetch_sub(1);
        fail_batch(out, PdfError::Backpressure, PdfCompleteness::Incomplete, PdfBatchState::Failed,
                   "concurrent batch refused");
        out.inflight = static_cast<std::uint32_t>(kPdfMaxInflight);
        out.status = pdf_batch_status_text(out);
        std::lock_guard<std::mutex> lock(mu_);
        last_ = out;
        return false;
    }
    out.inflight = 1;
    out.state = PdfBatchState::Running;
    std::unordered_set<std::string> seen;
    std::uint32_t complete = 0;
    for (std::uint32_t seq = 0; seq < items.size(); ++seq) {
        const auto& item = items[seq];
        if (resume_completed && seq < prior.receipts.size() &&
            prior.receipts[seq].state == PdfBatchState::Complete &&
            seq < prior.documents.size() && seq < prior.consumed.size()) {
            out.documents.push_back(prior.documents[seq]);
            out.consumed.push_back(prior.consumed[seq]);
            out.receipts.push_back(prior.receipts[seq]);
            seen.insert(digest_key(item.attestation.digest));
            ++complete;
            continue;
        }
        PdfDocumentReceipt receipt;
        receipt.document_seq = seq;
        receipt.source_digest = item.attestation.digest;
        receipt.state = PdfBatchState::Running;
        if (cancelled.load()) {
            receipt.state = PdfBatchState::Cancelled;
            receipt.error = PdfError::Cancelled;
            receipt.origin = PdfFailureOrigin::Broker;
            receipt.completeness = PdfCompleteness::Incomplete;
            receipt.detail = "cancelled during queue";
            out.receipts.push_back(receipt);
            refresh_counters(out);
            fail_batch(out, PdfError::Cancelled,
                       complete == 0 ? PdfCompleteness::Incomplete : PdfCompleteness::Partial,
                       complete == 0 ? PdfBatchState::Cancelled : PdfBatchState::Partial,
                       "cancelled during batch");
            g_inflight.fetch_sub(1);
            out.inflight = 0;
            out.status = pdf_batch_status_text(out);
            std::lock_guard<std::mutex> lock(mu_);
            last_ = out;
            return false;
        }
        const auto key = digest_key(item.attestation.digest);
        if (!seen.insert(key).second) {
            PdfOutcome dup;
            dup.error = PdfError::DuplicateDocument;
            dup.completeness = PdfCompleteness::Incomplete;
            dup.detail = "duplicate document rejected";
            dup.source_digest = item.attestation.digest;
            out.documents.push_back(dup);
            receipt.state = PdfBatchState::Failed;
            receipt.error = PdfError::DuplicateDocument;
            receipt.origin = PdfFailureOrigin::Queue;
            receipt.completeness = PdfCompleteness::Incomplete;
            receipt.detail = dup.detail;
            out.receipts.push_back(receipt);
            refresh_counters(out);
            fail_batch(out, PdfError::DuplicateDocument,
                       complete == 0 ? PdfCompleteness::Incomplete : PdfCompleteness::Partial,
                       complete == 0 ? PdfBatchState::Failed : PdfBatchState::Partial,
                       "duplicate document rejected");
            g_inflight.fetch_sub(1);
            out.inflight = 0;
            out.status = pdf_batch_status_text(out);
            std::lock_guard<std::mutex> lock(mu_);
            last_ = out;
            return false;
        }
        auto outcome = extract_with_retry(broker, item, cancelled, out.retries);
        out.documents.push_back(outcome);
        PdfConsumeResult consumed;
        PdfConsumerLedger ledger;
        const bool consumed_ok = outcome.disposition == PdfDisposition::Derived &&
                                 consume_pdf_outcome(outcome, cancelled, chunk_bytes, seq, ledger, consumed);
        out.consumed.push_back(consumed);
        receipt.source_digest = outcome.source_digest;
        receipt.chunks = static_cast<std::uint32_t>(consumed.chunks.size());
        receipt.acked = 0;
        for (const auto& chunk : consumed.chunks) {
            if (chunk.acknowledged) ++receipt.acked;
        }
        if (consumed_ok) {
            receipt.state = PdfBatchState::Complete;
            receipt.completeness = PdfCompleteness::Complete;
            receipt.receipt_id = receipt_identity(outcome.source_digest, seq, outcome.derived_digest);
            receipt.detail = "document consumed and acknowledged";
            out.receipts.push_back(receipt);
            if (journal_ != nullptr) {
                PdfError journal_error = PdfError::None;
                std::string journal_detail;
                if (!journal_->append_receipt(receipt, journal_error, journal_detail) ||
                    !journal_->checkpoint(journal_error, journal_detail)) {
                    refresh_counters(out);
                    fail_batch(out, journal_error, PdfCompleteness::Partial, PdfBatchState::Partial,
                               journal_detail.c_str());
                    g_inflight.fetch_sub(1);
                    out.inflight = 0;
                    out.status = pdf_batch_status_text(out);
                    std::lock_guard<std::mutex> lock(mu_);
                    last_ = out;
                    return false;
                }
            }
            ++complete;
            continue;
        }
        receipt.state = cancelled.load() || outcome.error == PdfError::Cancelled
                            ? PdfBatchState::Cancelled
                            : PdfBatchState::Failed;
        receipt.error = consumed.error != PdfError::None ? consumed.error : outcome.error;
        receipt.origin = pdf_failure_origin(receipt.error);
        receipt.completeness = consumed.completeness == PdfCompleteness::Unknown
                                   ? outcome.completeness
                                   : consumed.completeness;
        receipt.detail = consumed.detail.empty() ? outcome.detail : consumed.detail;
        out.receipts.push_back(receipt);
        refresh_counters(out);
        const bool cancelled_now = receipt.state == PdfBatchState::Cancelled;
        fail_batch(out, receipt.error == PdfError::None ? PdfError::Incomplete : receipt.error,
                   complete > 0 ? PdfCompleteness::Partial
                                : (receipt.completeness == PdfCompleteness::Unknown
                                       ? PdfCompleteness::Incomplete
                                       : receipt.completeness),
                   cancelled_now ? (complete > 0 ? PdfBatchState::Partial : PdfBatchState::Cancelled)
                                 : (complete > 0 ? PdfBatchState::Partial : PdfBatchState::Failed),
                   complete > 0 ? "mixed batch is not complete evidence" : "batch document failed closed");
        g_inflight.fetch_sub(1);
        out.inflight = 0;
        out.status = pdf_batch_status_text(out);
        std::lock_guard<std::mutex> lock(mu_);
        last_ = out;
        return false;
    }
    refresh_counters(out);
    out.ok = complete == items.size();
    out.error = PdfError::None;
    out.completeness = PdfCompleteness::Complete;
    out.state = PdfBatchState::Complete;
    out.origin = PdfFailureOrigin::None;
    out.detail = "bounded multi-document batch consumed";
    g_inflight.fetch_sub(1);
    out.inflight = 0;
    out.status = pdf_batch_status_text(out);
    std::lock_guard<std::mutex> lock(mu_);
    last_ = out;
    return out.ok;
}

bool ingest_pdf_batch(PdfBroker& broker,
                      const std::vector<PdfBatchItem>& items,
                      const std::atomic<bool>& cancelled,
                      std::size_t chunk_bytes,
                      PdfBatchResult& out) {
    PdfBatchSession session;
    PdfError error = PdfError::None;
    std::string detail;
    if (!session.enqueue(items, error, detail)) {
        out = PdfBatchResult{};
        fail_batch(out, error,
                   items.empty() ? PdfCompleteness::Empty : PdfCompleteness::Incomplete,
                   items.empty() ? PdfBatchState::Failed : PdfBatchState::Failed,
                   detail.c_str());
        return false;
    }
    return session.run(broker, cancelled, chunk_bytes, out);
}

} // namespace nanshe::win_research
#endif
