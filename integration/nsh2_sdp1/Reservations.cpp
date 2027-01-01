#include "Reservations.h"
#include <core/GenerationTurn.h>
#include <algorithm>
#include <chrono>
#include <array>
#include <cstring>
#include <locale>
#include <optional>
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
std::uint32_t pciKey(const char *id) noexcept {
    // Accept only canonical dddd:bb:dd.f or its zero-extended CUDA domain.
    if (!id)
        return 0;
    const auto n = std::strlen(id);
    if (n == 16 && std::strncmp(id, "0000", 4) == 0)
        id += 4;
    else if (n != 12)
        return 0;
    if (id[4] != ':' || id[7] != ':' || id[10] != '.')
        return 0;
    std::uint32_t fields[4]{};
    unsigned index = 0;
    for (unsigned i = 0; i < 12; ++i) {
        if (i == 4 || i == 7 || i == 10) {
            ++index;
            continue;
        }
        const char c = id[i];
        unsigned digit;
        if (c >= '0' && c <= '9')
            digit = c - '0';
        else if (c >= 'a' && c <= 'f')
            digit = 10 + c - 'a';
        else if (c >= 'A' && c <= 'F')
            digit = 10 + c - 'A';
        else
            return 0;
        fields[index] = fields[index] * 16 + digit;
    }
    if (fields[2] > 31 || fields[3] > 7)
        return 0;
    return 1u + ((fields[0] << 16) | (fields[1] << 8) | (fields[2] << 3) | fields[3]);
}
namespace {
constexpr unsigned slots = 16;
constexpr Id format = 0x314c4f4f5048534eULL;
constexpr Id mib = Id{1} << 20;
Id clockMs() {
    return core::SteadyMonoClock{}.now_ms();
}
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
    void include(const Entry &r, Id now, std::uint32_t key = 0) {
        require(r.magic == format && r.owner && r.birth && r.expiry >= r.birth && r.ram >= r.rss && r.ram &&
                r.gpu >= r.device);
        ++count;
        if (now >= r.expiry)
            ++expired;
        add(ram, r.ram);
        add(rss, r.rss);
        cap(ramCap, r.ramCap);
        // B10 wrote a 32-bit PID. Its high half is zero (unknown). Old readers
        // still charge all GPUs together, and all versions charge all host RAM.
        const auto peer = static_cast<std::uint32_t>(r.owner >> 32);
        if (!key || !peer || peer == key) {
            add(gpu, r.gpu);
            add(device, r.device);
            cap(gpuCap, r.gpuCap);
        }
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
    explicit Registry(bool queue = false) {
#ifdef _WIN32
        wchar_t base[MAX_PATH]{};
        require(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, base) == S_OK);
        std::wstring path(base);
        require(path.size() > 3 && path.substr(1, 2) == L":\\" &&
                GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED);
        win::Security sec(false);
        file = win::Handle(CreateFileW(
            (path + (queue ? L"\\SalixNanshe-waiters-v1.bin" : L"\\SalixNanshe-reservations-v1.bin")).c_str(),
            GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, sec.attributes(), OPEN_ALWAYS,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION info{};
        require(bool(file) && GetFileType(file.get()) == FILE_TYPE_DISK &&
                GetFileInformationByHandle(file.get(), &info) &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
                info.nNumberOfLinks == 1 && !info.nFileSizeHigh &&
                info.nFileSizeLow <= slots * sizeof(Entry));
        sec.verify(file.get());
#else
        const auto name = (queue ? "/tmp/.salix-nanshe-waiters-v1-" : "/tmp/.salix-nanshe-reservations-v1-") +
                          std::to_string(geteuid());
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
    template <class Row> void data(unsigned slot, Row &row, bool writing) {
        const auto off = (slot - 1) * sizeof(Row);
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
    Totals peers(unsigned mine, unsigned &freeSlot, Id now, std::uint32_t key = 0) {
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
                result.include(row, now, key);
            }
        }
        return result;
    }
};
struct Transaction {
    Registry &reg;
    explicit Transaction(Registry &r, const Startup *startup = nullptr, Id until = UINT64_MAX) : reg(r) {
        for (int n = 0; n < 50; ++n) {
            // Do not spend the whole 100 ms contention window after a
            // controller has cancelled or its absolute load deadline expired.
            if (startup)
                startup->check();
            if (clockMs() >= until)
                break;
            // Check again in the caller, after the guard is fully constructed.
            if (reg.lock(0))
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (startup)
            startup->check();
        throw StartupError{Start::Reservation};
    }
    ~Transaction() {
        try {
            reg.lock(0, false);
        } catch (...) {
        }
    }
};
// Queue records never grant memory. The active registry's transaction lock
// serializes both files. A queued child retains only its own waiter lock
// between polls, so a blocked load never prevents renewals or retirement.
struct Ticket {
    Id tag = 0x315449415748534eULL, number = 0, since = 0, until = 0;
};
struct Line {
    unsigned depth = 0, expired = 0, free = 0, first = 0;
    Id last = 0, oldest = UINT64_MAX;
};
struct Queue {
    Registry file{true};
    unsigned slot = 0;
    Ticket mine;
    Line inspect(Id now) {
        Line line;
        std::array<Id, slots> seen{};
        for (unsigned i = 1; i <= slots; ++i) {
            if (i != slot && file.lock(i)) {
                file.lock(i, false);
                if (!line.free)
                    line.free = i;
                continue;
            }
            Ticket t;
            file.data(i, t, false);
            require(t.tag == mine.tag && t.number && t.number < UINT64_MAX && t.since <= now &&
                    t.until > t.since && t.until - t.since <= 5000);
            if (i == slot)
                require(t.number == mine.number && t.since == mine.since && t.until == mine.until);
            if (now >= t.until) {
                ++line.expired;
                continue;
            }
            for (unsigned k = 0; k < line.depth; ++k)
                require(t.number != seen[k]);
            seen[line.depth++] = t.number;
            if (t.number < line.oldest) {
                line.first = i;
                line.oldest = t.number;
            }
            line.last = std::max(line.last, t.number);
        }
        return line;
    }
    bool enqueue(const Line &line, Id now, Id until) {
        if (!line.free || line.last >= UINT64_MAX - 1 || now >= until)
            return false;
        require(file.lock(line.free));
        slot = line.free;
        mine.number = line.last + 1;
        mine.since = now;
        mine.until = until;
        file.data(slot, mine, true);
        return true;
    }
    // Register before probing the backend. A slow first device probe must not
    // let fast followers acquire its place. Never sleep or probe under lock.
    bool awaitHead(Registry &active, const Startup &startup, Id until) {
        for (;;) {
            startup.check();
            {
                Transaction guard(active, &startup, until);
                startup.check();
                const auto now = clockMs();
                if (now >= until)
                    return false;
                const auto line = inspect(now);
                if (!slot && !enqueue(line, now, until))
                    return false;
                if (!line.first || line.first == slot)
                    return true;
            }
            const auto now = clockMs();
            if (now < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min<Id>(5, until - now)));
        }
    }
    void leave() {
        if (slot)
            file.lock(slot, false);
        slot = 0;
    }
};

// Tighten only before any weights are loaded. The original planner verified
// the larger cost. Shrinking whole KV blocks never expands its grant.
Id remaining(Id available, Id charged) {
    return available > charged ? available - charged : 0;
}
void adapt(Ledger &l, const ModelPolicy &p, const Totals &others, const HostUse &u) {
    Id ceiling = others.ramCap;
    cap(ceiling, p.poolMiB * mib);
    if (!l.initial || !l.context)
        return;
    // A queued plan can outlive the memory sample used by choose(). Only
    // subtract unmaterialized debt from fresh OS headroom, not resident RSS.
    const auto policy = resources(p);
    Id room = remaining(*u.host.ram_available, core::ram_reserve(u.host, policy));
    if (u.commitFree)
        room = std::min(room, remaining(*u.commitFree, policy.reserve_ram_floor));
    if (u.cgroupHigh)
        room = std::min(room, remaining(*u.cgroupHigh, u.cgroupCurrent.value_or(*u.cgroupHigh)));
    Id left = remaining(room, others.ram - others.rss);
    if (ceiling)
        left = std::min(left, remaining(remaining(ceiling, others.ram), *l.initial));
    const Id perToken = l.cost.kv / l.context;
    require(perToken && perToken * l.context == l.cost.kv);
    if (left < l.cost.reservation() || (others.count && left - l.cost.reservation() < 48 * mib)) {
        l.warning = true;
        l.context = std::min(l.context, 1024u);
        l.cost.kv = perToken * l.context;
        while (l.context > 256 && l.cost.reservation() > left) {
            l.context -= 256;
            l.cost.kv = perToken * l.context;
        }
        l.reduced = l.context < l.requested;
        l.tokens = l.tokenLimit(p.tokens);
    }
}
} // namespace

struct Reservation::State {
    // A fork inherits the open file description, never authority to use it.
    // Check before locking: unlocking a shared OFD could unlock the parent.
    static Id process() noexcept {
#ifdef _WIN32
        return GetCurrentProcessId();
#else
        return static_cast<Id>(getpid());
#endif
    }
    const Id creator = process();
    bool local() const noexcept { return creator == process(); }
    Registry reg;
    unsigned slot = 0;
    bool revoked = false;
    Entry mine;
    bool matches(Id now, bool checkTime = true) {
        if (!slot || (checkTime && now >= mine.expiry))
            return false;
        Entry old;
        reg.data(slot, old, false);
        return old.magic == format && old.owner == mine.owner && old.birth == mine.birth &&
               old.expiry == mine.expiry && old.rss == mine.rss && old.ram == mine.ram &&
               old.gpu == mine.gpu && old.device == mine.device && old.ramCap == mine.ramCap &&
               old.gpuCap == mine.gpuCap;
    }
    void charge(Id resident, Id device, Id ramCharge, Id gpuCharge) {
        mine.ram = std::max(mine.ram, ramCharge);
        mine.gpu = std::max(mine.gpu, gpuCharge);
        mine.rss = resident;
        mine.device = device;
        reg.data(slot, mine, true);
    }
    // Caller holds the transaction. A failed renewal cannot publish a
    // successful lease or hide a measured overrun while the model unwinds.
    Limit reconcile(const ModelPolicy &p, const HostUse &u, Ledger &l, Id now,
                    const DeviceSample *device = nullptr) {
        if (slot && !matches(now))
            return Limit::Buffers;
        unsigned freeSlot = 0;
        if (slot && (mine.owner >> 32) != l.deviceKey)
            return Limit::Device;
        auto totals = reg.peers(slot, freeSlot, now, l.deviceKey);
        if (!slot && !freeSlot)
            return Limit::Buffers;
        if (!u.rss || !u.host.ram_available)
            return Limit::Unknown;
        if (!slot && l.context)
            adapt(l, p, totals, u);
        // Shrink the pre-load KV plan against the selected PCI bucket, even
        // when RAM is plentiful. Never migrate a layer to another backend.
        if (!slot && device && l.context && l.cost.layers) {
            Id ceiling = totals.gpuCap;
            cap(ceiling, Id(p.poolVramMiB) * mib);
            if (device->total && device->available <= device->total) {
                core::CapSample gpu;
                gpu.vram_total = device->total;
                const auto keep = core::gpu_reserve(gpu, resources(p));
                Id room = remaining(remaining(device->available, keep), totals.gpu - totals.device);
                if (ceiling)
                    room = std::min(room, remaining(ceiling, totals.gpu));
                if (p.vramMiB)
                    room = std::min(room, Id(p.vramMiB) * mib);
                const Id stride = l.cost.kv / l.context;
                require(stride && stride * l.context == l.cost.kv);
                while (l.context > 256 && l.projectedDevice(p) > room) {
                    l.context -= 256;
                    l.cost.kv = stride * l.context;
                    l.warning = l.reduced = true;
                    l.tokens = l.tokenLimit(p.tokens);
                }
                // A peer may retire during this ticket's remaining wait.
                // Keep the original plan intact for the next fresh probe.
                if (l.projectedDevice(p) > room)
                    return Limit::Device;
            }
        }
        if (device && !l.deviceRoom(p, device->available, device->total, true))
            return Limit::Device;
        Entry row;
        row.owner = creator;
        row.owner |= Id(l.deviceKey) << 32;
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
        if (slot && (row.ram > mine.ram || row.gpu > mine.gpu)) {
            // Keep at least the measured high charge even if the new request
            // must be withdrawn. Do not extend the old deadline on refusal.
            charge(row.rss, row.device, row.ram, row.gpu);
        }
        totals.include(row, now);
        if (totals.count > 1 && totals.ramCap &&
            (totals.ram >= totals.ramCap || totals.ramCap - totals.ram < 48 * mib))
            l.warning = true;
        if (totals.ramCap && totals.ram > totals.ramCap)
            return Limit::Buffers;
        if (row.gpu && totals.gpuCap && totals.gpu > totals.gpuCap)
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
            const Id free =
                l.buffers.device ? l.buffers.free_vram : l.vramLow.value_or(l.vramBefore.value_or(0));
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
void Reservation::acquire(const ModelPolicy &p, const Startup &startup, Ledger &l,
                          const std::function<DeviceSample()> &probe) {
    require(!state && !retired);
    p.validate(false);
    const Id until = std::min(startup.deadline, clockMs() + p.poolWaitMs);
    Limit why = Limit::Buffers;
    startup.check();
    // No peer retirement can fix an intrinsically impossible host limit.
    // Reject it before it can occupy the head of the admission queue.
    if (p.poolMiB && l.initial && l.context) {
        auto minimum = l.cost;
        minimum.kv = minimum.kv / l.context * 256;
        const Id capBytes = p.poolMiB * mib;
        if (*l.initial >= capBytes || minimum.reservation() > capBytes - *l.initial) {
            l.blocked(Limit::Buffers);
            throw StartupError{Start::Reservation};
        }
    }
    Id deviceLimit = Id(p.poolVramMiB) * mib;
    cap(deviceLimit, Id(p.vramMiB) * mib);
    if (deviceLimit && l.context && l.cost.layers) {
        auto minimum = l;
        minimum.cost.kv = l.cost.kv / l.context * 256;
        if (minimum.projectedDevice(p) > deviceLimit) {
            l.blocked(Limit::Device);
            throw StartupError{Start::DeviceBudget};
        }
    }
    try {
        state = std::make_unique<State>();
        state->revoked = true;
        Queue queue;
        std::optional<std::uint32_t> selected;
        for (;;) {
            startup.check();
            // Don't enter an already-expired transaction. Preserve the last
            // measured veto instead of replacing it with a lock timeout.
            if (queue.slot && clockMs() >= until)
                break;
            if (p.poolWaitMs && !queue.awaitHead(state->reg, startup, until))
                break;
            DeviceSample device;
            if (p.gpuLayers) {
                device = probe();
                startup.check();
                if (selected && *selected != device.key) {
                    why = Limit::Device;
                    break;
                }
                selected = device.key;
                if (p.poolVramMiB && p.poolVramMiB * mib <= Footprint::scratch) {
                    why = Limit::Device;
                    break;
                }
            }
            const auto usage = observe(clockMs());
            startup.check();
            {
                Transaction guard(state->reg, &startup, queue.slot ? until : UINT64_MAX);
                startup.check();
                const Id now = clockMs();
                if (queue.slot && now >= until)
                    break;
                const auto line = queue.inspect(now);
                if (!line.first || line.first == queue.slot) {
                    auto trial = l;
                    trial.deviceKey = device.key;
                    if (trial.update(p, usage, now)) {
                        why = trial.limit;
                        if (!queue.slot || (why != Limit::Host && why != Limit::Commit &&
                                            why != Limit::Cgroup)) {
                            l = trial;
                            break;
                        }
                    } else {
                        why = state->reconcile(p, usage, trial, now, p.gpuLayers ? &device : nullptr);
                    }
                    if (why == Limit::None) {
                        // A grant can race an external startup stop or deadline.
                        // Never enter model allocation with a cancelled grant.
                        startup.check();
                        const auto granted = clockMs();
                        if ((queue.slot && granted >= until) || granted >= state->mine.expiry) {
                            why = Limit::Buffers;
                            break;
                        }
                        queue.leave();
                        l = trial;
                        state->revoked = false;
                        return;
                    }
                    if (why == Limit::Unknown || trial.limit == Limit::Device) {
                        l = trial;
                        break;
                    }
                }
                if (!queue.slot)
                    break;
            }
            const auto now = clockMs();
            if (now < until)
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min<Id>(10, until - now)));
        }
    } catch (const StartupError &error) {
        if (error.code == Start::Reservation && clockMs() >= until &&
            (why == Limit::Host || why == Limit::Commit || why == Limit::Cgroup)) {
            state.reset();
            startup.check();
            l.blocked(why);
            throw StartupError{Start::Pressure};
        }
        // A cancelled or expired startup must release any newly acquired
        // kernel slot before the caller handles the refusal. The model has
        // not begun loading, so no resident weights need quarantine.
        state.reset();
        throw;
    } catch (const std::bad_alloc &) {
        state.reset();
        throw;
    } catch (...) {
        why = Limit::Unknown;
    }
    // Failed acquisition owns no weights. Release its handle immediately,
    // rather than retaining a revoked slot until the endpoint unwinds.
    state.reset();
    startup.check();
    l.blocked(why);
    throw StartupError{why == Limit::Device    ? Start::DeviceBudget
                       : why == Limit::Unknown ? Start::Telemetry
                       : why == Limit::Buffers ? Start::Reservation
                                               : Start::Pressure};
}
Limit Reservation::sample(const ModelPolicy &p, const HostUse &u, Ledger &l) {
    try {
        if (retired)
            return Limit::Buffers;
        if (!state)
            state = std::make_unique<State>();
        if (!state->local() || state->revoked)
            return Limit::Buffers;
        state->revoked = true;
        Transaction guard(state->reg);
        if (!state->slot && Queue{}.inspect(clockMs()).first)
            return Limit::Buffers;
        auto result = state->reconcile(p, u, l, clockMs());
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
void Reservation::withdraw(const HostUse &usage, const Buffers &buffers) noexcept {
    if (!state || !state->local() || !state->slot)
        return;
    state->revoked = true;
    try {
        Transaction guard(state->reg);
        // Never revive a lease or release a slot just because the time elapsed.
        if (!state->matches(clockMs(), false))
            return;
        const auto resident = usage.rss.value_or(state->mine.rss);
        const auto gpu = buffers.device ? buffers.device_total : state->mine.device;
        state->charge(resident, gpu, resident, gpu);
    } catch (...) {
        // Keep the original lock through teardown, with no receipt authority.
    }
}
bool Reservation::valid() noexcept {
    try {
        if (!state || !state->local() || state->revoked)
            return false;
        Transaction guard(state->reg);
        return state->matches(clockMs());
    } catch (...) {
        return false;
    }
}
bool Reservation::acknowledge(Id ticket) noexcept {
    // Exactly one sequential worker owns this lease until final shutdown.
    if (!ticket || ticket <= acknowledged || !valid())
        return false;
    acknowledged = ticket;
    return true;
}
Id Reservation::retireForReceipt(Id turn) noexcept {
    // The single connection owner has joined the worker and destroyed its model.
    // No successor can renew or revoke this turn by reusing its old slot.
    if (turn && valid()) {
        receiptTurn = turn;
        receiptOwner = state->creator;
        receiptExpiry = state->mine.expiry;
        retired = true;
        state.reset();
    } else {
        retire();
    }
    return receiptExpiry;
}
bool Reservation::consumeReceipt(Id turn) noexcept {
    if (state)
        state->revoked = true; // A premature receipt fails closed without releasing a live charge.
    const bool ok = retired && turn && turn == receiptTurn && receiptOwner == State::process() &&
                    clockMs() < receiptExpiry;
    receiptTurn = receiptOwner = receiptExpiry = 0;
    return ok;
}
void Reservation::retire() noexcept {
    receiptTurn = receiptOwner = receiptExpiry = 0;
    retired = true;
    state.reset(); // Close our own handle. Never clear a row by PID or slot number.
}
bool Reservation::waiting() {
    Registry reg;
    Queue queue;
    Transaction guard(reg);
    return queue.inspect(clockMs()).depth != 0;
}
std::string Reservation::contention() {
    Registry reg;
    Queue queue;
    Transaction guard(reg);
    const auto line = queue.inspect(clockMs());
    return "{\"contract\":\"nanshe.contention/1\",\"capacity\":" + std::to_string(slots) +
           ",\"waiting\":" + std::to_string(line.depth) +
           ",\"expired_waiters\":" + std::to_string(line.expired) + "}";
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
