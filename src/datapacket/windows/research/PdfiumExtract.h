#pragma once
#ifdef _WIN32
// Real PDFium text extraction adapter. Compiles against an approved pinned
// PDFium only when NANSHE_PDFIUM_ENABLED is set. Default builds stay fail-closed.
#include "PdfBroker.h"
#include "PdfPolicy.h"
#include <string>
#include <vector>

namespace nanshe::win_research {

struct PdfiumExtractResult {
    bool ok = false;
    std::uint32_t status = kPdfStatusHeld;
    std::vector<PdfPage> pages;
    std::string detail;
};

bool pdfium_compiled() noexcept;
bool pdfium_runtime_opt_in() noexcept;
PdfiumExtractResult extract_pdfium_text(const std::vector<std::uint8_t>& bytes);

class InProcessPdfiumWorker final : public IPdfWorker {
public:
    bool launch(const PdfLaunchRequest& request,
                const std::atomic<bool>& cancelled,
                PdfLaunchResult& result) override;
    int launches() const noexcept override { return launches_; }

private:
    int launches_ = 0;
};

} // namespace nanshe::win_research
#endif
