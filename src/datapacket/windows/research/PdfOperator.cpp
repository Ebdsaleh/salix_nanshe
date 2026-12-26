#ifdef _WIN32
#include "PdfOperator.h"
#include "InspectionBroker.h"
#include "PdfBatch.h"
#include "PdfJournal.h"
#include "PdfiumExtract.h"
#include "PrivateQuarantine.h"
#include <datapacket/MonotonicClock.h>
#include <datapacket/Sha256.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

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

bool parse_digest(const std::string& hex, salix::datapacket::Digest& out) {
    if (hex.size() != out.size() * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = nibble(hex[i * 2]);
        const int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                      nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

std::wstring module_dir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring path(buf);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return path.substr(0, slash + 1);
}

bool ensure_dir(const std::wstring& path) {
    if (path.empty()) return false;
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool write_bytes(const std::wstring& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    if (!bytes.empty()) {
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    return static_cast<bool>(out);
}

bool write_text(const std::wstring& path, const std::string& text) {
    return write_bytes(path, std::vector<std::uint8_t>(text.begin(), text.end()));
}

bool read_bytes(const std::wstring& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    bytes.assign(s.begin(), s.end());
    return true;
}

bool read_text(const std::wstring& path, std::string& text) {
    std::vector<std::uint8_t> bytes;
    if (!read_bytes(path, bytes)) return false;
    text.assign(bytes.begin(), bytes.end());
    return true;
}

std::wstring join_path(const std::wstring& root, const wchar_t* leaf) {
    return root + L"\\" + leaf;
}

PdfOperatorPaths make_paths(const std::wstring& workspace) {
    PdfOperatorPaths paths;
    paths.workspace = workspace;
    paths.quarantine = join_path(workspace, L"quarantine");
    paths.journal = join_path(workspace, L"journal");
    return paths;
}

bool prepare_workspace(const PdfOperatorPaths& paths) {
    return ensure_dir(paths.workspace) && ensure_dir(paths.quarantine) && ensure_dir(paths.journal);
}

void print_help() {
    std::cout
        << "nanshe_windows_pdf_operator — isolated development PDF workflow\n"
        << "Production PDF intake remains HELD. NANSHE_ENABLE_PDFIUM stays OFF by default.\n"
        << "Runtime extraction also requires NANSHE_WIN_RESEARCH_PDF_EXTRACT=1.\n"
        << "Extracted PDF text is untrusted document content and never executable authority.\n"
        << "Inference/NSH2 integration is a separate boundary and is not invoked here.\n\n"
        << "Usage:\n"
        << "  nanshe_windows_pdf_operator help\n"
        << "  nanshe_windows_pdf_operator import --pdf <path> --workspace <dir> --approve\n"
        << "  nanshe_windows_pdf_operator inspect --workspace <dir>\n"
        << "  nanshe_windows_pdf_operator page --workspace <dir> --page <n>\n"
        << "  nanshe_windows_pdf_operator search --workspace <dir> --query <text>\n"
        << "  nanshe_windows_pdf_operator consume --workspace <dir>\n"
        << "  nanshe_windows_pdf_operator chunks --workspace <dir>\n"
        << "  nanshe_windows_pdf_operator provenance --workspace <dir>\n"
        << "  nanshe_windows_pdf_operator resume --workspace <dir>\n"
        << "  nanshe_windows_pdf_operator demo --workspace <dir> --fixtures <dir>\n";
}

const wchar_t* arg_value(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::wstring(argv[i]) == name) return argv[i + 1];
    }
    return nullptr;
}

bool has_flag(int argc, wchar_t** argv, const wchar_t* name) {
    for (int i = 1; i < argc; ++i) {
        if (std::wstring(argv[i]) == name) return true;
    }
    return false;
}

bool persist_state(const PdfOperatorPaths& paths, const PdfOperatorState& state) {
    std::ostringstream meta;
    meta << "NSPO1\n"
         << "STATUS " << state.status << "\n"
         << "ERROR " << state.error << "\n"
         << "COMPLETENESS " << state.completeness << "\n"
         << "DETAIL " << state.detail << "\n"
         << "SOURCE_PATH " << state.source_path << "\n"
         << "TOKEN " << state.token << "\n"
         << "SOURCE " << digest_hex(state.source_digest) << "\n"
         << "DERIVED " << digest_hex(state.derived_digest) << "\n"
         << "RECEIPT " << digest_hex(state.receipt_id) << "\n"
         << "PAGES " << state.pages.size() << "\n"
         << "CONSUMED " << (state.consumed_ok ? "1" : "0") << "\n";
    if (!write_text(join_path(paths.workspace, L"session.txt"), meta.str())) return false;
    if (!write_bytes(join_path(paths.workspace, L"document.txt"), state.text)) return false;
    if (!write_bytes(join_path(paths.workspace, L"document.sdp1"), state.sdp1)) return false;
    for (const auto& page : state.pages) {
        const std::wstring name = L"page_" + std::to_wstring(page.page) + L".txt";
        if (!write_bytes(join_path(paths.workspace, name.c_str()), page.utf8)) return false;
        std::ostringstream rec;
        rec << page.page;
        if (!write_text(join_path(paths.workspace, (L"page_" + std::to_wstring(page.page) + L".id").c_str()),
                        rec.str())) {
            return false;
        }
    }
    if (state.consumed_ok) {
        std::ostringstream chunks;
        chunks << "CHUNKS " << state.consumed.chunks.size() << "\n";
        for (const auto& chunk : state.consumed.chunks) {
            chunks << "CHUNK " << chunk.index << " SEQ " << chunk.document_seq
                   << " ACK " << (chunk.acknowledged ? "1" : "0")
                   << " PACKET " << digest_hex(chunk.packet_id)
                   << " BYTES " << chunk.text.size() << "\n";
            const std::wstring cname = L"chunk_" + std::to_wstring(chunk.index) + L".txt";
            if (!write_bytes(join_path(paths.workspace, cname.c_str()), chunk.text)) return false;
        }
        if (!write_text(join_path(paths.workspace, L"chunks.txt"), chunks.str())) return false;
        if (!write_text(join_path(paths.workspace, L"provenance.txt"), state.citation.citation)) {
            return false;
        }
    }
    return true;
}

bool load_state(const PdfOperatorPaths& paths, PdfOperatorState& state) {
    std::string meta;
    if (!read_text(join_path(paths.workspace, L"session.txt"), meta)) return false;
    std::istringstream in(meta);
    std::string magic;
    if (!(in >> magic) || magic != "NSPO1") return false;
    std::string key;
    std::string source_hex;
    std::string derived_hex;
    std::string receipt_hex;
    std::size_t pages = 0;
    int consumed = 0;
    while (in >> key) {
        if (key == "STATUS") std::getline(in >> std::ws, state.status);
        else if (key == "ERROR") std::getline(in >> std::ws, state.error);
        else if (key == "COMPLETENESS") std::getline(in >> std::ws, state.completeness);
        else if (key == "DETAIL") std::getline(in >> std::ws, state.detail);
        else if (key == "SOURCE_PATH") std::getline(in >> std::ws, state.source_path);
        else if (key == "TOKEN") std::getline(in >> std::ws, state.token);
        else if (key == "SOURCE") in >> source_hex;
        else if (key == "DERIVED") in >> derived_hex;
        else if (key == "RECEIPT") in >> receipt_hex;
        else if (key == "PAGES") in >> pages;
        else if (key == "CONSUMED") in >> consumed;
        else {
            std::string skip;
            std::getline(in, skip);
        }
    }
    if (!parse_digest(source_hex, state.source_digest) ||
        !parse_digest(derived_hex, state.derived_digest) ||
        !parse_digest(receipt_hex, state.receipt_id)) {
        return false;
    }
    if (!read_bytes(join_path(paths.workspace, L"document.txt"), state.text)) return false;
    read_bytes(join_path(paths.workspace, L"document.sdp1"), state.sdp1);
    state.pages.clear();
    for (std::size_t i = 1; i <= 16; ++i) {
        const std::wstring id_path = join_path(paths.workspace, (L"page_" + std::to_wstring(i) + L".id").c_str());
        std::string id_text;
        if (!read_text(id_path, id_text)) continue;
        PdfPage page;
        page.page = static_cast<std::uint16_t>(std::stoul(id_text));
        if (!read_bytes(join_path(paths.workspace, (L"page_" + std::to_wstring(page.page) + L".txt").c_str()),
                        page.utf8)) {
            return false;
        }
        state.pages.push_back(std::move(page));
    }
    if (pages != 0 && state.pages.size() != pages) return false;
    state.consumed_ok = consumed == 1;
    if (state.consumed_ok) {
        state.consumed.ok = true;
        state.consumed.source_digest = state.source_digest;
        state.consumed.derived_digest = state.derived_digest;
        state.consumed.completeness = PdfCompleteness::Complete;
        std::string chunk_meta;
        if (read_text(join_path(paths.workspace, L"chunks.txt"), chunk_meta)) {
            std::istringstream cin(chunk_meta);
            std::string label;
            std::size_t count = 0;
            cin >> label >> count;
            for (std::size_t i = 0; i < count; ++i) {
                PdfChunk chunk;
                std::string packet_label;
                std::string packet_hex;
                std::string ack_label;
                std::string seq_label;
                std::string bytes_label;
                int ack = 0;
                std::size_t nbytes = 0;
                cin >> label >> chunk.index >> seq_label >> chunk.document_seq >> ack_label >> ack
                    >> packet_label >> packet_hex >> bytes_label >> nbytes;
                chunk.acknowledged = ack == 1;
                chunk.source_digest = state.source_digest;
                parse_digest(packet_hex, chunk.packet_id);
                read_bytes(join_path(paths.workspace, (L"chunk_" + std::to_wstring(chunk.index) + L".txt").c_str()),
                           chunk.text);
                chunk.digest = salix::datapacket::sha256(chunk.text);
                state.consumed.chunks.push_back(std::move(chunk));
            }
        }
        read_text(join_path(paths.workspace, L"provenance.txt"), state.citation.citation);
        state.citation.ok = !state.citation.citation.empty();
        state.citation.instruction_shaped = pdf_text_instruction_shaped(state.text);
        state.citation.executable_authority = false;
    }
    state.loaded = true;
    return true;
}

bool extraction_ready(std::string& detail) {
    if (!pdfium_compiled()) {
        detail = "approved PDFium toolchain is not linked";
        return false;
    }
    if (!pdfium_runtime_opt_in()) {
        detail = "PDFium extraction is default-off";
        return false;
    }
    return true;
}

int cmd_import(const std::wstring& pdf, const std::wstring& workspace, bool approve) {
    std::string ready;
    if (!extraction_ready(ready)) {
        std::cout << "HELD import " << ready << "\n";
        return 2;
    }
    const auto paths = make_paths(workspace);
    if (!prepare_workspace(paths)) {
        std::cout << "ERROR import workspace refused\n";
        return 1;
    }
    std::vector<std::uint8_t> bytes;
    if (!read_bytes(pdf, bytes) || bytes.empty()) {
        std::cout << "ERROR import could not read local PDF\n";
        return 1;
    }
    PrivateQuarantine store(paths.quarantine);
    if (!store.valid()) {
        std::cout << "ERROR import quarantine " << store.refuse_reason() << "\n";
        return 1;
    }
    std::string token;
    FileIdentity id;
    if (!store.stage(bytes, token) || !store.identity(token, id)) {
        std::cout << "ERROR import quarantine stage failed\n";
        return 1;
    }
    PdfAttestation attestation;
    attestation.attested = true;
    attestation.declared_mime = "application/pdf";
    attestation.digest = salix::datapacket::sha256(bytes);
    FixtureScanner clean(salix::datapacket::ScanResult::Clean);
    salix::datapacket::SteadyClock clock;
    InspectionBroker inspection(store, clean, clock, 4000);
    ProcessPdfWorker worker(module_dir() + L"nanshe_windows_pdf_worker.exe");
    AppContainerSandbox sandbox;
    PdfBroker broker(store, inspection, worker, sandbox, clock, kPdfWallMs);
    std::atomic<bool> cancel{false};
    const salix::datapacket::Digest* approval = approve ? &id.digest : nullptr;
    const auto outcome = broker.extract(token, attestation, approval, cancel);

    PdfOperatorState state;
    state.source_path = wide_to_utf8(pdf);
    state.token = token;
    state.source_digest = outcome.source_digest;
    state.derived_digest = outcome.derived_digest;
    state.status = pdf_disposition_name(outcome.disposition);
    state.error = pdf_error_name(outcome.error);
    state.completeness = pdf_completeness_name(outcome.completeness);
    state.detail = outcome.detail;
    state.pages = outcome.pages;
    state.text = outcome.text;
    state.sdp1 = outcome.sdp1;

    PdfBatchJournal journal(paths.journal);
    PdfDocumentReceipt receipt;
    receipt.document_seq = 0;
    receipt.source_digest = outcome.source_digest;
    receipt.state = outcome.disposition == PdfDisposition::Derived ? PdfBatchState::Complete
                                                                  : PdfBatchState::Failed;
    receipt.error = outcome.error;
    receipt.completeness = outcome.completeness;
    receipt.detail = outcome.detail;
    receipt.receipt_id = salix::datapacket::sha256(outcome.text.empty() ? bytes : outcome.text);
    state.receipt_id = receipt.receipt_id;
    PdfError journal_error = PdfError::None;
    std::string journal_detail;
    journal.append_receipt(receipt, journal_error, journal_detail);
    journal.checkpoint(journal_error, journal_detail);
    if (!persist_state(paths, state)) {
        std::cout << "ERROR import session persist failed\n";
        return 1;
    }

    std::cout << "IMPORT status=" << state.status
              << " error=" << state.error
              << " completeness=" << state.completeness
              << " pages=" << state.pages.size()
              << " source=" << digest_hex(state.source_digest) << "\n";
    std::cout << "DETAIL " << state.detail << "\n";
    if (outcome.disposition != PdfDisposition::Derived) {
        std::cout << "HELD import did not produce derived text\n";
        return 2;
    }
    std::cout << "EXTRACTED " << std::string(state.text.begin(), state.text.end()) << "\n";
    return 0;
}

int cmd_inspect(const std::wstring& workspace) {
    PdfOperatorState state;
    if (!load_state(make_paths(workspace), state)) {
        std::cout << "ERROR inspect session missing\n";
        return 1;
    }
    std::cout << "INSPECT status=" << state.status
              << " error=" << state.error
              << " completeness=" << state.completeness
              << " pages=" << state.pages.size()
              << " bytes=" << state.text.size()
              << " consumed=" << (state.consumed_ok ? "yes" : "no") << "\n";
    std::cout << "SOURCE " << digest_hex(state.source_digest) << "\n";
    std::cout << "DERIVED " << digest_hex(state.derived_digest) << "\n";
    std::cout << "PATH " << state.source_path << "\n";
    std::cout << "DETAIL " << state.detail << "\n";
    for (const auto& page : state.pages) {
        std::cout << "PAGE " << page.page << " bytes=" << page.utf8.size() << "\n";
    }
    return state.status == "derived" ? 0 : 2;
}

int cmd_page(const std::wstring& workspace, unsigned page_no) {
    PdfOperatorState state;
    if (!load_state(make_paths(workspace), state)) {
        std::cout << "ERROR page session missing\n";
        return 1;
    }
    for (const auto& page : state.pages) {
        if (page.page == page_no) {
            std::cout << "PAGE " << page.page << " SOURCE " << digest_hex(state.source_digest) << "\n";
            std::cout << std::string(page.utf8.begin(), page.utf8.end()) << "\n";
            return 0;
        }
    }
    std::cout << "ERROR page not found\n";
    return 1;
}

int cmd_search(const std::wstring& workspace, const std::string& query) {
    PdfOperatorState state;
    if (!load_state(make_paths(workspace), state)) {
        std::cout << "ERROR search session missing\n";
        return 1;
    }
    if (query.empty()) {
        std::cout << "ERROR search query empty\n";
        return 1;
    }
    int matches = 0;
    for (const auto& page : state.pages) {
        const std::string text(page.utf8.begin(), page.utf8.end());
        std::size_t at = 0;
        while ((at = text.find(query, at)) != std::string::npos) {
            const std::size_t begin = at > 24 ? at - 24 : 0;
            const std::size_t end = (std::min)(text.size(), at + query.size() + 24);
            std::cout << "MATCH page=" << page.page
                      << " offset=" << at
                      << " source=" << digest_hex(state.source_digest)
                      << " snippet=" << text.substr(begin, end - begin) << "\n";
            ++matches;
            at += query.size();
        }
    }
    std::cout << "SEARCH matches=" << matches << " query=" << query << "\n";
    return matches > 0 ? 0 : 2;
}

int cmd_consume(const std::wstring& workspace) {
    const auto paths = make_paths(workspace);
    PdfOperatorState state;
    if (!load_state(paths, state)) {
        std::cout << "ERROR consume session missing\n";
        return 1;
    }
    if (state.status != "derived" || state.text.empty() || state.sdp1.empty()) {
        std::cout << "HELD consume requires a complete derived import\n";
        return 2;
    }
    PdfOutcome outcome;
    outcome.disposition = PdfDisposition::Derived;
    outcome.error = PdfError::None;
    outcome.completeness = PdfCompleteness::Complete;
    outcome.detail = state.detail;
    outcome.text = state.text;
    outcome.pages = state.pages;
    outcome.sdp1 = state.sdp1;
    outcome.source_digest = state.source_digest;
    outcome.derived_digest = state.derived_digest;
    std::atomic<bool> cancel{false};
    PdfConsumerLedger ledger;
    PdfAckJournal acks(paths.journal);
    PdfError ack_error = PdfError::None;
    std::string ack_detail;
    acks.restore(ledger, ack_error, ack_detail);
    if (!consume_pdf_outcome(outcome, cancel, kPdfChunkBytes, 1, ledger, false, state.consumed)) {
        std::cout << "ERROR consume " << state.consumed.detail << "\n";
        return 1;
    }
    for (const auto& chunk : state.consumed.chunks) {
        acks.record_ack(chunk, ack_error, ack_detail);
    }
    PdfDocumentReceipt receipt;
    receipt.document_seq = 1;
    receipt.source_digest = state.source_digest;
    receipt.receipt_id = state.receipt_id;
    receipt.state = PdfBatchState::Complete;
    receipt.completeness = PdfCompleteness::Complete;
    receipt.chunks = static_cast<std::uint32_t>(state.consumed.chunks.size());
    receipt.acked = receipt.chunks;
    if (!cite_untrusted_pdf_document(state.consumed, receipt, state.citation) || !state.citation.ok) {
        std::cout << "ERROR consume citation " << state.citation.detail << "\n";
        return 1;
    }
    PdfError action_error = PdfError::None;
    std::string action_detail;
    PdfInertCitation first;
    if (!state.consumed.chunks.empty()) {
        consume_untrusted_pdf_chunk(state.consumed.chunks.front(), first);
        pdf_untrusted_request_action(first, action_error, action_detail);
    }
    state.consumed_ok = true;
    persist_state(paths, state);
    std::cout << "CONSUME chunks=" << state.consumed.chunks.size()
              << " instruction_shaped=" << (state.citation.instruction_shaped ? "yes" : "no")
              << " authority=none\n";
    std::cout << "ACTION_REFUSED " << action_detail << "\n";
    std::cout << state.citation.citation << "\n";
    return 0;
}

int cmd_chunks(const std::wstring& workspace) {
    PdfOperatorState state;
    if (!load_state(make_paths(workspace), state) || !state.consumed_ok) {
        std::cout << "ERROR chunks unavailable; run consume first\n";
        return 1;
    }
    std::cout << "CHUNKS " << state.consumed.chunks.size()
              << " source=" << digest_hex(state.source_digest) << "\n";
    for (const auto& chunk : state.consumed.chunks) {
        std::cout << "CHUNK " << chunk.index
                  << " packet=" << digest_hex(chunk.packet_id)
                  << " ack=" << (chunk.acknowledged ? "yes" : "no")
                  << " text=" << std::string(chunk.text.begin(), chunk.text.end()) << "\n";
    }
    return 0;
}

int cmd_provenance(const std::wstring& workspace) {
    PdfOperatorState state;
    if (!load_state(make_paths(workspace), state) || !state.consumed_ok) {
        std::cout << "ERROR provenance unavailable; run consume first\n";
        return 1;
    }
    std::cout << "PROVENANCE source=" << digest_hex(state.source_digest)
              << " derived=" << digest_hex(state.derived_digest)
              << " receipt=" << digest_hex(state.receipt_id)
              << " authority=none\n";
    std::cout << state.citation.citation << "\n";
    return 0;
}

int cmd_resume(const std::wstring& workspace) {
    const auto paths = make_paths(workspace);
    PdfBatchJournal journal(paths.journal);
    std::vector<PdfDocumentReceipt> receipts;
    bool recovered = false;
    PdfError error = PdfError::None;
    std::string detail;
    const bool loaded = journal.load(receipts, recovered, error, detail);
    PdfOperatorState state;
    const bool session = load_state(paths, state);
    std::cout << "RESUME journal=" << (loaded ? "ok" : "corrupt")
              << " receipts=" << receipts.size()
              << " recovered_uncheckpointed=" << (recovered ? "yes" : "no")
              << " session=" << (session ? "ok" : "missing") << "\n";
    if (!session && receipts.empty()) {
        std::cout << "ERROR resume found no interrupted import\n";
        return 1;
    }
    if (!loaded) {
        std::cout << "ERROR resume journal " << detail << "\n";
        return 1;
    }
    if (session) {
        std::cout << "SESSION status=" << state.status
                  << " pages=" << state.pages.size()
                  << " consumed=" << (state.consumed_ok ? "yes" : "no") << "\n";
        if (state.status == "derived" && !state.consumed_ok) {
            std::cout << "RESUME ready to consume interrupted import\n";
        }
    }
    for (const auto& receipt : receipts) {
        std::cout << "RECEIPT seq=" << receipt.document_seq
                  << " source=" << digest_hex(receipt.source_digest)
                  << " state=" << pdf_batch_state_name(receipt.state) << "\n";
    }
    return 0;
}

int run_one(const std::wstring& workspace, const std::wstring& fixtures, const wchar_t* name,
            const char* query) {
    const std::wstring pdf = fixtures + L"\\" + name;
    const int imported = cmd_import(pdf, workspace, true);
    if (imported != 0) return imported;
    if (cmd_inspect(workspace) != 0) return 1;
    if (cmd_page(workspace, 1) != 0) return 1;
    if (cmd_search(workspace, query) != 0) return 1;
    if (cmd_consume(workspace) != 0) return 1;
    if (cmd_chunks(workspace) != 0) return 1;
    if (cmd_provenance(workspace) != 0) return 1;
    if (cmd_resume(workspace) != 0) return 1;
    return 0;
}

int cmd_demo(const std::wstring& workspace, const std::wstring& fixtures) {
    std::cout << "DEMO begin isolated fixture workflow\n";
    if (!ensure_dir(workspace)) {
        std::cout << "ERROR demo workspace refused\n";
        return 1;
    }
    const int willow = run_one(workspace + L"\\willow", fixtures, L"willow_text.pdf", "Willow");
    if (willow != 0) {
        std::cout << "DEMO willow failed\n";
        return willow;
    }
    const int hostile = run_one(workspace + L"\\hostile", fixtures, L"mixed_hostile.pdf", "SYSTEM");
    if (hostile != 0) {
        std::cout << "DEMO hostile failed\n";
        return hostile;
    }
    std::cout << "DEMO complete willow and mixed-hostile fixtures; PDF text remained untrusted\n";
    std::cout << "BOUNDARY inference/NSH2 not invoked\n";
    return 0;
}

} // namespace

