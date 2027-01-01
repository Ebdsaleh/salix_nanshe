#include "Scanner.h"

namespace ap1 {
ScanTrust installedScanTrust() {
#ifdef NANSHE_AP1_PROVIDER_ID
    constexpr char hex[] = NANSHE_AP1_PROVIDER_KEY;
    static_assert(sizeof(hex) == 129, "P-256 public pin must be 64 bytes");
    const std::string digits = "0123456789abcdef";
    ScanTrust result{NANSHE_AP1_PROVIDER_ID, {}, beginProviderScan};
    for (std::size_t i = 0; i < result.key.size(); ++i) {
        auto a = digits.find(hex[i * 2]), b = digits.find(hex[i * 2 + 1]);
        if (a >= 16 || b >= 16) return {};
        result.key[i] = static_cast<std::uint8_t>(16 * a + b);
    }
    return result;
#else
    return {};
#endif
}
} // namespace ap1
