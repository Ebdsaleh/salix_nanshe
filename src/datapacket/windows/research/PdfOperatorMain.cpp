#ifdef _WIN32
#include "PdfOperator.h"

int wmain(int argc, wchar_t** argv) {
    return nanshe::win_research::run_pdf_operator(argc, argv);
}
#endif
