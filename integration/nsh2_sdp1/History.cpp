#include "History.h"
#include <core/GenerationTurn.h>
#include <algorithm>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace interop {
#ifndef _WIN32
Fd::~Fd() {
    if (value >= 0)
        ::close(value);
}
#endif
namespace {
// CTX v1 encodes the mode as exactly one byte, never a truthy integer.
constexpr std::uint8_t modeByte(bool scripted) noexcept {
    return scripted ? std::uint8_t{1} : std::uint8_t{0};
}
constexpr std::size_t maxFile = snapshotBytes;
// Binary SDP1 envelope and CTX1 header. Per row: id, Ack, Final and two counted text packets.
constexpr std::size_t headerBytes = 88 + 38, rowBytes = 8 + 1 + 80 + 2 * (4 + textOverhead);
static_assert(headerBytes + rowBytes + maxPrompt + maxBody <= maxFile);
constexpr char mime[] = "application/octet-stream";
std::string hex(const dp::Digest &d) {
    const char alphabet[] = "0123456789abcdef";
    std::string s;
    for (auto x : d) {
        s += alphabet[x >> 4];
        s += alphabet[x & 15];
    }
    return s;
}
Bytes take(const Bytes &b, std::size_t &at, std::size_t n) {
    require(at <= b.size() && n <= b.size() - at);
    at += n;
    return {b.begin() + (at - n), b.begin() + at};
}
void append(Bytes &b, const Bytes &a) { b.insert(b.end(), a.begin(), a.end()); }
} // namespace
void History::validate(const Pair &r) const {
    const Bytes &f = r.final;
    // Only an acknowledged Completed tuple from this stateless backend can be replayed.
    require(r.id && r.ack >= 1 && r.ack <= 9 && literal(r.user) && literal(r.answer) &&
            r.user.size() <= maxPrompt && r.answer.size() <= maxBody && f.size() == 80 && f[0] == 1 &&
            (f[1] == 1 || f[1] == 2) && (f[2] == 1 || f[2] == 3) &&
            (scripted ? f[3] == 4 : (f[3] >= 1 && f[3] <= 3)) && readLE(f, 16, 4) > 0 &&
            readLE(f, 16, 4) <= readLE(f, 12, 4) && readLE(f, 12, 4) <= readLE(f, 8, 4) &&
            readLE(f, 24, 4) == r.answer.size() && readLE(f, 32, 4) == 0 && readLE(f, 36, 4) <= 1 &&
            (r.ack > 1 || !(f[36] & 1)) && readLE(f, 40, 8) != 0);
    require(!admitPrompt(packet(r.id, r.user), r.id, maxPrompt).diagnostic);
    const auto digest = dp::sha256(Bytes(r.answer.begin(), r.answer.end()));
    require(std::equal(digest.begin(), digest.end(), f.begin() + 48));
}
History::History(const std::string &directory, const std::string &conversation, const std::string &expected,
                 bool fixture)
#ifdef _WIN32
    : dir(directory),
#else
    : dir(::open(directory.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW)),
