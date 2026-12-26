#ifdef _WIN32
#include "PdfJournal.h"
#include <datapacket/Sha256.h>
#include <windows.h>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unordered_set>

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

bool receipts_ordered(const std::vector<PdfDocumentReceipt>& receipts, std::string& detail) {
    std::unordered_set<std::string> ids;
    std::unordered_set<std::string> sources;
    for (std::size_t i = 0; i < receipts.size(); ++i) {
        if (receipts[i].document_seq != static_cast<std::uint32_t>(i)) {
            detail = "reordered journal receipt rejected";
            return false;
        }
        const auto id = digest_hex(receipts[i].receipt_id);
        const auto source = digest_hex(receipts[i].source_digest);
        if (!ids.insert(id).second) {
            detail = "duplicate journal receipt rejected";
            return false;
        }
        if (!sources.insert(source).second) {
            detail = "duplicate journal source rejected";
            return false;
        }
    }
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

std::string body_digest_hex(const std::string& body) {
    const auto digest = salix::datapacket::sha256(std::vector<std::uint8_t>(body.begin(), body.end()));
    return digest_hex(digest);
}

bool parse_journal_body(const std::string& body, std::vector<PdfDocumentReceipt>& receipts,
                        std::string& detail) {
    receipts.clear();
    std::istringstream in(body);
    std::string line;
    if (!std::getline(in, line) || line != "NPBJ1") {
        detail = "journal header rejected";
        return false;
    }
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        PdfDocumentReceipt receipt;
        if (!parse_receipt(line, receipt)) {
            detail = "journal receipt rejected";
            return false;
        }
        receipts.push_back(receipt);
    }
    return true;
}

bool parse_receipt_lines(const std::string& body, std::vector<PdfDocumentReceipt>& receipts,
                         std::string& detail) {
    receipts.clear();
    std::istringstream in(body);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        PdfDocumentReceipt receipt;
        if (!parse_receipt(line, receipt)) {
            detail = "journal receipt rejected";
            return false;
        }
        receipts.push_back(receipt);
    }
    return true;
}

