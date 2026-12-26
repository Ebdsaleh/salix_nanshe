#ifdef _WIN32
#include "PdfiumExtract.h"
#include "PdfiumPackage.h"
#include <windows.h>
#include <cstring>

#ifdef NANSHE_PDFIUM_ENABLED
#include <fpdf_text.h>
#include <fpdfview.h>
#endif

namespace nanshe::win_research {
namespace {

#ifdef NANSHE_PDFIUM_ENABLED
bool utf16le_to_utf8(const unsigned short* units, int count, std::vector<std::uint8_t>& out) {
    out.clear();
    if (!units || count < 0) return false;
    for (int i = 0; i < count; ++i) {
        std::uint32_t cp = units[i];
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (i + 1 >= count) return false;
            const std::uint32_t low = units[++i];
            if (low < 0xDC00 || low > 0xDFFF) return false;
            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            return false;
        }
        if (cp == 0) return false;
        if (cp < 0x20 && cp != '\n' && cp != '\r' && cp != '\t') return false;
        if (cp < 0x80) {
            out.push_back(static_cast<std::uint8_t>(cp));
        } else if (cp < 0x800) {
            out.push_back(static_cast<std::uint8_t>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<std::uint8_t>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<std::uint8_t>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<std::uint8_t>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<std::uint8_t>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<std::uint8_t>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<std::uint8_t>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<std::uint8_t>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<std::uint8_t>(0x80 | (cp & 0x3F)));
        } else {
            return false;
        }
        if (out.size() > kPdfMaxTextBytes) return false;
    }
    return !out.empty() && pdf_text_ok(out);
}
#endif

} // namespace

bool pdfium_compiled() noexcept {
#ifdef NANSHE_PDFIUM_ENABLED
    return true;
#else
    return false;
#endif
}

bool pdfium_runtime_opt_in() noexcept {
    char value[8]{};
    const DWORD n = GetEnvironmentVariableA("NANSHE_WIN_RESEARCH_PDF_EXTRACT", value, sizeof(value));
    return n == 1 && value[0] == '1';
}

