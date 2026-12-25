#ifdef _WIN32
#include "PdfBatch.h"
#include <unordered_set>

namespace nanshe::win_research {
namespace {

std::string digest_key(const salix::datapacket::Digest& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(digest.size() * 2, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[digest[i] & 0x0f];
    }
    return out;
}

void fail_batch(PdfBatchResult& out, PdfError error, PdfCompleteness completeness, const char* detail) {
    out.ok = false;
    out.error = error;
    out.completeness = completeness;
    out.detail = detail;
}

} // namespace

bool ingest_pdf_batch(PdfBroker& broker,
                      const std::vector<PdfBatchItem>& items,
                      const std::atomic<bool>& cancelled,
                      std::size_t chunk_bytes,
                      PdfBatchResult& out) {
    out = PdfBatchResult{};
    if (cancelled.load()) {
        fail_batch(out, PdfError::Cancelled, PdfCompleteness::Incomplete, "cancelled before batch");
        return false;
    }
    if (items.empty()) {
        fail_batch(out, PdfError::ConsumerRejected, PdfCompleteness::Empty, "empty batch");
        return false;
    }
    if (items.size() > kPdfMaxBatchDocs) {
        fail_batch(out, PdfError::Backpressure, PdfCompleteness::Incomplete, "batch exceeded document bound");
        return false;
    }
    std::unordered_set<std::string> seen;
    std::size_t complete = 0;
    for (std::uint32_t seq = 0; seq < items.size(); ++seq) {
        if (cancelled.load()) {
            fail_batch(out, PdfError::Cancelled, complete == 0 ? PdfCompleteness::Incomplete
                                                               : PdfCompleteness::Partial,
                       "cancelled during batch");
            return false;
        }
        const auto& item = items[seq];
        const auto key = digest_key(item.attestation.digest);
        if (!seen.insert(key).second) {
            PdfOutcome dup;
            dup.error = PdfError::DuplicateDocument;
            dup.completeness = PdfCompleteness::Incomplete;
            dup.detail = "duplicate document rejected";
            dup.source_digest = item.attestation.digest;
            out.documents.push_back(dup);
            fail_batch(out, PdfError::DuplicateDocument,
                       complete == 0 ? PdfCompleteness::Incomplete : PdfCompleteness::Partial,
                       "duplicate document rejected");
            return false;
        }
        auto outcome = broker.extract(item.token, item.attestation, &item.approval, cancelled);
        out.documents.push_back(outcome);
        PdfConsumeResult consumed;
        PdfConsumerLedger ledger;
        if (outcome.disposition == PdfDisposition::Derived &&
            consume_pdf_outcome(outcome, cancelled, chunk_bytes, seq, ledger, consumed)) {
            out.consumed.push_back(std::move(consumed));
            ++complete;
            continue;
        }
        out.consumed.push_back(consumed);
        if (complete > 0) {
            fail_batch(out, outcome.error == PdfError::None ? PdfError::Incomplete : outcome.error,
                       PdfCompleteness::Partial, "mixed batch is not complete evidence");
            return false;
        }
        fail_batch(out, outcome.error == PdfError::None ? PdfError::Incomplete : outcome.error,
                   outcome.completeness == PdfCompleteness::Unknown ? PdfCompleteness::Incomplete
                                                                    : outcome.completeness,
                   "batch document failed closed");
        return false;
    }
    out.ok = complete == items.size();
    out.error = PdfError::None;
    out.completeness = PdfCompleteness::Complete;
    out.detail = "bounded multi-document batch consumed";
    return out.ok;
}

} // namespace nanshe::win_research
#endif
