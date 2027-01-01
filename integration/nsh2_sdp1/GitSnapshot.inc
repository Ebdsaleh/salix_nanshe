// Included inside the Linux provider. Never let Git discover the
// workspace's own config, hooks, linked worktrees, alternates or object helpers.
struct GitSnapshot {
    Budget budget{};
    fs::path root, dir;

    unsigned entries=0;
    std::size_t left=128u<<20;
    struct File {
        int fd;
        ~File(){if(fd>=0) close(fd);}
    };
    ~GitSnapshot(){ std::error_code ec; if(!dir.empty()) fs::remove_all(dir,ec); }
    bool live() const {return budget.live();}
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
            // Git uses the index mtime as the racy-stat boundary. A newer copy
            // can make a same-tick, same-size edit look clean. Only touch the
            // private descriptor. Refuse if the filesystem cannot preserve it.
            if(child=="index" || (rel.empty() && name.rfind("sharedindex.",0)==0)) {
                const timespec times[2]={{0,UTIME_OMIT},st.st_mtim};
                struct stat saved{},source{};
                if(!live() || fstat(input.fd,&source) || source.st_size!=st.st_size ||
                   source.st_mtim.tv_sec!=st.st_mtim.tv_sec || source.st_mtim.tv_nsec!=st.st_mtim.tv_nsec ||
                   futimens(dest.fd,times) || fstat(dest.fd,&saved) || saved.st_size!=st.st_size ||
                   saved.st_mtim.tv_sec!=st.st_mtim.tv_sec || saved.st_mtim.tv_nsec!=st.st_mtim.tv_nsec)
                    return false;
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
