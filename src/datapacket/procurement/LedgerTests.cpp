#include "Ledger.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#include "../../../integration/nsh2_sdp1/WinSecurity.h"
#else
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
using namespace ap1;
namespace fs = std::filesystem;

void checkAt(bool good,int line) {
    if (!good) throw std::runtime_error("assertion at " + std::to_string(line));
}
#define require(expr) checkAt(expr, __LINE__)
template<class F> void refuse(F f, const char* code="JOURNAL") {
    try { f(); } catch(const Error& e) {
        if (e.reason!=code) throw std::runtime_error(e.reason+" expected "+code);
        return;
    }
    throw std::runtime_error("unexpected success");
}

struct Store {
    fs::path path;
    Store() {
#ifdef _WIN32
        path=fs::temp_directory_path()/("ap1-"+std::to_string(GetCurrentProcessId())+"-"+
                                      std::to_string(GetTickCount64()));
        interop::win::Security owner(false);
        require(CreateDirectoryW(path.c_str(),owner.attributes())!=0);
#else
        char temp[]="/tmp/nanshe-ap1-XXXXXX";
        require(mkdtemp(temp)!=nullptr);
        path=temp;
#endif
    }
    std::string name() const { return path.u8string(); }
    fs::path file(const char* extension) const {
        return path/(std::string(".ap1-c-01")+std::string(30,'0')+extension);
    }
    ~Store() {
        std::error_code ec;
        fs::remove_all(path,ec);
    }
};

Binding binding() {
    Binding b;
    b.epoch[0]=10;
    b.conversation=hash("conversation");
    b.previousJournalPin=hash(Bytes{});
    b.message[0]=20;
    b.correlation=42;
    b.order[0]=1;
    b.questionBytes=5;
    b.questionHash=hash("hello");
    b.profileHash=hash("profile");
    return b;
}
const D manifest=hash("order");

Report cancelled(const D& head) {
    Report r;
    r.binding=binding();
    r.manifest=manifest;
    r.eventHead=head;
    r.issuer=1;
    r.phase=5;
    Row row;
    row.id[0]=3;
    row.outcome=6;
    row.reason="CANCEL";
    r.rows.push_back(row);
    return r;
}

void custody() {
    Store store;
    auto b=binding();
    auto dir=store.name();
    Journal::maintain(dir);
    Journal core(dir,b,manifest,1), sender(dir,b,manifest,0);
    require(core.head()==D{});
    auto first=core.add("Freeze");
    require(first!=D{} && sender.add("Freeze")!=first);
    refuse([&] { Journal duplicate(dir,b,manifest,1); },"REPLAY");
    auto alias=b;
    alias.order[0]=2;
    refuse([&] { Journal replay(dir,alias,manifest,1); },"REPLAY");
    alias.message[0]=42;
    Journal fresh(dir,alias,manifest,1);
    fresh.add("Freeze");
    core.add("Consent");
    core.add("Attempt","OK",U{3});
    core.add("Segment","OK",U{3},9,hash("temporary"));
    core.add("Cancelled","CANCEL");
    core.add("NoCommit","CANCEL");
    core.add("Terminal","CANCEL");
    auto head=core.add("Purge","CANCEL");
    refuse([&] { core.seal(encode(cancelled(first))); });
    require(!Journal::recover(dir,b,manifest,1));
    // A well-formed ACR1 assertion without a local scan record cannot
    // become historical clearance, even on a cancelled order.
    auto naked=cancelled(head);
    auto& row=naked.rows.front();
    row.policy=scanPolicy;
    row.acquired=row.quarantine=1;
    row.attempts=1;
    row.bytes=9;
    row.hash=hash("temporary");
    row.observedMime="text/plain";
    row.scanner="fixture";
    row.scannerVersion="test+1";
    row.verdict=row.scanner_executed=row.malware_clearance=1;
    row.decision=2;
    const auto assertion=encode(naked);
    refuse([&]{ core.seal(assertion); });
    auto terminal=encode(cancelled(head));
    core.seal(terminal);
    refuse([&] { core.add("Ack"); });
    refuse([&] { core.seal(terminal); });
    auto recovered=Journal::recover(dir,b,manifest,1);
    require(recovered && terminal==encode(*recovered));
    require(!Journal::recover(dir,b,manifest,0));
    require(!Journal::recover(dir,b,hash("other manifest"),1));
    b.conversation=hash("different conversation");
    require(!Journal::recover(dir,b,manifest,1));
    Journal::maintain(dir);
}

