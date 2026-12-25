#ifdef _WIN32
#include "PdfJournal.h"
#include <datapacket/Sha256.h>
#include <windows.h>
#include <fstream>
#include <iterator>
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

bool parse_digest(const std::string& hex, salix::datapacket::Digest& digest) {
    if (hex.size() != digest.size() * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < digest.size(); ++i) {
        const int hi = nibble(hex[i * 2]);
        const int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        digest[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string receipt_line(const PdfDocumentReceipt& receipt) {
    std::ostringstream out;
    out << "R " << receipt.document_seq << ' ' << digest_hex(receipt.source_digest) << ' '
        << digest_hex(receipt.receipt_id) << ' ' << static_cast<unsigned>(receipt.state) << ' '
        << static_cast<unsigned>(receipt.error) << ' ' << static_cast<unsigned>(receipt.origin) << ' '
        << static_cast<unsigned>(receipt.completeness) << ' ' << receipt.chunks << ' ' << receipt.acked;
    return out.str();
}

bool parse_receipt(const std::string& line, PdfDocumentReceipt& receipt) {
    std::istringstream in(line);
    std::string tag, source, id;
    unsigned state = 0, error = 0, origin = 0, completeness = 0;
    if (!(in >> tag >> receipt.document_seq >> source >> id >> state >> error >> origin >>
          completeness >> receipt.chunks >> receipt.acked) ||
        tag != "R") {
        return false;
    }
    if (!parse_digest(source, receipt.source_digest) || !parse_digest(id, receipt.receipt_id)) {
        return false;
    }
    receipt.state = static_cast<PdfBatchState>(state);
    receipt.error = static_cast<PdfError>(error);
    receipt.origin = static_cast<PdfFailureOrigin>(origin);
    receipt.completeness = static_cast<PdfCompleteness>(completeness);
    receipt.detail = "journal receipt";
    return true;
}

bool read_file(const std::wstring& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool write_file(const std::wstring& path, const std::string& body) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(body.data(), static_cast<std::streamsize>(body.size()));
    return static_cast<bool>(out);
}

} // namespace

PdfBatchJournal::PdfBatchJournal(std::wstring directory) : directory_(std::move(directory)) {}

std::wstring PdfBatchJournal::journal_path() const { return directory_ + L"\\batch.npbj"; }
std::wstring PdfBatchJournal::checkpoint_path() const { return directory_ + L"\\batch.ckpt"; }

bool PdfBatchJournal::append_receipt(const PdfDocumentReceipt& receipt, PdfError& error, std::string& detail) {
    if (directory_.empty() || GetFileAttributesW(directory_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::ResourceExhausted;
        detail = "journal directory unavailable";
        return false;
    }
    std::string body;
    if (GetFileAttributesW(journal_path().c_str()) != INVALID_FILE_ATTRIBUTES &&
        !read_file(journal_path(), body)) {
        error = PdfError::ResourceExhausted;
        detail = "journal read failed";
        return false;
    }
    if (body.empty()) body = "NPBJ1\n";
    body += receipt_line(receipt);
    body += '\n';
    if (body.size() > kPdfMaxJournalBytes) {
        error = PdfError::ResourceExhausted;
        detail = "journal exceeded bound";
        return false;
    }
    if (!write_file(journal_path(), body)) {
        error = PdfError::ResourceExhausted;
        detail = "journal write failed";
        return false;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchJournal::checkpoint(PdfError& error, std::string& detail) {
    std::string body;
    if (!read_file(journal_path(), body) || body.size() > kPdfMaxJournalBytes) {
        error = PdfError::JournalCorrupt;
        detail = "journal missing before checkpoint";
        return false;
    }
    const auto digest = salix::datapacket::sha256(std::vector<std::uint8_t>(body.begin(), body.end()));
    if (!write_file(checkpoint_path(), digest_hex(digest) + "\n")) {
        error = PdfError::ResourceExhausted;
        detail = "checkpoint write failed";
        return false;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchJournal::load(std::vector<PdfDocumentReceipt>& receipts, bool& recovered_uncheckpointed,
                           PdfError& error, std::string& detail) {
    receipts.clear();
    recovered_uncheckpointed = false;
    if (GetFileAttributesW(journal_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::None;
        detail.clear();
        return true;
    }
    std::string body;
    if (!read_file(journal_path(), body) || body.size() > kPdfMaxJournalBytes) {
        error = PdfError::JournalCorrupt;
        detail = "journal unreadable";
        return false;
    }
    std::istringstream in(body);
    std::string line;
    if (!std::getline(in, line) || line != "NPBJ1") {
        error = PdfError::JournalCorrupt;
        detail = "journal header rejected";
        return false;
    }
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        PdfDocumentReceipt receipt;
        if (!parse_receipt(line, receipt)) {
            error = PdfError::JournalCorrupt;
            detail = "journal receipt rejected";
            return false;
        }
        receipts.push_back(receipt);
    }
    if (GetFileAttributesW(checkpoint_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        recovered_uncheckpointed = !receipts.empty();
        error = PdfError::None;
        detail = recovered_uncheckpointed ? "recovered uncheckpointed receipts" : "";
        return true;
    }
    std::string checkpoint;
    if (!read_file(checkpoint_path(), checkpoint)) {
        error = PdfError::JournalCorrupt;
        detail = "checkpoint unreadable";
        return false;
    }
    while (!checkpoint.empty() && (checkpoint.back() == '\n' || checkpoint.back() == '\r')) {
        checkpoint.pop_back();
    }
    const auto digest = salix::datapacket::sha256(std::vector<std::uint8_t>(body.begin(), body.end()));
    if (checkpoint != digest_hex(digest)) {
        error = PdfError::JournalCorrupt;
        detail = "checkpoint hash mismatch";
        return false;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchJournal::completed_match(const std::vector<PdfBatchItem>& items,
                                      std::vector<PdfDocumentReceipt>& receipts,
                                      PdfError& error, std::string& detail) {
    bool recovered = false;
    if (!load(receipts, recovered, error, detail)) return false;
    if (receipts.size() != items.size()) return false;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (receipts[i].state != PdfBatchState::Complete ||
            !salix::datapacket::equal_digest(receipts[i].source_digest, items[i].attestation.digest)) {
            return false;
        }
    }
    error = PdfError::ReplayRefused;
    detail = "completed journal replay refused";
    return true;
}

bool PdfBatchQueue::offer(PdfBatchSession* session, PdfError& error, std::string& detail) {
    if (session == nullptr) {
        error = PdfError::ConsumerRejected;
        detail = "queue session missing";
        return false;
    }
    if (waiting_.size() >= kPdfMaxQueuedBatches) {
        error = PdfError::Backpressure;
        detail = "batch queue saturated";
        return false;
    }
    waiting_.push_back(session);
    error = PdfError::None;
    detail.clear();
    return true;
}

PdfBatchSession* PdfBatchQueue::next() {
    if (waiting_.empty()) return nullptr;
    auto* session = waiting_.front();
    waiting_.erase(waiting_.begin());
    return session;
}

} // namespace nanshe::win_research
#endif
