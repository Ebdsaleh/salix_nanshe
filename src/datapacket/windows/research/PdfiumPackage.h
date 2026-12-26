#pragma once
#ifdef _WIN32
// Isolated PDFium DLL custody. Verifies the staged component package and
// confines loader search to the helper directory. Default builds stay unused.
#include "PdfPolicy.h"
#include <string>

namespace nanshe::win_research {

constexpr char kPdfiumDllSha256[] =
    "081ba35329c0399443764635e9b455f7e13dcf852ee9eb541ee1a9a3b817cb8c";
constexpr char kPdfiumImportSha256[] =
    "58b966a5c8bdef689bbd5585c0c186a1c51cb6423b672f83eeab111e7d104d2d";

struct PdfiumPackageStatus {
    bool ok = false;
    PdfError error = PdfError::PackageUnverified;
    std::string detail;
    std::wstring dll_path;
    std::string dll_sha256;
};

bool bind_pdfium_search_path(std::string& detail);
PdfiumPackageStatus verify_pdfium_dll(const std::wstring& dll_path);
PdfiumPackageStatus verify_loaded_pdfium();
PdfiumPackageStatus verify_staged_pdfium_beside_module();
PdfiumPackageStatus verify_pdfium_beside_helper(const std::wstring& helper_path);

} // namespace nanshe::win_research
#endif
