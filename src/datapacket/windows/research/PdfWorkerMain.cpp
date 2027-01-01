#ifdef _WIN32
// Isolated PDF helper. Default-off unless an approved PDFium build is linked
// and NANSHE_WIN_RESEARCH_PDF_EXTRACT=1. Never opens URLs or executes document
// content. Text extraction only; no renderer, JS, XFA or form fill.
#include "PdfPolicy.h"
#include "PdfiumExtract.h"
#include "PdfiumPackage.h"
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <vector>

using namespace nanshe::win_research;

int main() {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#ifdef NANSHE_PDFIUM_ENABLED
    std::string bind_detail;
    bind_pdfium_search_path(bind_detail);
#endif
    char stall[16]{};
    const DWORD stall_n = GetEnvironmentVariableA("NANSHE_WIN_RESEARCH_PDF_STALL_MS", stall, sizeof(stall));
    if (stall_n > 0 && stall_n < sizeof(stall)) {
        const DWORD ms = static_cast<DWORD>(std::strtoul(stall, nullptr, 10));
        if (ms > 0 && ms <= 30000) Sleep(ms);
    }
    char crash[8]{};
    const DWORD crash_n = GetEnvironmentVariableA("NANSHE_WIN_RESEARCH_PDF_CRASH", crash, sizeof(crash));
    if (crash_n == 1 && crash[0] == '1') {
        ExitProcess(3);
    }
    std::vector<std::uint8_t> input((std::istreambuf_iterator<char>(std::cin)),
                                    std::istreambuf_iterator<char>());
    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    std::vector<std::uint8_t> payload;
    PdfFrame frame;
    frame.status = kPdfStatusHeld;
    if (decode_pdf_request(input, challenge, payload)) {
        frame.challenge = challenge;
        if (pdfium_compiled() && pdfium_runtime_opt_in()) {
            const auto extracted = extract_pdfium_text(payload);
            frame.status = extracted.status;
            if (extracted.ok) frame.pages = extracted.pages;
        }
    }
    std::vector<std::uint8_t> out;
    if (!encode_pdf_result(frame, out)) return 2;
    std::cout.write(reinterpret_cast<const char*>(out.data()),
                    static_cast<std::streamsize>(out.size()));
    return 0;
}
#endif
