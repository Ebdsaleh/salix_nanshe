#include "Gate.h"

#include <datapacket/RetrievalPipeline.h>
#include <algorithm>
#include <string_view>

namespace ap1 {
namespace {
using View = std::string_view;

bool framed(View line) {
    if (line.empty()) return false;
    const auto tag = line.front();
    line.remove_prefix(1);
    const auto digits = [&line] {
        auto count = line.find_first_not_of("0123456789");
        if (count == 0) return false;
        line.remove_prefix(std::min(line.size(), count));
        return true;
    };
    if (tag == 'A') {
        if (!digits()) return false;
    } else if (tag != 'Q') return false;
    if (line.empty() || line.front() != ' ') return false;
    line.remove_prefix(1);
    return !line.empty() && digits() && line.empty();
}

std::string format(std::string name) {
    if (name.empty() || name.size() > 255 || name.front() == ' ' ||
        name.find_first_of("/\\:*?\"<>|\t\n\r") != std::string::npos) throw Error("UNSUPPORTED");
    requireText(Bytes(name.begin(), name.end()));
    for (auto& ch : name)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch + ('a' - 'A'));
    const auto dot = name.rfind('.');
    if (dot == std::string::npos || dot == 0) throw Error("UNSUPPORTED");
    auto base = name.substr(0, name.find('.'));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    if (base.empty() || base == "nul" || base == "con" || base == "prn" ||
        base == "aux" || base == "conin$" || base == "conout$" ||
        ((base.compare(0,3,"com") == 0 || base.compare(0,3,"lpt") == 0) &&
         ((base.size() == 4 && base[3] >= '0' && base[3] <= '9') ||
          base.substr(3) == "\xc2\xb9" || base.substr(3) == "\xc2\xb2" ||
          base.substr(3) == "\xc2\xb3"))) throw Error("UNSUPPORTED");
    if (name == "cmakelists.txt") return "cmake";
    const auto ext = name.substr(dot + 1);
    for (auto allowed : {"txt","md","markdown","c","cc","cpp","cxx","h","hh","hpp","hxx",
                         "py","json","yaml","yml","cmake","ini","toml","csv","tsv"})
        if (ext == allowed) return ext;
    throw Error("UNSUPPORTED");
}

// Signatures with printable prefixes can survive UTF-8 validation. Refuse
// ambiguous evidence rather than trying to parse or extract a second format.
void checkSignatures(View data) {
    if (data.substr(0, 3) == "\xef\xbb\xbf") data.remove_prefix(3);
    const auto first = data.find_first_not_of(" \t\r\n");
    if (first == View::npos) throw Error("UNSUPPORTED");
    data.remove_prefix(first);
    for (View sig : {"MZ", "GIF87a", "GIF89a", "Rar!", "7z\xbc\xaf", "!<arch>\n",
                     "PK\x03\x04", "PK\x05\x06", "PK\x07\x08", "\x7f" "ELF",
                     "SQLite format 3", "MSCF", "ITSF", "BZh", "070701", "070702", "070707"})
        if (data.substr(0, sig.size()) == sig) throw Error("UNSUPPORTED");
    if (data.find("%PDF-") != View::npos || data.find("%%EOF") != View::npos ||
        (data.size() >= 262 && data.substr(257,5) == "ustar"))
        throw Error("UNSUPPORTED");
}
} // namespace

void Policy::poll() const {
#if defined(NANSHE_DEV_LOCAL_TEXT) && NANSHE_DEV_LOCAL_TEXT == 1
    if (check) check();
    if (!enabled) throw Error("POLICY");
    if (!confirmed) throw Error("UNAUTHORIZED");
#else
    throw Error("POLICY");
#endif
}

void requireText(const Bytes& bytes) {
    if (bytes.empty() || bytes.size() > 262144) throw Error("SIZE");
    if (!salix::datapacket::passive_utf8_text(bytes)) {
        for (auto c : bytes)
            if (c < 32 && c != '\t' && c != '\r' && c != '\n') throw Error("CONTROL");
        throw Error("UTF8");
    }
    const View content(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    // UTF-8 scalar structure was checked above. Reject DEL, C1 and the
    // Unicode Bidi_Control set including ALM, LRM, RLM and isolates.
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto c = bytes[i];
        if (c == 127 || (c == 0xc2 && bytes[i+1] <= 0x9f) ||
            (c == 0xd8 && bytes[i+1] == 0x9c) ||
            (c == 0xe2 && ((bytes[i+1] == 0x80 &&
                (bytes[i+2] == 0x8e || bytes[i+2] == 0x8f ||
                (bytes[i+2] >= 0xaa && bytes[i+2] <= 0xae))) ||
                (bytes[i+1] == 0x81 && bytes[i+2] >= 0xa6 && bytes[i+2] <= 0xa9))))
            throw Error("CONTROL");
    }
    for (auto prefix : {"<|", "<fim_", "<gh_", "<issue_", "<commit_", "<jupyter_",
                        "<filename", "<empty_output", "<reponame"})
        if (content.find(prefix) != View::npos) throw Error("TEMPLATE");
    std::size_t start = 0;
    while (start < content.size()) {
        const auto end = content.find_first_of("\r\n", start);
        if (framed(content.substr(start, end - start))) throw Error("TEMPLATE");
        if (end == View::npos) break;
        start = end + 1;
    }
}

void gate(const Item& item, const Bytes& bytes, const Policy& policy) {
    policy.poll();
    if (item.origin != 0 || item.method != 0 || item.purpose != "answer-question")
        throw Error("POLICY");
    if (item.expectedMime != "text/plain") throw Error("MIME");
    if (bytes.empty() || bytes.size() > 262144 || bytes.size() != item.maxBytes ||
        !item.declaredSize || *item.declaredSize != bytes.size()) throw Error("SIZE");
    if (format(item.display) != item.format) throw Error("UNSUPPORTED");
    if (!item.expectedHash || hash(bytes) != *item.expectedHash) throw Error("HASH");
    policy.poll();
    checkSignatures(View(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    requireText(bytes);
    policy.poll();
}

void senderGate(const Item& item, const Bytes& bytes, const Origin& origin, const Policy& policy) {
    policy.poll();
    if (!origin.picker || !origin.local || !origin.regular || origin.downloaded ||
        origin.restored || origin.evidence == D{}) throw Error("UNAUTHORIZED");
    if (!item.expectedHash || origin.digest != *item.expectedHash) throw Error("STALE");
    gate(item, bytes, policy);
}
} // namespace ap1
