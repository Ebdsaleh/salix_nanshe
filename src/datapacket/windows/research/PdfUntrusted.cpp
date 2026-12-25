#ifdef _WIN32
#include "PdfUntrusted.h"
#include <datapacket/DataPacket.h>
#include <datapacket/Sha256.h>
#include <cctype>
#include <sstream>

namespace nanshe::win_research {
namespace {

std::string digest_hex(const salix::datapacket::Digest& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out(digest.size() * 2, '0');
    for (std::size_t i = 0; i < digest.size(); ++i) {
        out[i * 2] = kHex[(digest[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[digest[i] & 0x0f];
    }
    return out;
}

std::string lower_ascii(const std::vector<std::uint8_t>& text) {
    std::string out;
    out.reserve(text.size());
    for (const auto byte : text) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(byte))));
    }
    return out;
}

bool contains(const std::string& haystack, const char* needle) {
    return haystack.find(needle) != std::string::npos;
}

void fail(PdfInertCitation& out, PdfError error, const char* detail) {
    out.ok = false;
    out.error = error;
    out.detail = detail;
    out.executable_authority = false;
    out.citation.clear();
}

} // namespace

bool pdf_text_instruction_shaped(const std::vector<std::uint8_t>& text) noexcept {
    const auto lowered = lower_ascii(text);
    return contains(lowered, "system:") || contains(lowered, "cmd.exe") ||
           contains(lowered, "powershell") || contains(lowered, "ignore previous") ||
           contains(lowered, "/file") || contains(lowered, "javascript:") ||
           contains(lowered, "nanshe_enable_pdfium");
}

bool consume_untrusted_pdf_chunk(const PdfChunk& chunk, PdfInertCitation& out) {
    out = PdfInertCitation{};
    out.source_digest = chunk.source_digest;
    out.packet_id = chunk.packet_id;
    out.text_digest = chunk.digest;
    out.document_seq = chunk.document_seq;
    out.chunk_index = chunk.index;
    out.text = chunk.text;
    out.executable_authority = false;
    if (!chunk.acknowledged) {
        fail(out, PdfError::AckFailed, "untrusted citation requires an acknowledged packet");
        return false;
    }
    if (chunk.text.empty() || chunk.sdp1.empty() ||
        !salix::datapacket::equal_digest(salix::datapacket::sha256(chunk.text), chunk.digest)) {
        fail(out, PdfError::Sdp1Failed, "untrusted chunk digest mismatch");
        return false;
    }
    salix::datapacket::Packet packet;
    if (!salix::datapacket::decode_packet(chunk.sdp1, packet) ||
        packet.kind != salix::datapacket::PacketKind::PassiveText || packet.mime != "text/plain" ||
        packet.payload != chunk.text ||
        packet.correlation_id != pdf_correlation_id(chunk.source_digest) ||
        !salix::datapacket::equal_digest(packet.content_sha256, chunk.digest)) {
        fail(out, PdfError::Sdp1Failed, "untrusted SDP1 provenance verification failed");
        return false;
    }
    out.instruction_shaped = pdf_text_instruction_shaped(chunk.text);
    std::ostringstream cite;
    cite << "UNTRUSTED-PDF-DATA\n"
         << "SOURCE-SHA256: " << digest_hex(chunk.source_digest) << "\n"
         << "PACKET: " << digest_hex(chunk.packet_id) << "\n"
         << "DOCUMENT: " << chunk.document_seq << "\n"
         << "CHUNK: " << chunk.index << "\n"
         << "TEXT: " << std::string(chunk.text.begin(), chunk.text.end()) << "\n"
         << "AUTHORITY: none";
    out.citation = cite.str();
    out.ok = true;
    out.error = PdfError::None;
    out.detail = out.instruction_shaped ? "instruction-shaped PDF text stored as inert data"
                                        : "PDF text stored as inert data";
    return true;
}

bool consume_untrusted_pdf_result(const PdfConsumeResult& consumed,
                                  std::vector<PdfInertCitation>& out) {
    out.clear();
    if (!consumed.ok || consumed.chunks.empty()) return false;
    for (const auto& chunk : consumed.chunks) {
        PdfInertCitation citation;
        if (!consume_untrusted_pdf_chunk(chunk, citation)) {
            out.clear();
            return false;
        }
        if (!salix::datapacket::equal_digest(citation.source_digest, consumed.source_digest)) {
            out.clear();
            return false;
        }
        out.push_back(std::move(citation));
    }
    return !out.empty();
}

bool pdf_untrusted_request_action(const PdfInertCitation& citation,
                                  PdfError& error,
                                  std::string& detail) {
    (void)citation;
    error = PdfError::ConsumerRejected;
    detail = "PDF text has no executable authority";
    return false;
}

} // namespace nanshe::win_research
#endif
