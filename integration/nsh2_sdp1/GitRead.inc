// Linux resident build only. The registry owns argument construction and parsing.
#include "GitSnapshot.inc"
bool inspectGit(const fs::path& root, std::vector<std::string> args, std::string& output,
             std::string& error, bool& truncated, int& code) {
    static const std::set<std::vector<std::string>> allowed{
        {"rev-parse","--show-toplevel"}, {"rev-parse","--git-dir"},
        {"rev-parse","--git-common-dir"}, {"rev-parse","HEAD"},
        {"symbolic-ref","-q","HEAD"}, {"rev-parse","--is-shallow-repository"},
        {"status","--porcelain=v1","-b","--untracked-files=normal"},
        {"log","-n","12","--format=%H%x09%h%x09%s"}};
    error = "git inspection unavailable";
    const auto revision = [](const std::string &s) {
        return (s.size()==40 || s.size()==64) && s.find_first_not_of("0123456789abcdef")==s.npos;
    };
    using Args=std::vector<std::string>;
    if(!gitView->init(root) || args.empty()) return false;
    auto separator=std::find(args.begin(),args.end(),"--");
    const bool scoped=separator!=args.end();
    if(scoped && (args.end()-separator!=2 || privateGitPath(args.back()))) return false;
    Args base(args.begin(),separator);
    if(base.empty()) return false;
    bool patch=false;
    if(base.size()==7 && revision(base.back()) && Args(base.begin(),base.end()-1)==
        Args{"show","--no-ext-diff","--no-textconv","--no-color","--unified=2","--format="}) patch=true;
    else if(base[0]=="diff") {
        if(base.size()>1 && base[1]=="--cached") base.erase(base.begin()+1);
        patch=base==Args{"diff","--no-ext-diff","--no-textconv","--no-color","--unified=2"};
        if(!patch && base!=Args{"diff","--name-status","--no-ext-diff","--no-textconv"}) return false;
    } else if(base[0]=="diff-tree") {
        if(base.size()!=6 || !revision(base.back()) || Args(base.begin(),base.end()-1)!=
           Args{"diff-tree","--root","--no-commit-id","--name-status","-r"}) return false;
    } else if(base.size()==3 && base[0]=="rev-parse" && base[1]=="--verify") {
        const auto& ref=base[2];
        if(ref.size()<=9 || ref.substr(ref.size()-9)!="^{commit}" ||
           !allow_revision(ref.substr(0,ref.size()-9))) return false;
    } else if(!allowed.count(base)) return false;
    if(scoped && !patch) return false;
    if(args[0]=="log") args.back()="--format=%H%x09%h%x09[subject withheld]";
    if(args[0]=="status") args.emplace_back("--ignore-submodules=all");
    if(patch) args.insert(args.begin()+1,{"--find-renames","--ignore-submodules=all"});
    if(args==Args{"rev-parse","HEAD"}) args={"rev-parse","--verify","HEAD^{commit}"};
    std::vector<std::string> cmd{"/usr/bin/git","--no-pager","--no-optional-locks",
        "--literal-pathspecs","--no-replace-objects","--git-dir="+gitView->dir.string(),
        "--work-tree="+root.string(),"-C",root.string(),
        "-c","core.fsmonitor=false","-c","core.hooksPath=/dev/null","-c","protocol.allow=never",
        "-c","submodule.recurse=false","-c","core.attributesFile=/dev/null",
        "-c","core.excludesFile=/dev/null","-c","maintenance.auto=false"};
    cmd.insert(cmd.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (auto& s: cmd) argv.push_back(s.data());
    argv.push_back(nullptr);
    char path[]="PATH=/usr/bin", system[]="GIT_CONFIG_NOSYSTEM=1", global[]="GIT_CONFIG_GLOBAL=/dev/null";
    char prompt[]="GIT_TERMINAL_PROMPT=0", lazy[]="GIT_NO_LAZY_FETCH=1";
    char* env[]{path,system,global,prompt,lazy,nullptr};
    output.clear();
    output.reserve(kGitMaxOutput);
    truncated = false;
    int fd[2];
    if (pipe2(fd,O_CLOEXEC)) return false;
    pid_t child = -1;
    posix_spawn_file_actions_t actions;
    if (!posix_spawn_file_actions_init(&actions)) {
        if (fd[0]>2 && !posix_spawn_file_actions_adddup2(&actions,fd[1],1) &&
            !posix_spawn_file_actions_addopen(&actions,0,"/dev/null",O_RDONLY,0) &&
            !posix_spawn_file_actions_addopen(&actions,2,"/dev/null",O_WRONLY,0) &&
            !posix_spawn_file_actions_addclosefrom_np(&actions,3)) {
            posix_spawnattr_t attr;
            if(!posix_spawnattr_init(&attr)) {
                if(!posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETPGROUP) &&
                   !posix_spawnattr_setpgroup(&attr,0) &&
                   posix_spawn(&child,argv[0],&actions,&attr,argv.data(),env)) child=-1;
                posix_spawnattr_destroy(&attr);
            }
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    close(fd[1]);
    if (child<1) { close(fd[0]); return false; }
    auto end = std::chrono::steady_clock::now()+std::chrono::seconds(2);
    bool eof=false;
    while (gitView->live() && std::chrono::steady_clock::now()<end) {
        if (eof) {
            int status=0;
            auto res=waitpid(child,&status,WNOHANG);
            if (res==child) {
                close(fd[0]);
                if (!WIFEXITED(status)) return false;
                code=WEXITSTATUS(status);
                if(code!=0) {
                    output.clear();
                    if(args[0]=="symbolic-ref" && code==1) return true;
                    return false;
                }
                if(args.back()=="--git-dir" || args.back()=="--git-common-dir") output=".git\n";
                if(patch) {
                    output=projectGitPatch(output);
                    if(scoped) output.resize(output.find(char(10))+1);
                }
                if(output.size()>kGitMaxOutput || output.find('\0')!=output.npos) return false;
                error.clear();
                return true;
            }
            if (res<0 && errno!=EINTR) { close(fd[0]); return false; }
            poll(nullptr,0,2);
            continue;
        }
        pollfd p{fd[0],POLLIN,0};
        if (poll(&p,1,20)<=0) continue;
        char buf[4096];
        auto n=read(fd[0],buf,sizeof buf);
        if (n<0 || output.size()+n>kGitMaxOutput) break;
        if (!n) eof=true;
        else output.append(buf,n);
    }
    close(fd[0]);
    kill(-child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    return false;
}

bool run_git(const fs::path& root, const std::vector<std::string>& args, std::string& output,
             std::string& error, bool& truncated, int& code) {
    output.clear();
    code=-1;
    if(!gitView || gitView->failed) return false;
    if(inspectGit(root,args,output,error,truncated,code)) return true;
    gitView->failed=true;
    output.clear();
    error="git inspection failed or refused";
    return false;
}
