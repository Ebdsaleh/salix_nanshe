#ifdef _WIN32
#include "PdfiumPackage.h"
#include <datapacket/Sha256.h>
#include <windows.h>
#include <fstream>
#include <iterator>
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

bool read_file(const std::wstring& path, std::vector<std::uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !out.empty();
}

std::wstring module_directory() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring path(buf);
    const auto slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return path.substr(0, slash);
}

} // namespace

bool bind_pdfium_search_path(std::string& detail) {
    const auto dir = module_directory();
    if (dir.empty()) {
        detail = "helper directory unavailable";
        return false;
    }
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        detail = "DLL search restriction failed";
        return false;
    }
    if (!SetDllDirectoryW(dir.c_str())) {
        detail = "DLL directory bind failed";
        return false;
    }
    detail = "PDFium loader confined to helper directory";
    return true;
}

PdfiumPackageStatus verify_pdfium_dll(const std::wstring& dll_path) {
    PdfiumPackageStatus out;
    out.dll_path = dll_path;
    if (dll_path.empty() || GetFileAttributesW(dll_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        out.detail = "pdfium.dll missing";
        return out;
    }
    std::vector<std::uint8_t> bytes;
    if (!read_file(dll_path, bytes)) {
        out.detail = "pdfium.dll unreadable";
        return out;
    }
    out.dll_sha256 = digest_hex(salix::datapacket::sha256(bytes));
    if (out.dll_sha256 != kPdfiumDllSha256) {
        out.detail = "pdfium.dll hash mismatch";
        return out;
    }
    out.ok = true;
    out.error = PdfError::None;
    out.detail = "pdfium.dll hash matched";
    return out;
}

PdfiumPackageStatus verify_loaded_pdfium() {
    PdfiumPackageStatus out;
    HMODULE mod = GetModuleHandleW(L"pdfium.dll");
    if (!mod) {
        out.detail = "pdfium.dll is not loaded";
        return out;
    }
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        out.detail = "loaded pdfium.dll path unavailable";
        return out;
    }
    out = verify_pdfium_dll(buf);
    if (!out.ok) return out;
    const auto dir = module_directory();
    std::wstring loaded(buf);
    if (dir.empty() || loaded.size() <= dir.size() ||
        _wcsnicmp(loaded.c_str(), dir.c_str(), dir.size()) != 0 ||
        (loaded[dir.size()] != L'\\' && loaded[dir.size()] != L'/')) {
        out.ok = false;
        out.error = PdfError::PackageUnverified;
        out.detail = "loaded pdfium.dll escaped helper directory";
        return out;
    }
    out.detail = "loaded pdfium.dll hash and path matched";
    return out;
}

PdfiumPackageStatus verify_staged_pdfium_beside_module() {
    const auto dir = module_directory();
    if (dir.empty()) {
        PdfiumPackageStatus out;
        out.detail = "helper directory unavailable";
        return out;
    }
    return verify_pdfium_dll(dir + L"\\pdfium.dll");
}

PdfiumPackageStatus verify_pdfium_beside_helper(const std::wstring& helper_path) {
    PdfiumPackageStatus out;
    const auto slash = helper_path.find_last_of(L"\\/");
    if (helper_path.empty() || slash == std::wstring::npos) {
        out.detail = "helper directory unavailable";
        return out;
    }
    return verify_pdfium_dll(helper_path.substr(0, slash) + L"\\pdfium.dll");
}

} // namespace nanshe::win_research
#endif