bool prefix_matches_checkpoint(const std::string& body, const std::string& checkpoint,
                               std::string& prefix) {
    if (body_digest_hex(body) == checkpoint) {
        prefix = body;
        return true;
    }
    for (std::size_t i = 0; i < body.size(); ++i) {
        if (body[i] != '\n') continue;
        const auto candidate = body.substr(0, i + 1);
        if (body_digest_hex(candidate) == checkpoint) {
            prefix = candidate;
            return true;
        }
    }
    return false;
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
    if (!write_file(checkpoint_path(), body_digest_hex(body) + "\n")) {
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
    if (GetFileAttributesW(checkpoint_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        bool torn = false;
        if (!body.empty() && body.back() != '\n') {
            const auto cut = body.find_last_of('\n');
            if (cut == std::string::npos) {
                error = PdfError::JournalCorrupt;
                detail = "torn journal header rejected";
                return false;
            }
            body.resize(cut + 1);
            torn = true;
        }
        if (!parse_journal_body(body, receipts, detail) || !receipts_ordered(receipts, detail)) {
            error = PdfError::JournalCorrupt;
            return false;
        }
        recovered_uncheckpointed = !receipts.empty() || torn;
        error = PdfError::None;
        detail = torn ? "repaired torn journal tail"
                      : (recovered_uncheckpointed ? "recovered uncheckpointed receipts" : "");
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
    std::string prefix;
    if (!prefix_matches_checkpoint(body, checkpoint, prefix)) {
        error = PdfError::JournalCorrupt;
        detail = "checkpoint hash mismatch";
        return false;
    }
    if (!parse_journal_body(prefix, receipts, detail) || !receipts_ordered(receipts, detail)) {
        error = PdfError::JournalCorrupt;
        return false;
    }
    if (prefix.size() < body.size()) {
        const auto suffix = body.substr(prefix.size());
        if (!suffix.empty() && suffix.back() != '\n') {
            recovered_uncheckpointed = true;
            error = PdfError::None;
            detail = "repaired truncated journal tail";
            return true;
        }
        std::vector<PdfDocumentReceipt> extra;
        std::string extra_detail;
        if (!parse_receipt_lines(suffix, extra, extra_detail) || extra.empty()) {
            error = PdfError::JournalCorrupt;
            detail = extra_detail.empty() ? "uncheckpointed journal suffix rejected" : extra_detail;
            return false;
        }
        auto combined = receipts;
        combined.insert(combined.end(), extra.begin(), extra.end());
        if (!receipts_ordered(combined, detail)) {
            error = PdfError::JournalCorrupt;
            return false;
        }
        receipts = std::move(combined);
        recovered_uncheckpointed = true;
        error = PdfError::None;
        detail = "recovered uncheckpointed receipts";
        return true;
    }
    if (!receipts_ordered(receipts, detail)) {
        error = PdfError::JournalCorrupt;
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

PdfBatchCatalog::PdfBatchCatalog(std::wstring directory) : directory_(std::move(directory)) {}

std::wstring PdfBatchCatalog::catalog_path() const { return directory_ + L"\\batches.npcat"; }

bool PdfBatchCatalog::load(std::vector<std::vector<PdfDocumentReceipt>>& batches, PdfError& error,
                           std::string& detail) {
    batches.clear();
    if (GetFileAttributesW(catalog_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::None;
        detail.clear();
        return true;
    }
    std::string body;
    if (!read_file(catalog_path(), body) || body.size() > kPdfMaxJournalBytes) {
        error = PdfError::JournalCorrupt;
        detail = "catalog unreadable";
        return false;
    }
    std::istringstream in(body);
    std::string line;
    if (!std::getline(in, line) || line != "NPCAT1") {
        error = PdfError::JournalCorrupt;
        detail = "catalog header rejected";
        return false;
    }
    std::uint32_t expected = 0;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream header(line);
        std::string tag;
        std::uint32_t seq = 0;
        std::uint32_t count = 0;
        if (!(header >> tag >> seq >> count) || tag != "B" || seq != expected) {
            error = PdfError::JournalCorrupt;
            detail = "reordered or duplicate catalog batch rejected";
            return false;
        }
        std::vector<PdfDocumentReceipt> receipts;
        for (std::uint32_t i = 0; i < count; ++i) {
            if (!std::getline(in, line)) {
                error = PdfError::JournalCorrupt;
                detail = "catalog receipt missing";
                return false;
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            PdfDocumentReceipt receipt;
            if (!parse_receipt(line, receipt)) {
                error = PdfError::JournalCorrupt;
                detail = "catalog receipt rejected";
                return false;
            }
            receipts.push_back(receipt);
        }
        if (!receipts_ordered(receipts, detail)) {
            error = PdfError::JournalCorrupt;
            return false;
        }
        batches.push_back(std::move(receipts));
        ++expected;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchCatalog::record_batch(std::uint32_t batch_seq,
                                   const std::vector<PdfDocumentReceipt>& receipts,
                                   PdfError& error, std::string& detail) {
    if (directory_.empty() || GetFileAttributesW(directory_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::ResourceExhausted;
        detail = "catalog directory unavailable";
        return false;
    }
    if (receipts.empty() || !receipts_ordered(receipts, detail)) {
        error = PdfError::JournalCorrupt;
        if (detail.empty()) detail = "catalog receipts rejected";
        return false;
    }
    std::vector<std::vector<PdfDocumentReceipt>> batches;
    if (!load(batches, error, detail)) return false;
    if (batch_seq != batches.size()) {
        error = batch_seq < batches.size() ? PdfError::ReplayRefused : PdfError::StalePacket;
        detail = batch_seq < batches.size() ? "duplicate catalog batch rejected"
                                            : "stale catalog batch rejected";
        return false;
    }
    std::string body = "NPCAT1\n";
    if (GetFileAttributesW(catalog_path().c_str()) != INVALID_FILE_ATTRIBUTES &&
        !read_file(catalog_path(), body)) {
        error = PdfError::ResourceExhausted;
        detail = "catalog read failed";
        return false;
    }
    if (body.empty()) body = "NPCAT1\n";
    std::ostringstream out;
    out << body;
    if (body.back() != '\n') out << '\n';
    out << "B " << batch_seq << ' ' << receipts.size() << '\n';
    for (const auto& receipt : receipts) out << receipt_line(receipt) << '\n';
    const auto next = out.str();
    if (next.size() > kPdfMaxJournalBytes) {
        error = PdfError::ResourceExhausted;
        detail = "catalog exceeded bound";
        return false;
    }
    if (!write_file(catalog_path(), next)) {
        error = PdfError::ResourceExhausted;
        detail = "catalog write failed";
        return false;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchCatalog::rebuild(bool& rebuilt, PdfError& error, std::string& detail) {
    rebuilt = false;
    std::vector<std::vector<PdfDocumentReceipt>> journals;
    for (std::uint32_t seq = 0; seq < 32; ++seq) {
        const auto dir = directory_ + L"\\batch_" + std::to_wstring(seq);
        if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) break;
        PdfBatchJournal journal(dir);
        std::vector<PdfDocumentReceipt> receipts;
        bool recovered = false;
        if (!journal.load(receipts, recovered, error, detail)) return false;
        if (receipts.empty()) {
            error = PdfError::JournalCorrupt;
            detail = "catalog rebuild found an empty batch journal";
            return false;
        }
        journals.push_back(std::move(receipts));
    }
    std::vector<std::vector<PdfDocumentReceipt>> catalog;
    bool catalog_ok = load(catalog, error, detail);
    if (catalog_ok && journals.empty()) {
        error = PdfError::None;
        detail.clear();
        return true;
    }
    if (catalog_ok && catalog.size() == journals.size()) {
        bool matched = true;
        for (std::size_t i = 0; i < journals.size(); ++i) {
            if (!reconcile(static_cast<std::uint32_t>(i), journals[i], error, detail)) {
                matched = false;
                break;
            }
        }
        if (matched) {
            error = PdfError::None;
            detail.clear();
            return true;
        }
    }
    if (journals.empty()) {
        error = PdfError::JournalCorrupt;
        detail = "catalog rebuild found no batch journals";
        return false;
    }
    DeleteFileW(catalog_path().c_str());
    for (std::uint32_t i = 0; i < journals.size(); ++i) {
        if (!record_batch(i, journals[i], error, detail)) return false;
    }
    rebuilt = true;
    error = PdfError::None;
    detail = "catalog rebuilt from batch journals";
    return true;
}

bool PdfBatchCatalog::reconcile(std::uint32_t batch_seq,
                                const std::vector<PdfDocumentReceipt>& receipts,
                                PdfError& error, std::string& detail) {
    std::vector<std::vector<PdfDocumentReceipt>> batches;
    if (!load(batches, error, detail)) return false;
    if (batch_seq >= batches.size() || batches[batch_seq].size() != receipts.size()) {
        error = PdfError::JournalCorrupt;
        detail = "catalog reconciliation failed";
        return false;
    }
    for (std::size_t i = 0; i < receipts.size(); ++i) {
        if (batches[batch_seq][i].document_seq != receipts[i].document_seq ||
            !salix::datapacket::equal_digest(batches[batch_seq][i].source_digest, receipts[i].source_digest) ||
            !salix::datapacket::equal_digest(batches[batch_seq][i].receipt_id, receipts[i].receipt_id)) {
            error = PdfError::JournalCorrupt;
            detail = "corrupted catalog provenance rejected";
            return false;
        }
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

PdfAckJournal::PdfAckJournal(std::wstring directory) : directory_(std::move(directory)) {}

std::wstring PdfAckJournal::ack_path() const { return directory_ + L"\\acks.npak"; }

bool PdfAckJournal::record_ack(const PdfChunk& chunk, PdfError& error, std::string& detail) {
    if (directory_.empty() || GetFileAttributesW(directory_.c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::ResourceExhausted;
        detail = "ack journal directory unavailable";
        return false;
    }
    std::string body;
    if (GetFileAttributesW(ack_path().c_str()) != INVALID_FILE_ATTRIBUTES && !read_file(ack_path(), body)) {
        error = PdfError::ResourceExhausted;
        detail = "ack journal read failed";
        return false;
    }
    if (body.empty()) body = "NPAK1\n";
    std::ostringstream line;
    line << "A " << digest_hex(chunk.source_digest) << ' ' << digest_hex(chunk.packet_id) << ' '
         << chunk.document_seq << ' ' << chunk.index << '\n';
    if (body.find(line.str()) != std::string::npos) {
        error = PdfError::None;
        detail = "acknowledgement replay accepted";
        return true;
    }
    body += line.str();
    if (body.size() > kPdfMaxJournalBytes) {
        error = PdfError::ResourceExhausted;
        detail = "ack journal exceeded bound";
        return false;
    }
    if (!write_file(ack_path(), body)) {
        error = PdfError::ResourceExhausted;
        detail = "ack journal write failed";
        return false;
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfAckJournal::restore(PdfConsumerLedger& ledger, PdfError& error, std::string& detail) {
    if (GetFileAttributesW(ack_path().c_str()) == INVALID_FILE_ATTRIBUTES) {
        error = PdfError::None;
        detail.clear();
        return true;
    }
    std::string body;
    if (!read_file(ack_path(), body) || body.size() > kPdfMaxJournalBytes) {
        error = PdfError::JournalCorrupt;
        detail = "ack journal unreadable";
        return false;
    }
    std::istringstream in(body);
    std::string line;
    if (!std::getline(in, line) || line != "NPAK1") {
        error = PdfError::JournalCorrupt;
        detail = "ack journal header rejected";
        return false;
    }
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream row(line);
        std::string tag, source, packet;
        PdfChunk chunk;
        if (!(row >> tag >> source >> packet >> chunk.document_seq >> chunk.index) || tag != "A" ||
            !parse_digest(source, chunk.source_digest) || !parse_digest(packet, chunk.packet_id)) {
            error = PdfError::JournalCorrupt;
            detail = "ack journal receipt rejected";
            return false;
        }
        if (!ledger.restore_ack(chunk, error, detail)) {
            if (error == PdfError::None) error = PdfError::JournalCorrupt;
            return false;
        }
    }
    error = PdfError::None;
    detail.clear();
    return true;
}

bool PdfBatchQueue::offer(PdfBatchSession* session, PdfError& error, std::string& detail) {
    if (session == nullptr) {
        error = PdfError::ConsumerRejected;
        detail = "queue session missing";
        return false;
    }
    for (auto* waiting : waiting_) {
        if (waiting == session) {
            error = PdfError::DuplicateDocument;
            detail = "duplicate queued batch rejected";
            return false;
        }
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

PdfBatchSession* PdfBatchQueue::peek() const {
    return waiting_.empty() ? nullptr : waiting_.front();
}

} // namespace nanshe::win_research
#endif
