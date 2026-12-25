#include "Reservations.h"
#include <core/GenerationTurn.h>
#include <algorithm>
#include <chrono>
#include <locale>
#include <sstream>
#include <thread>
#ifdef _WIN32
#include "WinSecurity.h"
#include <shlobj.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace interop {
namespace {
constexpr unsigned slots = 16;
constexpr Id format = 0x314c4f4f5048534eULL;
constexpr Id mib = Id{1} << 20;
Id clockMs() { return core::SteadyMonoClock{}.now_ms(); }
struct Entry {
    Id magic = format, owner = 0, birth = 0, expiry = 0, rss = 0, ram = 0, gpu = 0, device = 0, ramCap = 0,
       gpuCap = 0;
};
static_assert(sizeof(Entry) == 80);
void add(Id &total, Id value) {
    require(value <= UINT64_MAX - total);
    total += value;
}
void cap(Id &current, Id bound) {
    if (bound && (!current || current > bound))
        current = bound;
}
struct Totals {
    Id count = 0, expired = 0, ram = 0, rss = 0, gpu = 0, device = 0, ramCap = 0, gpuCap = 0;
    void include(const Entry &r, Id now) {
        require(r.magic == format && r.owner && r.birth && r.expiry >= r.birth && r.ram >= r.rss && r.ram &&
                r.gpu >= r.device);
        ++count;
        if (now >= r.expiry)
            ++expired;
        add(ram, r.ram);
        add(rss, r.rss);
        add(gpu, r.gpu);
        add(device, r.device);
        cap(ramCap, r.ramCap);
        cap(gpuCap, r.gpuCap);
    }
};
// Stable user-local file. Only locked records have meaning. Locks live beyond
// EOF so Windows mandatory range locks never obstruct serialized record I/O.
class Registry {
#ifdef _WIN32
    win::Handle file;
#else
    int file = -1;
#endif
  public:
    Registry() {
#ifdef _WIN32
        wchar_t base[MAX_PATH]{};
        require(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, base) == S_OK);
        std::wstring path(base);
        require(path.size() > 3 && path.substr(1, 2) == L":\\" &&
                GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED);
        win::Security sec(false);
        file = win::Handle(CreateFileW((path + L"\\SalixNanshe-reservations-v1.bin").c_str(),
                                       GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       sec.attributes(), OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        require(bool(file) && GetFileType(file.get()) == FILE_TYPE_DISK &&
                GetFileInformationByHandle(file.get(), &info) &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
                info.nNumberOfLinks == 1 && !info.nFileSizeHigh &&
                info.nFileSizeLow <= slots * sizeof(Entry));
        sec.verify(file.get());
#else
        const auto name = "/tmp/.salix-nanshe-reservations-v1-" + std::to_string(geteuid());
        file = ::open(name.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
        struct stat st{};
        if (file < 0 || fstat(file, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
            st.st_uid != geteuid() || (st.st_mode & 07777) != 0600 ||
            st.st_size > static_cast<off_t>(slots * sizeof(Entry))) {
            if (file >= 0)
                ::close(file);
            throw StartupError{Start::Telemetry};
        }
#endif
    }
    Registry(const Registry &) = delete;
    Registry &operator=(const Registry &) = delete;
    ~Registry() {
#ifndef _WIN32
        ::close(file);
#endif
    }
    bool lock(unsigned index, bool acquire = true) {
#ifdef _WIN32
        OVERLAPPED pos{};
        pos.Offset = 4096 + index;
        if (!acquire) {
            require(UnlockFileEx(file.get(), 0, 1, 0, &pos) != 0);
            return true;
        }
        if (LockFileEx(file.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &pos))
            return true;
        require(GetLastError() == ERROR_LOCK_VIOLATION);
#else
        struct flock range{};
        range.l_type = acquire ? F_WRLCK : F_UNLCK;
        range.l_whence = SEEK_SET;
        range.l_start = 4096 + index;
        range.l_len = 1;
        if (!fcntl(file, F_OFD_SETLK, &range))
            return true;
        require(acquire && (errno == EAGAIN || errno == EACCES));
#endif
        return false;
    }
    void data(unsigned slot, Entry &row, bool writing) {
        const auto off = (slot - 1) * sizeof(Entry);
#ifdef _WIN32
        LARGE_INTEGER pos{};
        pos.QuadPart = static_cast<LONGLONG>(off);
        require(SetFilePointerEx(file.get(), pos, nullptr, FILE_BEGIN) != 0);
        DWORD bytes = 0;
        require((writing ? WriteFile(file.get(), &row, sizeof row, &bytes, nullptr)
                         : ReadFile(file.get(), &row, sizeof row, &bytes, nullptr)) &&
                bytes == sizeof row);
#else
        auto n = writing ? pwrite(file, &row, sizeof row, static_cast<off_t>(off))
                         : pread(file, &row, sizeof row, static_cast<off_t>(off));
        require(n == static_cast<ssize_t>(sizeof row));
#endif
    }
    Totals peers(unsigned mine, unsigned &freeSlot, Id now) {
        Totals result;
        for (unsigned i = 1; i <= slots; ++i) {
            if (i == mine)
                continue;
            if (lock(i)) {
                lock(i, false);
                if (!freeSlot)
                    freeSlot = i;
            } else {
                Entry row;
                data(i, row, false);
                result.include(row, now);
            }
        }
        return result;
    }
};
struct Transaction {
    Registry &reg;
    explicit Transaction(Registry &r) : reg(r) {
        for (int n = 0; n < 50; ++n) {
            if (reg.lock(0))
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        throw StartupError{Start::Reservation};
    }
    ~Transaction() {
        try {
            reg.lock(0, false);
        } catch (...) {
        }
    }
};
} // namespace

struct Reservation::State {
    Registry reg;
    unsigned slot = 0;
    bool revoked = false;
    Entry mine;
    bool matches(Id now) {
        if (!slot || now >= mine.expiry)
            return false;
        Entry old;
        reg.data(slot, old, false);
        return old.magic == format && old.owner == mine.owner && old.birth == mine.birth &&
               old.expiry == mine.expiry && old.rss == mine.rss && old.ram == mine.ram &&
               old.gpu == mine.gpu && old.device == mine.device && old.ramCap == mine.ramCap &&
               old.gpuCap == mine.gpuCap;
    }
    Limit renew(const ModelPolicy &p, const HostUse &u, const Ledger &l) {
        Transaction guard(reg);
        const Id now = clockMs();
        if (slot && !matches(now))
            return Limit::Buffers;
        unsigned freeSlot = 0;
        auto totals = reg.peers(slot, freeSlot, now);
        if (!slot && !freeSlot)
            return Limit::Buffers;
        if (!u.rss || !u.host.ram_available)
            return Limit::Unknown;
        Entry row;
#ifdef _WIN32
        row.owner = GetCurrentProcessId();
#else
        row.owner = static_cast<Id>(getpid());
#endif
        row.birth = slot ? mine.birth : now;
        row.expiry = now + p.leaseMs;
        row.rss = *u.rss;
        Id buffers = l.buffers.model;
        add(buffers, l.buffers.context);
        add(buffers, l.buffers.compute);
        // The loader estimate excludes the endpoint's existing resident pages.
        Id requested = std::max(l.cost.reservation(), buffers);
        add(requested, l.initial.value_or(0));
        row.ram = std::max(requested, row.rss);
        row.device = l.buffers.device_total;
        row.gpu = std::max(l.deviceEstimate.value_or(0), row.device);
        row.ramCap = p.poolMiB * mib;
        row.gpuCap = p.poolVramMiB * mib;
        totals.include(row, now);
        if (totals.ramCap && totals.ram > totals.ramCap)
            return Limit::Buffers;
        if (totals.gpuCap && totals.gpu > totals.gpuCap)
            return Limit::Device;
        const auto policy = resources(p);
        const auto reserve = core::ram_reserve(u.host, policy);
        // Available memory already reflects resident allocations. Account for
        // the unmaterialized remainder of every live reservation exactly once.
        const Id pending = totals.ram - totals.rss;
        if (*u.host.ram_available <= reserve || pending > *u.host.ram_available - reserve)
            return Limit::Host;
        if (u.commitFree &&
            (*u.commitFree <= policy.reserve_ram_floor || pending > *u.commitFree - policy.reserve_ram_floor))
            return Limit::Commit;
        if (u.cgroupHigh && (!u.cgroupCurrent || *u.cgroupCurrent >= *u.cgroupHigh ||
                             pending > *u.cgroupHigh - *u.cgroupCurrent))
            return Limit::Cgroup;
        if (row.gpu) {
            core::CapSample gpu;
            gpu.vram_total = l.vramTotal;
            const auto keep = core::gpu_reserve(gpu, policy);
            const Id free = l.buffers.device ? l.buffers.free_vram : l.vramBefore.value_or(0);
            if (!gpu.vram_total || free <= keep || totals.gpu - totals.device > free - keep)
                return Limit::Device;
        }
        if (!slot) {
            require(reg.lock(freeSlot));
            slot = freeSlot;
        }
        reg.data(slot, row, true);
        mine = row;
        return Limit::None;
    }
};
Reservation::Reservation() = default;
Reservation::~Reservation() = default;
Limit Reservation::sample(const ModelPolicy &p, const HostUse &u, const Ledger &l) {
    try {
        if (!state)
            state = std::make_unique<State>();
        if (state->revoked)
            return Limit::Buffers;
        state->revoked = true;
        auto result = state->renew(p, u, l);
        state->revoked = result != Limit::None;
        return result;
    } catch (const StartupError &e) {
        return e.code == Start::Reservation ? Limit::Buffers : Limit::Unknown;
    } catch (const std::bad_alloc &) {
        throw;
    } catch (...) {
        return Limit::Unknown;
    }
}
bool Reservation::valid() noexcept {
    try {
        if (!state || state->revoked)
            return false;
        Transaction guard(state->reg);
        return state->matches(clockMs());
    } catch (...) {
        return false;
    }
}
std::string Reservation::snapshot() {
    Registry reg;
    Transaction guard(reg);
    unsigned free = 0;
    const auto t = reg.peers(0, free, clockMs());
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{\"contract\":\"nanshe.pool/1\",\"slots\":" << slots << ",\"active\":" << t.count
        << ",\"expired\":" << t.expired << ",\"rss_sample_bytes\":" << t.rss
        << ",\"ram_reserved_bytes\":" << t.ram
        << ",\"device_buffer_bytes\":" << (t.gpu ? std::to_string(t.device) : "null")
        << ",\"device_reserved_bytes\":" << t.gpu << ",\"ram_cap_bytes\":" << t.ramCap
        << ",\"device_cap_bytes\":" << t.gpuCap << "}";
    return out.str();
}
} // namespace interop
