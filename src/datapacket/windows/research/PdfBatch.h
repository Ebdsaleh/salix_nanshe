#pragma once
#ifdef _WIN32
// Bounded multi-document isolated PDF ingestion. Mixed success is classified
// Partial and is never presented as complete batch evidence.
#include "PdfConsumer.h"
#include <atomic>
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfBatchItem {
    std::string token;
    PdfAttestation attestation;
    salix::datapacket::Digest approval{};
};

struct PdfBatchResult {
    bool ok = false;
    PdfError error = PdfError::None;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    std::string detail;
    std::vector<PdfOutcome> documents;
    std::vector<PdfConsumeResult> consumed;
};

bool ingest_pdf_batch(PdfBroker& broker,
                      const std::vector<PdfBatchItem>& items,
                      const std::atomic<bool>& cancelled,
                      std::size_t chunk_bytes,
                      PdfBatchResult& out);

} // namespace nanshe::win_research
#endif
