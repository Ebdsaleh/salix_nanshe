#include "Ledger.h"
#include <algorithm>
#include <chrono>
#include <map>
#include <thread>
#ifdef _WIN32
#include "../../../integration/nsh2_sdp1/WinSecurity.h"
#include <filesystem>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ap1 {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t maxEvents = 2048, maxOrder = 2 * 1024 * 1024, maxProfile = 16 * maxOrder;
constexpr std::size_t maxEvent = 1024, maxPin = 16384, terminalRoom = 8 * maxEvent;
constexpr std::size_t maxScans = 8, maxEvidence = 2048;
constexpr std::size_t maxSide = maxScans * (16 + 4 + maxEvidence);
constexpr std::size_t overhead = 2 * maxPin + maxEvent + terminalRoom; // pin, replacement and torn suffix
constexpr auto retention = std::chrono::hours(24 * 7);

void check(bool ok) {
    if (!ok)
        throw Error("JOURNAL");
}

std::string stem(const U& order, std::uint8_t actor) {
    check(order != U{} && actor <= 1);
    std::string out = actor ? ".ap1-c-" : ".ap1-s-";
    constexpr char digits[] = "0123456789abcdef";
    for (auto b : order) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

bool owned(const std::string& name) {
    if (name.size() != 43 || (name.compare(0,7,".ap1-c-") && name.compare(0,7,".ap1-s-")) ||
        name.find_first_not_of("0123456789abcdef",7) != 39)
        return false;
    const auto ext = name.substr(39);
    return ext == ".jev" || ext == ".pin" || ext == ".tmp" || ext == ".end" || ext == ".scn";
}

struct Info {
    std::size_t size;
    bool expired;
};

enum class Open { Lock, Read, Create, Append, Remove };
#ifdef _WIN32
using File = interop::win::Handle;
using Security = interop::win::Security;
void validate(HANDLE h, bool directory, bool accountOnly) {
    BY_HANDLE_FILE_INFORMATION info{};
    check(GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
          !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
          bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory &&
          (directory || info.nNumberOfLinks == 1));
    if (accountOnly)
        Security(false).verify(h);
}
#else
struct File {
    int fd = -1;
    explicit File(int f = -1) : fd(f) {}
    ~File() { if (fd >= 0) ::close(fd); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&& other) noexcept { std::swap(fd, other.fd); }
    File& operator=(File&& other) noexcept { std::swap(fd, other.fd); return *this; }
    explicit operator bool() const { return fd >= 0; }
};
#endif

// Pins every path component without following links. Only generated ASCII
// basenames cross this boundary. This lock is independent of the turn lock.
class Root {
#ifdef _WIN32
    std::wstring directory;
    std::vector<File> pinned;
    std::wstring path(const std::string& name) const {
        return directory + std::wstring(name.begin(),name.end());
    }
#else
    File dir;
#endif
    File lock;
public:
    explicit Root(const std::string& root) {
        check(!root.empty() && root.find('\0') == std::string::npos);
#ifdef _WIN32
        const auto p = std::filesystem::u8path(root).wstring();
        check(p.size()>3 && p.size()<=210 && p.substr(1,2)==L":\\" &&
              p.find_first_of(L":/*?\"<>|",2)==p.npos && GetDriveTypeW(p.substr(0,3).c_str())==DRIVE_FIXED);
        directory = L"\\\\?\\" + p + L"\\";
        for (std::size_t i = 3;;) {
            auto next = p.find(L'\\',i);
            auto part = p.substr(i,next-i);
            check(!part.empty() && part.back()!=L'.' && part.back()!=L' ');
            auto prefix = L"\\\\?\\" + p.substr(0,next);
            pinned.emplace_back(CreateFileW(prefix.c_str(), FILE_TRAVERSE | FILE_READ_ATTRIBUTES |
                (next==p.npos ? READ_CONTROL : 0), FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            check(bool(pinned.back()));
            validate(pinned.back().get(), true, next==p.npos);
            if (next==p.npos) break;
            i=next+1;
        }
#else
        constexpr int flags = O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW;
        dir = File(::open(root.front()=='/' ? "/" : ".",flags));
        check(bool(dir));
        for (std::size_t i = 0; i < root.size();) {
            const auto next = root.find('/',i);
            const auto part = root.substr(i,next-i);
            check(part != "..");
            if (!part.empty() && part != ".") {
                dir = File(openat(dir.fd, part.c_str(), flags));
                check(bool(dir));
            }
            if (next == root.npos) break;
            i = next + 1;
        }
        struct stat st{};
        check(!fstat(dir.fd,&st) && st.st_uid==geteuid() && !(st.st_mode & 0077));
#endif
        const auto limit = Clock::now() + std::chrono::milliseconds(500);
        for (;;) {
            lock = openFile(".ap1.lock",Open::Lock);
            if (lock) break;
            check(Clock::now()<limit);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    File openFile(const std::string& name, Open mode) const {
#ifdef _WIN32
        Security sec(false);
        const auto access = GENERIC_READ | (mode==Open::Remove ? DELETE :
            mode==Open::Read ? 0 : GENERIC_WRITE);
        File f(CreateFileW(path(name).c_str(), access, 0, sec.attributes(),
            mode==Open::Lock ? OPEN_ALWAYS : mode==Open::Create ? CREATE_NEW : OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_WRITE_THROUGH, nullptr));
        if (!f) {
            const auto err = GetLastError();
            if ((mode==Open::Read && err==ERROR_FILE_NOT_FOUND) ||
                (mode==Open::Lock && err==ERROR_SHARING_VIOLATION)) return File();
            throw Error("JOURNAL");
        }
        validate(f.get(),false,true);
#else
        const int extra = mode==Open::Lock ? O_CREAT | O_RDWR :
            mode==Open::Create ? O_CREAT | O_EXCL | O_RDWR : mode==Open::Append ? O_APPEND | O_RDWR : O_RDONLY;
        File f(openat(dir.fd,name.c_str(),O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK | extra,0600));
        if (!f && mode==Open::Read && errno==ENOENT) return File();
        struct stat st{};
        check(f && !fstat(f.fd,&st) && S_ISREG(st.st_mode) && st.st_nlink==1 &&
              st.st_uid==geteuid() && !(st.st_mode & 0077));
        if (mode==Open::Lock && flock(f.fd,LOCK_EX | LOCK_NB)) {
            check(errno==EWOULDBLOCK);
            return File();
        }
#endif
        return f;
    }
    Info info(const File& f) const {
#ifdef _WIN32
        LARGE_INTEGER size{};
        FILETIME stamp{}, now{};
        GetSystemTimeAsFileTime(&now);
        check(GetFileSizeEx(f.get(), &size) && size.QuadPart>=0 &&
              size.QuadPart<=static_cast<LONGLONG>(maxOrder) && GetFileTime(f.get(),nullptr,nullptr,&stamp));
        auto ticks = [](FILETIME v){return (std::uint64_t(v.dwHighDateTime)<<32) | v.dwLowDateTime;};
        const auto age = std::chrono::duration_cast<std::chrono::seconds>(retention).count();
        return {static_cast<std::size_t>(size.QuadPart), ticks(now)>=ticks(stamp) &&
                ticks(now)-ticks(stamp)>=static_cast<std::uint64_t>(age)*10000000};
#else
        struct stat st{};
        check(!fstat(f.fd,&st) && st.st_size>=0 && static_cast<std::uint64_t>(st.st_size)<=maxOrder);
        return {static_cast<std::size_t>(st.st_size),
                std::chrono::system_clock::now()-std::chrono::system_clock::from_time_t(st.st_mtime)>=retention};
#endif
    }
    Bytes read(const std::string& name, bool optionalSide=false) const {
        File f = openFile(name,Open::Read);
        if (optionalSide && !f) return {};
        check(bool(f));
        const auto size=info(f).size;
        if (optionalSide) check(size && size<=maxSide);
        Bytes out(size);
        if (!out.empty()) {
#ifdef _WIN32
            DWORD n=0;
            check(ReadFile(f.get(),out.data(),static_cast<DWORD>(out.size()),&n,nullptr) && n==out.size());
#else
            check(::read(f.fd,out.data(),out.size()) == static_cast<ssize_t>(out.size()));
#endif
        }
        return out;
    }
    void write(const std::string& name, const Bytes& data, bool append=false) const {
        File f = openFile(name, append ? Open::Append : Open::Create);
#ifdef _WIN32
        DWORD n=0;
        check(SetFilePointerEx(f.get(), LARGE_INTEGER{}, nullptr, FILE_END) &&
              (data.empty() || (WriteFile(f.get(),data.data(),static_cast<DWORD>(data.size()),&n,nullptr) &&
              n==data.size())) && FlushFileBuffers(f.get()));
#else
        check((data.empty() || ::write(f.fd,data.data(),data.size())==static_cast<ssize_t>(data.size())) &&
              !fsync(f.fd) && !fsync(dir.fd));
#endif
    }
    void publish(const std::string& key, const Bytes& pin) const {
        const auto tmp=key+".tmp", dest=key+".pin";
        check(pin.size()<=maxPin);
        write(tmp,pin);
        check(read(tmp)==pin);
#ifdef _WIN32
        check(MoveFileExW(path(tmp).c_str(),path(dest).c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)!=0);
#else
        check(!renameat(dir.fd,tmp.c_str(),dir.fd,dest.c_str()) && !fsync(dir.fd));
#endif
        check(read(dest)==pin);
    }
    void erase(const std::string& name) const {
        File f=openFile(name,Open::Remove);
#ifdef _WIN32
        FILE_DISPOSITION_INFO disposition{TRUE};
        check(SetFileInformationByHandle(f.get(),FileDispositionInfo,&disposition,sizeof disposition)!=0);
#else
        check(!unlinkat(dir.fd,name.c_str(),0) && !fsync(dir.fd));
#endif
    }
    std::map<std::string,Info> files() const {
        std::map<std::string,Info> entries;
        std::size_t visited = 0;
        auto add=[&](const std::string& name) {
            check(++visited<=8192);
            if (owned(name)) entries.emplace(name,info(openFile(name,Open::Read)));
        };
#ifdef _WIN32
        WIN32_FIND_DATAW data{};
        struct Search {
            HANDLE h;
            ~Search() { if (h!=INVALID_HANDLE_VALUE) FindClose(h); }
        } list{FindFirstFileW(path(".ap1-*").c_str(),&data)};
        if (list.h==INVALID_HANDLE_VALUE) {
            check(GetLastError()==ERROR_FILE_NOT_FOUND);
            return entries;
        }
        do {
            auto s=std::wstring(data.cFileName);
            check(s.find_first_not_of(L".-abcdefghijklmnopqrstuvwxyz0123456789")==s.npos);
            std::string ascii;
            for (auto ch:s) ascii.push_back(static_cast<char>(ch));
            add(ascii);
        } while (FindNextFileW(list.h,&data));
        check(GetLastError()==ERROR_NO_MORE_FILES);
#else
        struct DirCloser { void operator()(DIR* p) const { closedir(p); } };
        std::unique_ptr<DIR,DirCloser> list(fdopendir(openat(dir.fd,".",O_RDONLY | O_DIRECTORY | O_CLOEXEC)));
        check(bool(list));
        for (;;) {
            errno=0;
            auto entry = readdir(list.get());
            if (!entry) { check(!errno); break; }
            add(entry->d_name);
        }
#endif
        return entries;
    }
};

void put(Bytes& out, std::size_t n) {
    check(n<=UINT32_MAX);
    for (unsigned i=0; i<4; ++i) {
        out.push_back(static_cast<std::uint8_t>(n));
        n >>= 8;
    }
}
std::size_t get(const Bytes& bytes, std::size_t& offset) {
    check(offset<=bytes.size() && bytes.size()-offset>=4);
    std::size_t n=0;
    for (unsigned i=0;i<4;++i) n |= std::size_t(bytes[offset++])<<(8*i);
    return n;
}
template<class T> void append(Bytes& bytes, const T& value) {
    bytes.insert(bytes.end(), value.begin(), value.end());
}
Bytes take(const Bytes& b, std::size_t& offset, std::size_t n) {
    check(offset<=b.size() && n<=b.size()-offset);
    offset+=n;
    return {b.data()+offset-n,b.data()+offset};
}
D digestAt(const Bytes& b, std::size_t& offset) {
    D d{};
    const auto part=take(b,offset,d.size());
    std::copy(part.begin(),part.end(),d.begin());
    return d;
}

// Local .scn sidecar in Scan event order. Each opaque metadata frame is
// bound to an actor/order by the journal's item and SHA-256 detail fields.
using Scans = std::map<U,Bytes>;
void readScan(const Bytes& side, std::size_t& pos, Scans& result, const Event* event) {
    U item{};
    const auto raw=take(side,pos,item.size());
    std::copy(raw.begin(),raw.end(),item.begin());
    const auto size=get(side,pos);
    check(item!=U{} && size && size<=maxEvidence && result.size()<maxScans);
    auto bytes=take(side,pos,size);
    if (event) check(event->item==item && event->detail==hash(bytes));
    check(result.emplace(item,std::move(bytes)).second);
}

// Local-only, atomically replaced high-water mark. Never a peer receipt.
// JPN1 | len(B) | B | manifest | actor | count | log bytes | head | [ACR1] | SHA256.
struct Pin {
    Binding binding;
    D manifest{};
    std::uint8_t actor=0;
    std::size_t count=0, length=0;
    D head{};
    Bytes report{};
    std::optional<D> consent{}; // derived only from the authenticated event sequence
    Scans scans{}; // derived only from linked Scan events, never in JPN1
    Bytes pack() const {
        Bytes bytes{'J','P','N','1'};
        const auto b=encode(binding);
        put(bytes,b.size());
        append(bytes,b);
        append(bytes,manifest);
        bytes.push_back(actor);
        put(bytes,count);
        put(bytes,length);
        append(bytes,head);
        append(bytes,report);
        append(bytes,hash(bytes));
        return bytes;
    }
    static Pin unpack(const Bytes& b) {
        check(b.size()<=maxPin);
        std::size_t i=0;
        check(take(b,i,4)==Bytes({'J','P','N','1'}));
        Pin p;
        const auto n=get(b,i);
        p.binding=decodeBinding(take(b,i,n));
        p.manifest=digestAt(b,i);
        check(p.manifest!=D{} && i<b.size());
        p.actor=b[i++];
        p.count=get(b,i);
        p.length=get(b,i);
        p.head=digestAt(b,i);
        check(p.count<=maxEvents && p.length<=maxOrder && b.size()-i>=32);
        p.report=take(b,i,b.size()-i-32);
        check(p.pack()==b);
        return p;
    }
    Report terminal(const std::string& last) const {
        check(last=="Terminal" || last=="Purge");
        auto r=decodeReport(report);
        check(r.phase==5 && r.issuer==actor && r.binding==binding && r.manifest==manifest &&
              r.eventHead==head && !r.rows.empty());
        std::size_t matched=0;
        for (const auto& row:r.rows) {
            check(row.outcome!=0);
            if (row.policy==scanPolicy && row.malware_clearance) check(scans.count(row.id)==1);
            matched+=scans.count(row.id);
        }
        check(matched==scans.size());
        return r;
    }
};

// Never truncate a damaged journal. A torn final frame beyond a persisted
// pin is isolated for reconciliation, while the original file stays intact.
Pin verify(const Root& root, const std::string& key) try {
    auto pin=Pin::unpack(root.read(key+".pin"));
    check(stem(pin.binding.order,pin.actor)==key);
    const auto log=root.read(key+".jev");
    const auto side=root.read(key+".scn",true);
    check(log.size()<=maxOrder-overhead-side.size());
    std::size_t consumed=0;
    D prior{};
    std::uint64_t elapsed=0;
    std::size_t i=0;
    std::string last;
    for (std::size_t seq=1;seq<=pin.count;++seq) {
        const auto n=get(log,i);
        check(n<=maxEvent-36);
        const auto body=take(log,i,n);
        const auto e=decodeEvent(body);
        check(e.binding==pin.binding && e.manifest==pin.manifest && e.actor==pin.actor &&
              e.seq==seq && e.prev==prior && e.elapsedMs>=elapsed);
        prior=hash(body);
        check(digestAt(log,i)==prior);
        elapsed=e.elapsedMs;
        if (e.event=="Consent" && e.digest) {
            check(!pin.consent);
            pin.consent=e.digest;
        }
        if (e.event=="Scan" && e.detail) readScan(side,consumed,pin.scans,&e);
        last=e.event;
    }
    if (consumed!=side.size()) {
        // A different writer may be between the evidence flush and the
        // linking event. This actor remains unresolved and unrecoverable.
        check(pin.report.empty() && last!="Terminal" && last!="Purge");
        readScan(side,consumed,pin.scans,nullptr);
        check(consumed==side.size());
    }
    check(i==pin.length && prior==pin.head);
    if (log.size()>i && log.size()-i<=maxEvent && !root.openFile(key+".end",Open::Read)) {
        const auto tail=take(log,i,log.size()-i);
        root.write(key+".end",tail);
        check(root.read(key+".end")==tail);
    }
    check(log.size()==pin.length && !root.openFile(key+".end",Open::Read) &&
          !root.openFile(key+".tmp",Open::Read));
    if (!pin.report.empty()) pin.terminal(last);
    return pin;
} catch (const Error&) {
    throw Error("JOURNAL"); // Damaged storage is not a protocol refusal.
}

// Every live order is charged for both copies of its largest possible
// projection plus failure/terminal frames before starting acquisition.
void inventory(const Root& root, bool sweep, const Pin* incoming, std::size_t extra) {
    auto files=root.files();
    if (sweep) {
        // Remove sidecars before the journal so an interrupted purge cannot
        // leave an apparent terminal receipt without its log.
        for (const auto& [name,info]:files) {
            if (name.substr(39)==".jev") continue;
            auto it=files.find(name.substr(0,39)+".jev");
            if (it==files.end() ? info.expired : it->second.expired) root.erase(name);
        }
        for (const auto& [name,info]:files)
            if (name.substr(39)==".jev" && info.expired) root.erase(name);
        files=root.files();
    }
    std::size_t used=0;
    for (const auto& [name,info]:files) {
        const auto key=name.substr(0,39);
        if (name.substr(39)!=".jev") {
            const auto limit=name.substr(39)==".scn" ? maxSide : name.substr(39)==".end" ? maxEvent : maxPin;
            check(files.count(key+".jev")!=0 && info.size<=limit);
            continue;
        }
        const auto side=files.find(key+".scn");
        const auto sideBytes=side==files.end() ? 0 : side->second.size;
        check(sideBytes<=maxSide && info.size<=maxOrder-overhead-sideBytes);
        std::size_t charge=info.size+overhead+sideBytes;
        if (sweep) {
            if (incoming && key==stem(incoming->binding.order,incoming->actor)) throw Error("REPLAY");
            const auto prior=verify(root,key);
            if (incoming && incoming->actor==prior.actor && incoming->binding.message==prior.binding.message)
                throw Error("REPLAY");
            // Reserve a full order for every unsettled actor, even while
            // another process is appending. Never admit against its room.
            if (prior.report.empty()) charge=maxOrder;
        }
        check(charge<=maxProfile-used);
        used+=charge;
    }
    check((incoming ? maxOrder : extra)<=maxProfile-used);
}
} // namespace

struct Journal::State {
    std::string directory, key;
    Pin pin;
    Clock::time_point start=Clock::now();
    Bytes log, side;
    std::optional<U> pending;
    std::string last;
    bool failed=false;
    void current(const Root& root) const {
        check(!failed && pin.report.empty() && root.read(key+".pin")==pin.pack() &&
              root.read(key+".jev")==log && root.read(key+".scn",true)==side &&
              !root.openFile(key+".tmp",Open::Read) &&
              !root.openFile(key+".end",Open::Read));
    }
};

Journal::Journal(const std::string& directory,const Binding& b,const D& manifest,std::uint8_t actor)
    :state_(std::make_unique<State>()) {
    auto& s=*state_;
    s.key=stem(b.order,actor);
    s.directory=directory;
    s.pin=Pin{b,manifest,actor};
    check(manifest!=D{});
    auto pin=s.pin.pack();
    Root root(directory);
    inventory(root,true,&s.pin,0);
    root.write(s.key+".jev",{});
    root.publish(s.key,pin);
    s.current(root);
}

Journal::~Journal()=default;

void Journal::maintain(const std::string& directory) {
    inventory(Root(directory),true,nullptr,0);
}

bool Journal::matches(const Binding& binding, const D& manifest, std::uint8_t actor) const {
    const auto& pin=state_->pin;
    return pin.binding==binding && pin.manifest==manifest && pin.actor==actor && pin.report.empty();
}

D Journal::head() const {
    check(!state_->failed);
    return state_->pin.head;
}

D Journal::recordScan(const U& item, const Bytes& evidence) {
    auto& s=*state_;
    check(!s.pending && s.last!="Terminal" && s.last!="Purge" && s.pin.count<maxEvents-8);
    check(item!=U{} && !evidence.empty() && evidence.size()<=maxEvidence);
    if (s.pin.scans.count(item)) throw Error("REPLAY");
    check(s.pin.scans.size()<maxScans);
    Bytes frame;
    append(frame,item);
    put(frame,evidence.size());
    append(frame,evidence);
    const auto digest=hash(evidence);
    check(frame.size()+maxEvent+terminalRoom<=maxOrder-overhead-s.side.size()-s.log.size());
    Root root(s.directory);
    s.current(root);
    inventory(root,false,nullptr,frame.size()+maxEvent);
    s.failed=true;
    root.write(s.key+".scn",frame,!s.side.empty());
    append(s.side,frame);
    check(root.read(s.key+".scn",true)==s.side);
    s.pin.scans.emplace(item,evidence);
    s.pending=item;
    s.failed=false;
    return digest;
}

D Journal::add(const std::string& event,const std::string& reason,std::optional<U> item,
               std::optional<std::uint64_t> bytes,std::optional<D> digest,std::optional<D> detail) {
    auto& s=*state_;
    auto& p=s.pin;
    check(s.last!="Purge" && (s.last!="Terminal" || event=="Purge"));
    if (s.pending || (event=="Scan" && detail))
        check(s.pending && event=="Scan" && s.pending==item && detail==hash(p.scans.at(*s.pending)));
    const bool closing=event=="Terminal" || event=="Purge" || event=="Unknown" || event=="Refused" ||
        event=="Cancelled" || event=="Error" || event=="Timeout" || event=="Disconnect" || event=="NoCommit";
    check(p.count<(closing ? maxEvents : maxEvents-8));
    Event e;
    e.binding=p.binding;
    e.manifest=p.manifest;
    e.actor=p.actor;
    e.seq=p.count+1;
    e.prev=p.head;
    e.elapsedMs=static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-s.start).count());
    e.item=item;
    e.attempt=item ? 1 : 0;
    e.event=event;
    e.reason=reason;
    e.observedBytes=bytes;
    e.digest=digest;
    e.detail=detail;
    const auto body=encode(e);
    const auto next=hash(body);
    Bytes frame;
    put(frame,body.size());
    append(frame,body);
    append(frame,next);
    const auto room=maxOrder-overhead-s.log.size()-s.side.size();
    check(frame.size()<=maxEvent && frame.size()<=room);
    if (!closing) check(frame.size()+terminalRoom<=room);
    Root root(s.directory);
    s.current(root);
    inventory(root,false,nullptr,frame.size());
    if (event=="Consent" && digest) {
        // Compare and append under the same private profile lock. A fresh
        // order/message pair cannot renew authority from a spent grant.
        for (const auto& entry : root.files()) {
            if (entry.first.substr(39)!=".jev") continue;
            const auto prior=verify(root,entry.first.substr(0,39));
            if (prior.actor==p.actor && prior.consent==digest) throw Error("REPLAY");
        }
    }
    // From the first mutating IO until verified publication, any failure
    // permanently poisons this writer. No append retry on ambiguous IO.
    s.failed=true;
    root.write(s.key+".jev",frame,true);
    append(s.log,frame);
    check(root.read(s.key+".jev")==s.log);
    ++p.count;
    p.length=s.log.size();
    p.head=next;
    s.last=event;
    root.publish(s.key,p.pack());
    s.pending.reset();
    s.failed=false;
    return next;
}

void Journal::seal(const Bytes& report) {
    auto& s=*state_;
    Root root(s.directory);
    s.current(root);
    check(!report.empty() && report.size()<maxPin);
    Pin next=s.pin;
    next.report=report;
    next.terminal(s.last);
    s.failed=true;
    root.publish(s.key,next.pack());
    check(verify(root,s.key).report==report);
    s.pin=std::move(next);
    s.failed=false;
}

static std::optional<Pin> terminalPin(const std::string& directory,const Binding& binding,
                                     const D& manifest,std::uint8_t actor) {
    try {
        Root root(directory);
        const auto key=stem(binding.order,actor);
        auto f=root.openFile(key+".jev",Open::Read);
        if (!f || root.info(f).expired) return {};
        f=File();
        const auto p=verify(root,key);
        if (p.binding!=binding || p.manifest!=manifest || p.actor!=actor || p.report.empty()) return {};
        return p;
    } catch (const std::exception&) {
        return {}; // Unknown. Never recover a terminal outcome from a partial prefix.
    }
}

std::optional<Report> Journal::recover(const std::string& directory,const Binding& binding,
                                       const D& manifest,std::uint8_t actor) {
    auto pin=terminalPin(directory,binding,manifest,actor);
    if (!pin) return {};
    return decodeReport(pin->report);
}

std::optional<Bytes> Journal::scanRecord(const std::string& directory,const Binding& binding,
                                         const D& manifest,std::uint8_t actor,const U& item) {
    auto pin=terminalPin(directory,binding,manifest,actor);
    if (!pin) return {};
    auto it=pin->scans.find(item);
    if (it==pin->scans.end()) return {};
    return std::move(it->second);
}
} // namespace ap1
