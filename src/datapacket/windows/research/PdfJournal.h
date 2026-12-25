#pragma once
#ifdef _WIN32
// Test-only durable batch journal. Production PDF intake stays HELD.
#include "PdfBatch.h"
#include <string>
#include <vector>

namespace nanshe::win_research {

class PdfBatchJournal {
public:
    explicit PdfBatchJournal(std::wstring directory);

    bool append_receipt(const PdfDocumentReceipt& receipt, PdfError& error, std::string& detail);
    bool checkpoint(PdfError& error, std::string& detail);
    bool load(std::vector<PdfDocumentReceipt>& receipts, bool& recovered_uncheckpointed,
              PdfError& error, std::string& detail);
    bool completed_match(const std::vector<PdfBatchItem>& items,
                         std::vector<PdfDocumentReceipt>& receipts,
                         PdfError& error, std::string& detail);

private:
    std::wstring journal_path() const;
    std::wstring checkpoint_path() const;

    std::wstring directory_;
};

class PdfBatchQueue {
public:
    bool offer(PdfBatchSession* session, PdfError& error, std::string& detail);
    PdfBatchSession* next();
    std::size_t waiting() const noexcept { return waiting_.size(); }

private:
    std::vector<PdfBatchSession*> waiting_;
};

} // namespace nanshe::win_research
#endif
