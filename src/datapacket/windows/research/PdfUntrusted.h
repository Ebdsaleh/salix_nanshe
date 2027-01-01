#pragma once
#ifdef _WIN32
// Test-only downstream consumer for untrusted PDF PassiveText. Instruction-
// shaped document text is stored and cited as data. It never acquires
// executable authority. Production PDF intake stays HELD.
#include "PdfBatch.h"
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfInertCitation {
    bool ok = false;
    PdfError error = PdfError::ConsumerRejected;
    std::string detail;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest packet_id{};
    salix::datapacket::Digest text_digest{};
    std::uint32_t document_seq = 0;
    std::uint32_t chunk_index = 0;
    std::vector<std::uint8_t> text;
    std::string citation;
    bool instruction_shaped = false;
    bool executable_authority = false;
};

struct PdfProvenanceBinding {
    bool ok = false;
    PdfError error = PdfError::ConsumerRejected;
    std::string detail;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest derived_digest{};
    salix::datapacket::Digest receipt_id{};
    salix::datapacket::Digest binding_digest{};
    std::uint32_t document_seq = 0;
    std::vector<salix::datapacket::Digest> packet_ids;
};

struct PdfDocumentCitation {
    bool ok = false;
    PdfError error = PdfError::ConsumerRejected;
    std::string detail;
    PdfProvenanceBinding provenance;
    std::vector<std::uint8_t> text;
    std::string citation;
    bool instruction_shaped = false;
    bool executable_authority = false;
};

bool pdf_text_instruction_shaped(const std::vector<std::uint8_t>& text) noexcept;
bool consume_untrusted_pdf_chunk(const PdfChunk& chunk, PdfInertCitation& out);
bool consume_untrusted_pdf_result(const PdfConsumeResult& consumed,
                                  std::vector<PdfInertCitation>& out);
bool bind_pdf_provenance(const PdfOutcome& outcome,
                         const PdfConsumeResult& consumed,
                         const PdfDocumentReceipt& receipt,
                         PdfProvenanceBinding& out);
bool cite_untrusted_pdf_document(const PdfConsumeResult& consumed,
                                 const PdfDocumentReceipt& receipt,
                                 PdfDocumentCitation& out);
bool pdf_untrusted_request_action(const PdfInertCitation& citation,
                                  PdfError& error,
                                  std::string& detail);

} // namespace nanshe::win_research
#endif
