#ifdef _WIN32
// Default-off M03 helper. Genuine PDFium extraction is HELD. This process
// never parses PDF, never opens URLs, and never writes derived text on success.
#include "PdfPolicy.h"
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <iterator>
#include <vector>

using namespace nanshe::win_research;

int main() {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    std::vector<std::uint8_t> input((std::istreambuf_iterator<char>(std::cin)),
                                    std::istreambuf_iterator<char>());
    std::array<std::uint8_t, kPdfChallengeBytes> challenge{};
    std::vector<std::uint8_t> payload;
    PdfFrame frame;
    frame.status = kPdfStatusHeld;
    if (decode_pdf_request(input, challenge, payload)) {
        frame.challenge = challenge;
    }
    std::vector<std::uint8_t> out;
    if (!encode_pdf_result(frame, out)) return 2;
    std::cout.write(reinterpret_cast<const char*>(out.data()),
                    static_cast<std::streamsize>(out.size()));
    return 0;
}
#endif
