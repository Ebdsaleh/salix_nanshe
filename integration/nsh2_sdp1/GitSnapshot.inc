// Included inside the generated Linux registry. Never let Git discover the
// workspace's own config, hooks, linked worktrees, alternates or object helpers.
struct GitSnapshot {
    using Time = std::chrono::steady_clock;
    const Time::time_point deadline = Time::now()+std::chrono::seconds(6);
    fs::path root, dir;
    bool failed=false;
    unsigned entries=0;
    std::size_t left=128u<<20;
    struct File {
        int fd;
        ~File(){if(fd>=0) close(fd);}
    };
    ~GitSnapshot(){ std::error_code ec; if(!dir.empty()) fs::remove_all(dir,ec); }
    bool live() const {return !interop::gitStop() && Time::now()<deadline;}
    bool copy(int from,const fs::path& rel,unsigned depth) {
        if(depth>24 || !live()) return false;
        DIR* stream=fdopendir(dup(from));
        if(!stream) return false;
        struct Close {DIR* d; ~Close(){closedir(d);}} guard{stream};
        for(;;) {
            errno=0;
            auto e=readdir(stream);
            if(!e) return errno==0;
            std::string name=e->d_name;
            if(name=="." || name=="..") continue;
            if(++entries>16384 || !live()) return false;
            auto child=rel/name;
            if(rel.empty()) {
                if(name=="commondir" || name=="config.worktree" || name=="shallow.lock" ||
                   name=="index.lock" || name=="reftable") return false;
                if(name!="HEAD" && name!="index" && name!="packed-refs" && name!="shallow" &&
                   name!="refs" && name!="objects" && name.rfind("sharedindex.",0)!=0) continue;
            }
            if(child=="objects/info/alternates" || child=="objects/info/http-alternates" ||
               child.extension()==".promisor") return false;
            File input{openat(from,name.c_str(),O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC)};
            struct stat st{};
            if(input.fd<0 || fstat(input.fd,&st)) return false;
            if(S_ISDIR(st.st_mode)) {
                if(!fs::create_directory(dir/child) || !copy(input.fd,child,depth+1)) return false;
                continue;
            }
            if(!S_ISREG(st.st_mode) || st.st_size<0 || std::uintmax_t(st.st_size)>left) return false;
            File dest{open((dir/child).c_str(),O_CREAT|O_EXCL|O_CLOEXEC|O_WRONLY,0600)};
            if(dest.fd<0) return false;
            char buf[32768];
            while(live()) {
                auto n=read(input.fd,buf,sizeof buf);
                if(n==0) break;
                if(n<0 || std::size_t(n)>left || write(dest.fd,buf,n)!=n) return false;
                left-=std::size_t(n);
            }
        }
    }
    bool init(const fs::path& path) {
        if(!dir.empty()) return path==root && live();
        root=path;
        if(!path.is_absolute() || fs::canonical(path)!=path || path=="/" ||
           path=="/tmp" || path.string().find_first_of("\r\n")!=std::string::npos) return false;
        File src{open((path/".git").c_str(),O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC|O_RDONLY)};
        if(src.fd<0) return false;
        char pattern[]="/tmp/nanshe-read-XXXXXX";
        if(!mkdtemp(pattern)) return false;
        dir=pattern;
        return copy(src.fd,{},0) && fs::is_regular_file(dir/"HEAD") &&
               fs::is_directory(dir/"objects") && fs::is_directory(dir/"refs");
    }
};
thread_local GitSnapshot* gitView=nullptr;
bool privateGitPath(const std::string& path) {
    if(path.empty() || path.front()=='/' || path.find("..")!=path.npos ||
       path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-")!=path.npos)
        return true;
    for(const auto& component: fs::path(path)) {
        auto s=component.string();
        for(char& c:s) if(c>='A' && c<='Z') c+=32;
        if(s.empty() || s[0]=='.' || credential_name(s) || s.rfind("id_",0)==0 ||
           s.find("secret")!=s.npos || s.find("credential")!=s.npos || s.find("token")!=s.npos ||
           s.find("password")!=s.npos || s.find(".env")!=s.npos) return true;
        static const std::set<std::string> keys{".pem",".key",".p12",".pfx",".jks",".kdbx",".crt",".der"};
        if(keys.count(fs::path(s).extension().string())) return true;
    }
    return false;
}
// Return change counts and candidate identifiers, never patch text, literals,
// context, hunk headings, deleted lines or commit messages.
std::string projectGitPatch(const std::string& raw) {
    std::istringstream in(raw);
    std::string line,path,summary;
    bool added=false,hunk=false,rename=false;
    unsigned plus=0,minus=0;
    while(std::getline(in,line)) {
        if(line.rfind("diff --git ",0)==0) {
            path.clear(); added=hunk=rename=false; continue;
        }
        if(!hunk && (line.rfind("rename ",0)==0 || line.rfind("copy ",0)==0)) rename=true;
        if(!hunk && !rename && line.rfind("+++ b/",0)==0) {
            auto p=line.substr(6);
            static const std::set<std::string> source{".cpp",".cc",".c",".hpp",".h",".cxx"};
            if(!privateGitPath(p) && source.count(fs::path(p).extension().string())) path=p;
            continue;
        }
        if(line.rfind("@@ ",0)==0) {hunk=true;continue;}
        if(!hunk || line.empty()) continue;
        if(line[0]=='-') ++minus;
        if(line[0]!='+') continue;
        ++plus;
        if(path.empty()) continue;
        auto pos=line.find('(');
        if(pos==line.npos || pos<4 || pos>150 || line.find(')',pos)==line.npos ||
           line.substr(1,pos-1).find_first_not_of(" abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:*&")!=line.npos) continue;
        auto gap=line.find_last_of(" *&:",pos-1);
        if(gap==line.npos || gap<2 || gap+1>=pos || pos-gap>97) continue;
        if(!added){summary+="diff --git "+path+"\n+++ b/"+path+"\n";added=true;}
        summary+="+ candidate "+line.substr(gap+1,pos-gap-1)+"()\n";
    }
    return "summary additions="+std::to_string(plus)+" deletions="+std::to_string(minus)+" bodies=withheld\n"+summary;
}