void corrupted() {
    for (int kind=0;kind<5;++kind) {
        Store store;
        auto dir=store.name();
        Journal writer(dir,binding(),manifest,1);
        writer.add("Freeze");
        writer.add("Cancelled","CANCEL");
        writer.seal(encode(cancelled(writer.add("Terminal","CANCEL"))));
        require(Journal::recover(dir,binding(),manifest,1).has_value());
        auto log=store.file(".jev"), pin=store.file(".pin");
        switch (kind) {
        case 0: // durable prefix plus torn next frame
            std::ofstream(log,std::ios::app|std::ios::binary).write("xx",2);
            break;
        case 1: // lost bytes inside the last acknowledged frame
            fs::resize_file(log,fs::file_size(log)-1);
            break;
        case 2: // chain damage
            std::fstream(log,std::ios::in|std::ios::out|std::ios::binary).seekp(4).put('X');
            break;
        case 3: // bad high-water mark
            std::fstream(pin,std::ios::in|std::ios::out|std::ios::binary).seekp(6).put('X');
            break;
        case 4: // interrupted replacement
            std::ofstream(store.file(".tmp"),std::ios::binary).put('X');
            break;
        }
        auto original=fs::file_size(log);
        require(!Journal::recover(dir,binding(),manifest,1));
        refuse([&] {Journal::maintain(dir);});
        require(fs::file_size(log)==original);
        if (!kind) require(fs::file_size(store.file(".end"))==2);
    }
}

void scanEvidence() {
    Store store;
    const auto dir=store.name();
    const auto b=binding();
    const Bytes proof(2048,42);
    const auto target=hash("temporary");
    {
        Journal j(dir,b,manifest,1);
        j.add("Freeze");
        refuse([&]{ j.recordScan(U{},proof); });
        refuse([&]{ j.recordScan(U{3},{}); });
        refuse([&]{ j.recordScan(U{3},Bytes(2049)); });
        refuse([&]{ j.add("Scan","OK",U{3},9,target,hash(proof)); });
        auto r=cancelled(D{});
        for (std::uint8_t id=3;id<11;++id) {
            const U item{id};
            if (id>3) {
                auto row=r.rows.front();
                row.id=item;
                r.rows.push_back(row);
            }
            auto metadata=proof;
            metadata.back()=id;
            const auto detail=j.recordScan(item,metadata);
            require(detail==hash(metadata));
            Journal::maintain(dir); // another actor may start during this window
            require(!Journal::scanRecord(dir,b,manifest,1,item));
            refuse([&]{ j.add("Scan","OK",U{99},9,target,detail); });
            refuse([&]{ j.add("Scan","OK",item,9,target,hash("wrong")); });
            refuse([&]{ j.add("Terminal"); });
            j.add("Scan","OK",item,9,target,detail);
            refuse([&]{ j.recordScan(item,metadata); },"REPLAY");
        }
        refuse([&]{ j.recordScan(U{11},proof); });
        r.eventHead=j.add("Terminal","CANCEL");
        j.seal(encode(r));
    }
    Journal::maintain(dir);
    require(Journal::recover(dir,b,manifest,1).has_value());
    for (std::uint8_t id=3;id<11;++id) {
        auto metadata=proof;
        metadata.back()=id;
        require(Journal::scanRecord(dir,b,manifest,1,U{id})==metadata);
    }
    require(!Journal::scanRecord(dir,b,manifest,0,U{3}));
    require(!Journal::scanRecord(dir,b,manifest,1,U{2}));
    require(!Journal::scanRecord(dir,b,hash("stale"),1,U{3}));
    auto stale=b;
    ++stale.epoch[0];
    require(!Journal::scanRecord(dir,stale,manifest,1,U{3}));
    fs::last_write_time(store.file(".jev"),fs::file_time_type::clock::now()-std::chrono::hours(24*8));
    require(!Journal::scanRecord(dir,b,manifest,1,U{3}));
    Journal::maintain(dir);
    require(!fs::exists(store.file(".scn")));
}

void damagedEvidence() {
    for (int fault=0;fault<6;++fault) {
        Store store;
        const auto dir=store.name();
        const auto b=binding();
        const auto side=store.file(".scn");
        {
            Journal j(dir,b,manifest,1);
            j.add("Freeze");
            const auto detail=j.recordScan(U{3},Bytes(64,42));
            if (fault==5) {
                // Crash between evidence flush and event publication.
                require(!Journal::recover(dir,b,manifest,1));
            } else {
                j.add("Scan","OK",U{3},9,hash("temporary"),detail);
                j.seal(encode(cancelled(j.add("Terminal","CANCEL"))));
                require(Journal::scanRecord(dir,b,manifest,1,U{3}).has_value());
            }
        }
        switch (fault) {
        case 0: fs::remove(side); break;
        case 1: fs::resize_file(side,fs::file_size(side)-1); break;
        case 2: std::fstream(side,std::ios::binary|std::ios::in|std::ios::out).seekp(0).put('X'); break;
        case 3: std::fstream(side,std::ios::binary|std::ios::in|std::ios::out).seekp(20).put('X'); break;
        case 4: {
            std::ofstream out(side,std::ios::binary|std::ios::app);
            out.write("\x04",1);
            out.write(std::string(15,'\0').data(),15);
            out.write("\x01\0\0\0X",5); // extra well-formed but unlinked frame
            break;
        }
        }
        require(!Journal::scanRecord(dir,b,manifest,1,U{3}));
        require(!Journal::recover(dir,b,manifest,1));
        if (fault==5) {
            Journal::maintain(dir);
            refuse([&]{ Journal dupe(dir,b,manifest,1); },"REPLAY");
        } else refuse([&]{ Journal::maintain(dir); });
    }
}

