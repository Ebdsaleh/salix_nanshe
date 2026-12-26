#pragma once
#ifdef _WIN32
// Operator-facing development workflow over the isolated PDFium research
// path. Production PDF intake stays HELD. Extracted text is untrusted data.
#include "PdfBroker.h"
#include "PdfConsumer.h"
#include "PdfUntrusted.h"
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfOperatorPaths {
    std::wstring workspace;
    std::wstring quarantine;
    std::wstring journal;
};

struct PdfOperatorState {
    bool loaded = false;
    std::string status;
    std::string error;
    std::string completeness;
    std::string detail;
    std::string source_path;
    std::string token;
    salix::datapacket::Digest source_digest{};
    salix::datapacket::Digest derived_digest{};
    salix::datapacket::Digest receipt_id{};
    std::vector<PdfPage> pages;
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> sdp1;
    PdfConsumeResult consumed;
    PdfDocumentCitation citation;
    bool consumed_ok = false;
};

int run_pdf_operator(int argc, wchar_t** argv);

} // namespace nanshe::win_research
#endif
