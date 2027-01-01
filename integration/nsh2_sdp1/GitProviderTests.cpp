// Fake transport, real registry, validation and projection. Never linked into the service.
#include "GitProvider.h"
#include <extensions/ExtensionApi.h>
#include <iostream>
#include <stdexcept>
namespace {
enum class Mode { Good, Held, Fail, Oversize, Stop, Subject, ChangedHead, BadNames, Malformed };
Mode mode=Mode::Good;
bool stopped=false;
int opened=0,closed=0;
const std::string oid(40,'a');
void check(bool ok) { if(!ok) throw std::runtime_error("provider contract failed"); }
}
namespace interop {
bool gitStop() { return stopped; }
namespace git_provider {
struct Fixture final : Session {
    unsigned resolves=0;
    ~Fixture() override { ++closed; }
    bool read(const std::filesystem::path& root,const std::vector<std::string>& a,
              Budget b,std::string& out,int& code) override {
        check(b.live() && b.deadline<=Clock::now()+std::chrono::seconds(2));
        code=0;
        if(a.back()=="--show-toplevel") out=root.string()+"\n";
        else if(a.back()=="--is-shallow-repository") out="false\n";
        else if(a[0]=="symbolic-ref") out="refs/heads/main\n";
        else if(a[0]=="rev-parse") {
            if(a[1]=="--verify") ++resolves;
            out=(mode==Mode::ChangedHead && resolves>1 ? std::string(40,'b') : oid)+"\n";
        }
        else if(a[0]=="status") out=mode==Mode::Malformed?"broken\n":"## main\n";
        else if(a[0]=="diff-tree") out=mode==Mode::BadNames ? "malformed\n" :
            "A\tcode.cpp\nR100\tserver.pem\tvisible.cpp\nA\tsecrets.yaml\n";
        else if(a[0]=="log") out=oid+"\taaaaaaa\tPRIVATE\n";
        else if(a[0]=="show") {
            check(a.back()==oid);
            out="diff --git a/code.cpp b/code.cpp\n+++ b/code.cpp\n@@ -0 +1 @@\n+int Found(){return PRIVATE;}\n";
            if(mode==Mode::Stop) stopped=true;
            if(mode==Mode::Fail) code=7;
            if(mode==Mode::Oversize) out.resize(maxBytes+1,'x');
        } else return false;
        return true;
    }
};
bool available() noexcept { return mode!=Mode::Held; }
std::unique_ptr<Session> openSession(){ ++opened; return std::make_unique<Fixture>(); }
}
}
int main(int argc,char** argv) {
    using namespace nanshe::extensions;
    check(argc==2);
    ExtensionRequest req;
    req.id=kGitWorkspace;
    req.state_dir=argv[1];
    req.args["root"]=std::filesystem::canonical(argv[1]).string();
    int count=0;
    for(auto& e:list_extensions(req.state_dir)) count+=e.id==req.id;
    check(count==1);
    check(set_extension_enabled(req.state_dir,req.id,true).ok);
    for(auto m:{Mode::Good,Mode::Fail,Mode::Oversize,Mode::Stop,Mode::Subject,Mode::ChangedHead,Mode::BadNames,Mode::Malformed,Mode::Held,Mode::Good}) {
        mode=m;
        stopped=false;
        req.op=m==Mode::Subject?"log":"show";
        int prior=opened;
        auto r=invoke_extension(req);
        check(closed==opened && (r.payload+r.detail).find("PRIVATE")==std::string::npos);
        if(m==Mode::Good) {
            check(r.ok && r.payload.find("Found")!=std::string::npos);
            check(r.payload.find("SOURCE git_workspace op=show head="+oid+"\nSCOPE COMMIT id="+oid+"\n")!=std::string::npos);
            check(r.payload.find("server.pem")==std::string::npos && r.payload.find("secrets.yaml")==std::string::npos);
            check(r.payload.find("R100\tREDACTED\tvisible.cpp")!=std::string::npos && r.payload.size()<=6144);
        }
        else check(!r.ok);
        if(m==Mode::Held) check(prior==opened);
    }
    check(set_extension_enabled(req.state_dir,req.id,false).ok);
    int prior=opened;
    check(!invoke_extension(req).ok && opened==prior);
    std::cout<<"PASS one registration, projection, identity, malformed, failure, cap, Stop, retirement, held, recovery and disabled\n";
}