void reservations() {
    Store store;
    const auto dir=store.name();
    auto b=binding();
    Journal first(dir,b,manifest,1);
    for (std::uint8_t id=2;id<=16;++id) {
        b.order[0]=id;
        b.message[0]=id;
        Journal next(dir,b,manifest,1);
        next.add("Freeze");
    }
    b.order[0]=b.message[0]=17;
    refuse([&] { Journal excess(dir,b,manifest,1); });
    // A refused new acquisition must never consume terminal room.
    first.add("Freeze");
    first.add("Cancelled","CANCEL");
    first.seal(encode(cancelled(first.add("Terminal","CANCEL"))));
    require(Journal::recover(dir,binding(),manifest,1).has_value());
}

void expiration() {
    Store store;
    auto dir=store.name();
    Journal writer(dir,binding(),manifest,1);
    writer.add("Freeze");
    auto log=store.file(".jev");
    fs::last_write_time(log,fs::file_time_type::clock::now()-std::chrono::hours(24*8));
    require(!Journal::recover(dir,binding(),manifest,1));
    Journal::maintain(dir);
    require(!fs::exists(log) && !fs::exists(store.file(".pin")));
    refuse([&] {writer.add("Consent");});
}

#ifndef _WIN32
void permissions() {
    Store store;
    auto dir=store.name();
    require(!chmod(dir.c_str(),0755));
    refuse([&] {Journal j(dir,binding(),manifest,1);});
    require(!chmod(dir.c_str(),0700));
    fs::create_directory_symlink(store.path,store.path/"alias");
    refuse([&] {Journal j(dir+"/alias",binding(),manifest,1);});
    Journal j(dir,binding(),manifest,1);
    fs::create_hard_link(store.file(".jev"),store.path/"extra");
    refuse([&] {j.add("Freeze");});
}

void interruptions() {
    // Exit without any destructors after each durable transition including
    // receipt, Ack, Commit and the final atomic publication. Only a complete
    // projection may be recovered. The caller must still check history.
    const char* steps[]={"Freeze","Consent","Attempt","Obtained","Verified","Quarantined","Scan","Decision",
                         "Received","Admitted","Transported","Plan","Evaluate","Included","Output","Ack",
                         "Commit","Terminal","Purge"};
    constexpr std::size_t count=sizeof(steps)/sizeof(steps[0]);
    for (std::size_t stop=0;stop<=count+1;++stop) {
        Store store;
        const auto dir=store.name();
        const auto child=fork();
        require(child>=0);
        if (!child) {
            try {
                Journal journal(dir,binding(),manifest,1);
                for (std::size_t i=0;i<count;++i) {
                    if (stop==i) _exit(0);
                    journal.add(steps[i]);
                }
                if (stop==count) _exit(0);
                Report r;
                r.binding=binding();
                r.manifest=manifest;
                r.eventHead=journal.head();
                r.issuer=1;
                r.phase=5;
                Row row;
                row.id[0]=3;
                row.acquired=row.decision=row.outcome=1;
                row.attempts=1;
                row.transport=row.quarantine=2;
                row.hash=row.representation=hash("yes");
                row.bytes=row.includedBytes=3;
                row.observedMime="text/plain";
                r.rows.push_back(row);
                journal.seal(encode(r));
                _exit(0);
            } catch (const std::exception& e) { std::cerr << e.what() << std::endl; _exit(1); }
        }
        int status=0;
        require(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
        Journal::maintain(dir);
        const auto result=Journal::recover(dir,binding(),manifest,1);
        require(bool(result)==(stop==count+1));
        refuse([&] {Journal j(dir,binding(),manifest,1);},"REPLAY");
    }
}

void diskFull() {
    Store store;
    const auto dir=store.name();
    const auto child=fork();
    require(child>=0);
    if (!child) {
        try {
            Journal journal(dir,binding(),manifest,1);
            journal.add("Freeze");
            const auto cap=fs::file_size(store.file(".jev"))+2;
            struct rlimit limit{cap,cap};
            require(signal(SIGXFSZ,SIG_IGN)!=SIG_ERR && !setrlimit(RLIMIT_FSIZE,&limit));
            refuse([&] { journal.add("Consent"); });
            refuse([&] { journal.add("Consent"); });
            _exit(0);
        } catch (const std::exception& e) { std::cerr << e.what() << std::endl; _exit(1); }
    }
    int status=0;
    require(waitpid(child,&status,0)==child && WIFEXITED(status) && WEXITSTATUS(status)==0);
    require(!Journal::recover(dir,binding(),manifest,1));
    require(fs::file_size(store.file(".end"))==2);
}
#endif
} // namespace

int main() {
    try {
        custody();
        corrupted();
        scanEvidence();
        damagedEvidence();
        expiration();
        reservations();
#ifndef _WIN32
        permissions();
        interruptions();
        diskFull();
#endif
        std::cout << "T09 verified journal chain, bounded scan evidence, replay refusal, terminal readback, expiry and damage isolation\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "T09 " << e.what() << '\n';
        return 1;
    }
}
