#ifdef _WIN32
#include "PdfConsumer.h"
#include <datapacket/DataPacket.h>
#include <datapacket/Sha256.h>

namespace nanshe::win_research {
namespace {

void fail(PdfConsumeResult& out, PdfError error, PdfCompleteness completeness, const char* detail) {
    out.ok = false;
    out.error = error;
    out.completeness = completeness;
    out.detail = detail;
    out.chunks.clear();
}

bool utf8_boundary(const std::vector<std::uint8_t>& text, std::size_t at) {
    if (at == 0 || at >= text.size()) return true;
    return (text[at] & 0xC0) != 0x80;
}

std::string digest_key(const salix::datapacket::Digest& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(digest.size() * 2, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[digest[i] & 0x0f];
    }
    return out;
}

salix::datapacket::Digest packet_identity(const salix::datapacket::Digest& source,
                                          std::uint32_t document_seq,
                                          std::uint32_t index,
                                          const salix::datapacket::Digest& chunk_digest) {
    std::vector<std::uint8_t> material;
    material.insert(material.end(), source.begin(), source.end());
    material.push_back(static_cast<std::uint8_t>(document_seq));
    material.push_back(static_cast<std::uint8_t>(document_seq >> 8));
    material.push_back(static_cast<std::uint8_t>(document_seq >> 16));
    material.push_back(static_cast<std::uint8_t>(document_seq >> 24));
    material.push_back(static_cast<std::uint8_t>(index));
    material.push_back(static_cast<std::uint8_t>(index >> 8));
    material.push_back(static_cast<std::uint8_t>(index >> 16));
    material.push_back(static_cast<std::uint8_t>(index >> 24));
    material.insert(material.end(), chunk_digest.begin(), chunk_digest.end());
    return salix::datapacket::sha256(material);
}

} // namespace

bool PdfConsumerLedger::accept(const PdfChunk& chunk, PdfError& error, std::string& detail) {
    const auto id = digest_key(chunk.packet_id);
    if (seen_.count(id) != 0) {
        error = PdfError::DuplicatePacket;
        detail = "duplicate packet rejected";
        return false;
    }
    const auto source = digest_key(chunk.source_digest);
    const auto accepted = accepted_next_.find(source);
    const auto expected = accepted == accepted_next_.end() ? 0u : accepted->second;
    if (chunk.index != expected) {
        error = PdfError::StalePacket;
        detail = "out-of-order or stale packet rejected";
        return false;
    }
    seen_.insert(id);
    accepted_next_[source] = chunk.index + 1;
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfConsumerLedger::acknowledge(const PdfChunk& chunk,
                                    const std::atomic<bool>& cancelled,
                                    PdfError& error,
                                    std::string& detail) {
    if (cancelled.load()) {
        error = PdfError::Cancelled;
        detail = "cancelled during acknowledgement";
        return false;
    }
    const auto id = digest_key(chunk.packet_id);
    if (seen_.count(id) == 0) {
        error = PdfError::AckFailed;
        detail = "acknowledgement without accepted packet";
        return false;
    }
    if (acked_.count(id) != 0) {
        error = PdfError::None;
        detail = "acknowledgement replay accepted";
        return true;
    }
    if (chunk.index != next_index(chunk.source_digest)) {
        error = PdfError::StalePacket;
        detail = "out-of-order acknowledgement rejected";
        return false;
    }
    acked_.insert(id);
    next_[digest_key(chunk.source_digest)] = chunk.index + 1;
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfConsumerLedger::restore_ack(const PdfChunk& chunk, PdfError& error, std::string& detail) {
    const auto id = digest_key(chunk.packet_id);
    if (acked_.count(id) != 0) {
        error = PdfError::DuplicatePacket;
        detail = "duplicate restored acknowledgement rejected";
        return false;
    }
    if (chunk.index != next_index(chunk.source_digest)) {
        error = PdfError::StalePacket;
        detail = "out-of-order restored acknowledgement rejected";
        return false;
    }
    seen_.insert(id);
    acked_.insert(id);
    next_[digest_key(chunk.source_digest)] = chunk.index + 1;
    accepted_next_[digest_key(chunk.source_digest)] = chunk.index + 1;
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfConsumerLedger::seen(const salix::datapacket::Digest& packet_id) const {
    return seen_.count(digest_key(packet_id)) != 0;
}

bool PdfConsumerLedger::acknowledged(const salix::datapacket::Digest& packet_id) const {
    return acked_.count(digest_key(packet_id)) != 0;
}

std::uint32_t PdfConsumerLedger::next_index(const salix::datapacket::Digest& source) const {
    const auto it = next_.find(digest_key(source));
    return it == next_.end() ? 0u : it->second;
}

bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         PdfConsumeResult& out) {
    PdfConsumerLedger ledger;
    return consume_pdf_outcome(outcome, cancelled, chunk_bytes, 0, ledger, out);
}

bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         std::uint32_t document_seq,
                         PdfConsumerLedger& ledger,
                         PdfConsumeResult& out) {
    return consume_pdf_outcome(outcome, cancelled, chunk_bytes, document_seq, ledger, false, out);
}

bool consume_pdf_outcome(const PdfOutcome& outcome,
                         const std::atomic<bool>& cancelled,
                         std::size_t chunk_bytes,
                         std::uint32_t document_seq,
                         PdfConsumerLedger& ledger,
                         bool defer_ack,
                         PdfConsumeResult& out) {
    out = PdfConsumeResult{};
    out.source_digest = outcome.source_digest;
    out.derived_digest = outcome.derived_digest;
    out.completeness = outcome.completeness;
    out.document_seq = document_seq;
    if (cancelled.load()) {
        fail(out, PdfError::Cancelled, outcome.completeness, "cancelled before consume");
        return false;
    }
    if (outcome.disposition != PdfDisposition::Derived ||
        outcome.completeness != PdfCompleteness::Complete || outcome.error != PdfError::None) {
        fail(out, outcome.error == PdfError::None ? PdfError::ConsumerRejected : outcome.error,
             outcome.completeness == PdfCompleteness::Unknown ? PdfCompleteness::Incomplete
                                                              : outcome.completeness,
             "incomplete extraction is not full-document evidence");
        return false;
    }
    if (outcome.text.empty() || outcome.sdp1.empty() ||
        !salix::datapacket::equal_digest(salix::datapacket::sha256(outcome.text), outcome.derived_digest)) {
        fail(out, PdfError::Sdp1Failed, PdfCompleteness::Incomplete, "derived text digest mismatch");
        return false;
    }
    salix::datapacket::Packet packet;
    if (!salix::datapacket::decode_packet(outcome.sdp1, packet) ||
        packet.kind != salix::datapacket::PacketKind::PassiveText || packet.mime != "text/plain" ||
        packet.payload != outcome.text ||
        packet.correlation_id != pdf_correlation_id(outcome.source_digest) ||
        !salix::datapacket::equal_digest(packet.content_sha256, outcome.derived_digest)) {
        fail(out, PdfError::Sdp1Failed, PdfCompleteness::Incomplete, "SDP1 provenance verification failed");
        return false;
    }
    const std::size_t width = chunk_bytes == 0 ? kPdfChunkBytes : chunk_bytes;
    if (width == 0 || width > kPdfMaxTextBytes) {
        fail(out, PdfError::ConsumerRejected, PdfCompleteness::Complete, "chunk bound rejected");
        return false;
    }
    std::size_t at = 0;
    std::uint32_t index = 0;
    while (at < outcome.text.size()) {
        if (cancelled.load()) {
            fail(out, PdfError::Cancelled, PdfCompleteness::Incomplete, "cancelled during consume");
            return false;
        }
        std::size_t end = at + width;
        if (end > outcome.text.size()) end = outcome.text.size();
        while (end > at && !utf8_boundary(outcome.text, end)) --end;
        if (end == at) {
            fail(out, PdfError::ConsumerRejected, PdfCompleteness::Incomplete, "UTF-8 chunk boundary failed");
            return false;
        }
        PdfChunk chunk;
        chunk.index = index++;
        chunk.document_seq = document_seq;
        chunk.source_digest = outcome.source_digest;
        chunk.text.assign(outcome.text.begin() + static_cast<std::ptrdiff_t>(at),
                          outcome.text.begin() + static_cast<std::ptrdiff_t>(end));
        if (!pdf_text_ok(chunk.text)) {
            fail(out, PdfError::TextRejected, PdfCompleteness::Incomplete, "chunk text rejected");
            return false;
        }
        chunk.digest = salix::datapacket::sha256(chunk.text);
        chunk.packet_id = packet_identity(outcome.source_digest, document_seq, chunk.index, chunk.digest);
        PdfError error = PdfError::None;
        std::string detail;
        const bool already_acked = ledger.acknowledged(chunk.packet_id) ||
                                   chunk.index < ledger.next_index(outcome.source_digest);
        if (!already_acked && !ledger.accept(chunk, error, detail)) {
            fail(out, error, PdfCompleteness::Incomplete, detail.c_str());
            return false;
        }
        salix::datapacket::Packet part;
        part.kind = salix::datapacket::PacketKind::PassiveText;
        part.correlation_id = pdf_correlation_id(outcome.source_digest);
        part.mime = "text/plain";
        part.payload = chunk.text;
        part.content_sha256 = chunk.digest;
        if (!salix::datapacket::encode_packet(part, chunk.sdp1)) {
            fail(out, PdfError::Sdp1Failed, PdfCompleteness::Incomplete, "chunk SDP1 encode failed");
            return false;
        }
        salix::datapacket::Packet decoded;
        if (!salix::datapacket::decode_packet(chunk.sdp1, decoded) || decoded.payload != chunk.text ||
            decoded.correlation_id != part.correlation_id ||
            !salix::datapacket::equal_digest(decoded.content_sha256, chunk.digest)) {
            fail(out, PdfError::Sdp1Failed, PdfCompleteness::Incomplete, "chunk SDP1 verification failed");
            return false;
        }
        if (already_acked) {
            chunk.acknowledged = true;
        } else if (!defer_ack) {
            if (!ledger.acknowledge(chunk, cancelled, error, detail)) {
                fail(out, error, PdfCompleteness::Incomplete,
                     detail.empty() ? "acknowledgement failed" : detail.c_str());
                return false;
            }
            chunk.acknowledged = true;
        }
        out.chunks.push_back(std::move(chunk));
        at = end;
    }
    if (out.chunks.empty()) {
        fail(out, PdfError::EmptyText, PdfCompleteness::Empty, "no chunks produced");
        return false;
    }
    out.ok = true;
    out.error = PdfError::None;
    out.completeness = PdfCompleteness::Complete;
    out.detail = defer_ack ? "bounded PassiveText chunks consumed pending acknowledgement"
                           : "bounded PassiveText chunks consumed and acknowledged";
    return true;
}

bool acknowledge_pdf_chunks(PdfConsumeResult& consumed,
                            PdfConsumerLedger& ledger,
                            const std::atomic<bool>& cancelled,
                            PdfError& error,
                            std::string& detail) {
    for (auto& chunk : consumed.chunks) {
        if (chunk.acknowledged) continue;
        if (!ledger.acknowledge(chunk, cancelled, error, detail)) return false;
        chunk.acknowledged = true;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

} // namespace nanshe::win_research
#endif
