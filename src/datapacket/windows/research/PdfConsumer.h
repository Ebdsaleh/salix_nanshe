#pragma once
#ifdef _WIN32
// Bounded downstream consumer for isolated PDF PassiveText. Incomplete,
// empty, image-only, truncated and partial outcomes are never treated as
// full-document evidence. Production PDF intake stays HELD.
#include "PdfBroker.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nanshe::win_research {

struct PdfChunk {
    std::uint32_t index = 0;
    std::uint32_t document_seq = 0;
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> sdp1;
    salix::datapacket::Digest digest{};
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest packet_id{};
    bool acknowledged = false;
};

struct PdfConsumeResult {
    bool ok = false;
    PdfError error = PdfError::ConsumerRejected;
    PdfCompleteness completeness = PdfCompleteness::Unknown;
    std::string detail;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest derived_digest{};
    std::uint32_t document_seq = 0;
    std::vector<PdfChunk> chunks;
};

class PdfConsumerLedger {
public:
    bool accept(const PdfChunk& chunk, PdfError& error, std::string& detail);
    bool acknowledge(const PdfChunk& chunk, const std::atomic<bool>& cancelled,
                     PdfError& error, std::string& detail);
    bool restore_ack(const PdfChunk& chunk, PdfError& error, std::string& detail);
    bool seen(const salix::datapacket::Digest& packet_id) const;
    bool acknowledged(const salix::datapacket::Digest& packet_id) const;
    std::uint32_t next_index(const salix::datapacket::Digest& source) const;

private:
    std::unordered_set<std::string> seen_;
    std::unordered_set<std::string> acked_;
    std::unordered_map<std::string, std::uint32_t> next_;
    std::unordered_map<std::string, std::uint32_t> accepted_next_;
};

bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         PdfConsumeResult& out);
bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         std::uint32_t document_seq,
                         PdfConsumerLedger& ledger,
                         PdfConsumeResult& out);
bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         std::uint32_t document_seq,
                         PdfConsumerLedger& ledger,
                         bool defer_ack,
                         PdfConsumeResult& out);
bool acknowledge_pdf_chunks(PdfConsumeResult& consumed,
                            PdfConsumerLedger& ledger,
                            const std::atomic<bool>& cancelled,
                            PdfError& error,
                            std::string& detail);

} // namespace nanshe::win_research
#endif