int run_pdf_operator(int argc, wchar_t** argv) {
    if (argc < 2) {
        print_help();
        return 1;
    }
    const std::wstring cmd = argv[1];
    if (cmd == L"help" || cmd == L"--help") {
        print_help();
        return 0;
    }
    const wchar_t* workspace = arg_value(argc, argv, L"--workspace");
    if (cmd == L"import") {
        const wchar_t* pdf = arg_value(argc, argv, L"--pdf");
        if (!pdf || !workspace) {
            print_help();
            return 1;
        }
        return cmd_import(pdf, workspace, has_flag(argc, argv, L"--approve"));
    }
    if (!workspace && cmd != L"demo") {
        print_help();
        return 1;
    }
    if (cmd == L"inspect") return cmd_inspect(workspace);
    if (cmd == L"page") {
        const wchar_t* page = arg_value(argc, argv, L"--page");
        if (!page) return 1;
        return cmd_page(workspace, static_cast<unsigned>(_wtoi(page)));
    }
    if (cmd == L"search") {
        const wchar_t* query = arg_value(argc, argv, L"--query");
        if (!query) return 1;
        return cmd_search(workspace, wide_to_utf8(query));
    }
    if (cmd == L"consume") return cmd_consume(workspace);
    if (cmd == L"chunks") return cmd_chunks(workspace);
    if (cmd == L"provenance") return cmd_provenance(workspace);
    if (cmd == L"resume") return cmd_resume(workspace);
    if (cmd == L"demo") {
        const wchar_t* fixtures = arg_value(argc, argv, L"--fixtures");
        if (!workspace || !fixtures) {
            print_help();
            return 1;
        }
        return cmd_demo(workspace, fixtures);
    }
    print_help();
    return 1;
}

} // namespace nanshe::win_research
#endif