PdfiumExtractResult extract_pdfium_text(const std::vector<std::uint8_t>& bytes) {
    PdfiumExtractResult out;
    if (!pdfium_compiled()) {
        out.detail = "approved PDFium toolchain is not linked";
        return out;
    }
    if (!pdfium_runtime_opt_in()) {
        out.detail = "PDFium extraction is default-off";
        return out;
    }
    if (bytes.empty() || bytes.size() > kPdfMaxInputBytes || !pdf_header_ok(bytes)) {
        out.status = kPdfStatusMalformed;
        out.detail = "PDF input rejected before parser";
        return out;
    }
#ifndef NANSHE_PDFIUM_ENABLED
    out.detail = "approved PDFium toolchain is not linked";
    return out;
#else
    std::string bind_detail;
    if (!bind_pdfium_search_path(bind_detail)) {
        out.detail = bind_detail;
        return out;
    }
    const auto staged = verify_staged_pdfium_beside_module();
    if (!staged.ok) {
        out.detail = staged.detail;
        return out;
    }
    const auto loaded = verify_loaded_pdfium();
    if (!loaded.ok) {
        out.detail = loaded.detail;
        return out;
    }
    FPDF_LIBRARY_CONFIG config{};
    config.version = 2;
    config.m_pUserFontPaths = nullptr;
    config.m_pIsolate = nullptr;
    config.m_v8EmbedderSlot = 0;
    FPDF_InitLibraryWithConfig(&config);
    FPDF_DOCUMENT doc = FPDF_LoadMemDocument(bytes.data(), static_cast<int>(bytes.size()), nullptr);
    if (!doc) {
        const unsigned long err = FPDF_GetLastError();
        FPDF_DestroyLibrary();
        out.status = (err == FPDF_ERR_PASSWORD) ? kPdfStatusHeld : kPdfStatusTruncated;
        out.detail = (err == FPDF_ERR_PASSWORD) ? "encrypted PDF held" : "PDFium could not load document";
        return out;
    }
    const int pages = FPDF_GetPageCount(doc);
    if (pages <= 0) {
        FPDF_CloseDocument(doc);
        FPDF_DestroyLibrary();
        out.status = kPdfStatusEmpty;
        out.detail = "empty document";
        return out;
    }
    if (pages > static_cast<int>(kPdfMaxPages)) {
        FPDF_CloseDocument(doc);
        FPDF_DestroyLibrary();
        out.status = kPdfStatusIncomplete;
        out.detail = "page budget exceeded";
        return out;
    }
    std::size_t total = 0;
    for (int i = 0; i < pages; ++i) {
        FPDF_PAGE page = FPDF_LoadPage(doc, i);
        if (!page) {
            FPDF_CloseDocument(doc);
            FPDF_DestroyLibrary();
            out.status = kPdfStatusIncomplete;
            out.detail = "page load failed";
            out.pages.clear();
            return out;
        }
        FPDF_TEXTPAGE text = FPDFText_LoadPage(page);
        if (!text) {
            FPDF_ClosePage(page);
            FPDF_CloseDocument(doc);
            FPDF_DestroyLibrary();
            out.status = kPdfStatusIncomplete;
            out.detail = "text page unavailable";
            out.pages.clear();
            return out;
        }
        const int chars = FPDFText_CountChars(text);
        if (chars <= 0) {
            FPDFText_ClosePage(text);
            FPDF_ClosePage(page);
            continue;
        }
        std::vector<unsigned short> utf16(static_cast<std::size_t>(chars) + 1, 0);
        const int written = FPDFText_GetText(text, 0, chars, utf16.data());
        FPDFText_ClosePage(text);
        FPDF_ClosePage(page);
        if (written <= 1) continue;
        PdfPage rec;
        rec.page = static_cast<std::uint16_t>(i + 1);
        if (!utf16le_to_utf8(utf16.data(), written - 1, rec.utf8)) {
            FPDF_CloseDocument(doc);
            FPDF_DestroyLibrary();
            out.status = kPdfStatusIncomplete;
            out.detail = "extracted text failed passive UTF-8 checks";
            out.pages.clear();
            return out;
        }
        total += rec.utf8.size();
        if (total > kPdfMaxTextBytes) {
            FPDF_CloseDocument(doc);
            FPDF_DestroyLibrary();
            out.status = kPdfStatusIncomplete;
            out.detail = "text budget exceeded";
            out.pages.clear();
            return out;
        }
        out.pages.push_back(std::move(rec));
    }
    FPDF_CloseDocument(doc);
    FPDF_DestroyLibrary();
    if (out.pages.empty()) {
        out.status = kPdfStatusImageOnly;
        out.detail = "no usable text";
        return out;
    }
    out.ok = true;
    out.status = kPdfStatusOk;
    out.detail = "PDFium text extracted";
    return out;
#endif
}

bool InProcessPdfiumWorker::launch(const PdfLaunchRequest& request,
                                   const std::atomic<bool>& cancelled,
                                   PdfLaunchResult& result) {
    ++launches_;
    result = PdfLaunchResult{};
    if (cancelled.load()) {
        result.cancelled = true;
        result.retired = true;
        result.detail = "cancelled before PDFium extract";
        return false;
    }
    const auto extracted = extract_pdfium_text(request.bytes);
    PdfFrame frame;
    frame.challenge = request.challenge;
    frame.status = extracted.status;
    if (extracted.ok) frame.pages = extracted.pages;
    if (!encode_pdf_result(frame, result.frame)) {
        result.retired = true;
        result.detail = "PDFium result encode failed";
        return false;
    }
    result.retired = true;
    result.detail = extracted.detail;
    return extracted.ok;
}

} // namespace nanshe::win_research
#endif
