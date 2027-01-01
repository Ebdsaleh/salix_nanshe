#include <net/SecureRandom.h>
#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#else
#include <cerrno>
#include <unistd.h>
#if defined(__linux__)
#include <sys/random.h>
#endif
#endif
namespace nanshe::net {
bool secure_random(std::vector<std::uint8_t>& out, std::size_t count) noexcept {
    out.assign(count, 0);
    if (count == 0) return true;
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(count), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__linux__)
    std::size_t got = 0;
    while (got < count) {
        const ssize_t n = getrandom(out.data() + got, count - got, 0);
        if (n < 0) { if (errno == EINTR) continue; out.clear(); return false; }
        got += static_cast<std::size_t>(n);
    }
    return true;
#else
    for (std::size_t off = 0; off < count; off += 256) {
        const std::size_t n = count - off < 256 ? count - off : 256;
        if (getentropy(out.data() + off, n) != 0) { out.clear(); return false; }
    }
    return true;
#endif
}
} // namespace nanshe::net
