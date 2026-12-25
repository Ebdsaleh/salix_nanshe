#pragma once
#ifdef _WIN32
// Bounded downstream consumer for isolated PDF PassiveText. Incomplete,
// empty, image-only and truncated outcomes are never treated as full-document
// evidence. Production PDF intake stays HELD.
#include "PdfBroker.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfChunk {
    std::uint32_t index = 0;
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> sdp1;
    salix::datapacket::Digest digest{};
};

struct PdfConsumeResult {
    bool ok = false;
    PdfError error = PdfError::ConsumerRejected;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    std::string detail;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest derived_digest{};
    std::vector<PdfChunk> chunks;
};

bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         PdfConsumeResult& out);

} // namespace nanshe::win_research
#endif