#endif
      key(conversation), name(key + ".sdp"), scripted(fixture) {
    require(key.size() == 32 && key.find_first_not_of("0123456789abcdef") == std::string::npos &&
            key != std::string(32, '0'));
#ifndef _WIN32
    struct stat st{};
    require(dir.value >= 0 && !fstat(dir.value, &st) && st.st_uid == geteuid() && !(st.st_mode & 0077) &&
            !flock(dir.value, LOCK_EX | LOCK_NB));
#endif
    baseline = current();
    if (baseline.empty()) {
        if (expected != "new") {
            require(expected.size() == 71 && expected.substr(0, 7) == "supply:");
            pending = expected.substr(7);
        }
    } else {
        restore(baseline, expected);
    }
    // Only the pinned canonical snapshot can seed history. A prior writer
    // may have died at any point before replacement, even after flushing.
#ifdef _WIN32
    dir.discardPending(name);
#else
    const auto stage = name + ".pending";
    if (!fstatat(dir.value, stage.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
        require(S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid() &&
                (st.st_mode & 07777) == 0600 && st.st_size <= static_cast<off_t>(maxFile));
        require(!unlinkat(dir.value, stage.c_str(), 0) && !fsync(dir.value));
    } else {
        require(errno == ENOENT);
    }
#endif
}
Bytes History::current() const {
#ifdef _WIN32
    return dir.load(name);
#else
    Fd file(openat(dir.value, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    if (file.value < 0) {
        require(errno == ENOENT);
        return {};
    }
    struct stat st{};
    require(!fstat(file.value, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid() &&
            !(st.st_mode & 0077) && st.st_size > 0 && st.st_size <= static_cast<off_t>(maxFile));
    Bytes bytes(static_cast<std::size_t>(st.st_size));
    require(::read(file.value, bytes.data(), bytes.size()) == st.st_size);
    return bytes;
#endif
}
void History::receive(const Frame &f, Id id) {
    dp::Packet p;
    require(supplied() && f.type == Context && f.request == 1 && f.sequence == 1 &&
            dp::decode_packet(f.payload, p) && p.kind == dp::PacketKind::PassiveBinary && p.mime == mime &&
            p.correlation_id == id && p.payload.size() <= maxFile);
    restore(p.payload, pending);
    pending.clear();
}
void History::restore(const Bytes &bytes, const std::string &expected) {
    dp::Packet p;
    require(expected == hex(dp::sha256(bytes)) && dp::decode_packet(bytes, p) &&
            p.kind == dp::PacketKind::PassiveBinary && p.mime == mime);
    const auto &b = p.payload;
    std::size_t at = 0;
    require(take(b, at, 4) == Bytes({'C', 'T', 'X', 1}) && take(b, at, 32) == Bytes(key.begin(), key.end()) &&
            take(b, at, 1)[0] == modeByte(scripted));
    const auto count = take(b, at, 1)[0];
    require(count && count <= 4);
    for (unsigned i = 0; i < count; ++i) {
        Pair r{};
        r.id = readLE(b, at, 8);
        at += 8;
        r.ack = take(b, at, 1)[0];
        r.final = take(b, at, 80);
        for (auto &row : rows)
            require(row.id != r.id);
        auto field = [&](unsigned limit) {
            auto n = readLE(b, at, 4);
            at += 4;
            require(n <= limit + textOverhead);
            return text(take(b, at, n), r.id, limit);
        };
        r.user = field(maxPrompt);
        r.answer = field(maxBody);
        validate(r);
        rows.push_back(std::move(r));
    }
    require(at == b.size() && rows.back().id == p.correlation_id);
}
core::ConversationHistory History::context() const {
    require(!supplied());
    // Preserve legacy replay for short questions, including its existing total budget.
    const bool extended = std::any_of(rows.begin(), rows.end(), [](const Pair &r) {
        return r.user.size() > legacyPrompt;
    });
    using Limits = core::ConversationHistory::Limits;
    core::ConversationHistory c(extended ? Limits{4, maxPrompt, 4 * (maxPrompt + 1024)} : Limits{});
    for (const auto &r : rows) {
        bool excerpt = false;
        auto answer = core::replay_projection(r.answer, false, 1024, excerpt);
        require(c.append_user(r.user) && c.append_assistant(answer));
    }
    return c;
}
void History::nextTurn() {
    require(!supplied() && (!attempted || published) && current() == baseline);
    attempted = published = false;
}
void History::commit(Id id, const std::string &user, const std::string &answer, const Bytes &final,
                     unsigned ack, const std::function<bool()> &authorize, Id deadline) {
    require(!attempted && !supplied());
    attempted = true; // A failed write or rename cannot be retried using this acknowledgement.
    auto original = rows;
    try {
        publish(id, user, answer, final, ack, authorize, deadline);
    } catch (...) {
        rows.swap(original);
        throw;
    }
}
void History::publish(Id id, const std::string &user, const std::string &answer, const Bytes &final,
                      unsigned ack, const std::function<bool()> &authorize, Id deadline) {
    for (const auto &r : rows)
        require(r.id != id);
    rows.push_back({id, user, answer, final, ack});
    validate(rows.back());
    // Keep the maximal newest suffix of whole acknowledged pairs. Never clip text.
    std::size_t room = maxFile - headerBytes, keep = 0;
    for (auto i = rows.rbegin(); i != rows.rend() && keep < 4; ++i) {
        const auto cost = rowBytes + i->user.size() + i->answer.size();
        if (cost > room) break;
        room -= cost;
        ++keep;
    }
    require(keep != 0);
    while (rows.size() > keep) rows.pop_front();
    (void)context();
    dp::Packet p;
    p.kind = dp::PacketKind::PassiveBinary;
    p.correlation_id = id;
    p.mime = mime;
    auto &b = p.payload;
    b = {'C', 'T', 'X', 1};
    b.insert(b.end(), key.begin(), key.end());
    put(b, modeByte(scripted), 1);
    put(b, rows.size(), 1);
    for (const auto &r : rows) {
        put(b, r.id, 8);
        put(b, r.ack, 1);
        append(b, r.final);
        for (const auto *field : {&r.user, &r.answer}) {
            auto encoded = packet(r.id, *field);
            put(b, encoded.size(), 4);
            append(b, encoded);
        }
    }
    p.content_sha256 = dp::sha256(b);
    Bytes bytes;
    require(dp::encode_packet(p, bytes) && bytes.size() <= maxFile);
    // Recheck the exact prior bytes under the writer lock before spending
    // the receipt. An unexpected replacement is never silently overwritten.
    const auto timely = [&] { return p1::deadline_open(core::SteadyMonoClock{}.now_ms(), deadline); };
    const auto permit = [&] {
        return current() == baseline && authorize() && current() == baseline && timely();
    };
#ifdef _WIN32
    dir.publish(name, id, bytes, permit);
#else
    const auto tmp = name + ".pending";
    Fd file(openat(dir.value, tmp.c_str(), O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC | O_RDWR, 0600));
    require(file.value >= 0);
    try {
        require(::write(file.value, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()) &&
                !fsync(file.value));
        Bytes check(bytes.size());
        const auto intact = [&] {
            struct stat held{}, named{};
            return !fstat(file.value, &held) && held.st_nlink == 1 &&
                   held.st_size == static_cast<off_t>(bytes.size()) &&
                   pread(file.value, check.data(), check.size(), 0) == held.st_size && check == bytes &&
                   !fstatat(dir.value, tmp.c_str(), &named, AT_SYMLINK_NOFOLLOW) &&
                   held.st_dev == named.st_dev && held.st_ino == named.st_ino;
        };
        // Authorization may block. Recheck both content and name binding
        // afterwards, while retaining the writer lock and open staging fd.
        require(intact() && permit() && intact() && timely());
        require(!renameat(dir.value, tmp.c_str(), dir.value, name.c_str()));
    } catch (...) {
        struct stat held{}, named{};
        if (!fstat(file.value, &held) && !fstatat(dir.value, tmp.c_str(), &named, AT_SYMLINK_NOFOLLOW) &&
            held.st_dev == named.st_dev && held.st_ino == named.st_ino)
            unlinkat(dir.value, tmp.c_str(), 0);
        throw;
    }
    // After rename, a failure means uncertain durability. Never roll back
    // over another state or return a positive receipt in that case.
    require(!fsync(dir.value) && current() == bytes);
#endif
    baseline.swap(bytes);
    published = true;
}
} // namespace interop
