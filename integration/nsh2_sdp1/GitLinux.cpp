#include "GitProvider.h"
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>

namespace interop::git_provider {
namespace fs = std::filesystem;
#include "GitSnapshot.inc"

class Linux final : public Session {
    GitSnapshot snapshot;
public:
    bool read(const fs::path&,const std::vector<std::string>&,Budget,std::string&,int&) override;
};
bool Linux::read(const fs::path& root,const std::vector<std::string>& args,
                 Budget budget,std::string& output,int& code) {
    snapshot.budget=budget;
    if(!budget.live() || !snapshot.init(root) || !budget.live()) return false;
    std::vector<std::string> cmd{"/usr/bin/git","--no-pager","--no-optional-locks",
        "--literal-pathspecs","--no-replace-objects","--git-dir="+snapshot.dir.string(),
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
    output.reserve(maxBytes);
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
    while (budget.live() && std::chrono::steady_clock::now()<end) {
        if (eof) {
            int status=0;
            auto res=waitpid(child,&status,WNOHANG);
            if (res==child) {
                close(fd[0]);
                if (!WIFEXITED(status)) return false;
                code=WEXITSTATUS(status);
                return true;
            }
            if (res<0 && errno!=EINTR) { close(fd[0]); return false; }
            poll(nullptr,0,2);
            continue;
        }
        pollfd p{fd[0],POLLIN,0};
        if (poll(&p,1,20)<=0) continue;
        char buf[4096];
        auto n=::read(fd[0],buf,sizeof buf);
        if (n<0 || output.size()+n>maxBytes) break;
        if (!n) eof=true;
        else output.append(buf,n);
    }
    close(fd[0]);
    kill(-child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    return false;
}

bool available() noexcept { return access("/usr/bin/git",X_OK)==0; }
std::unique_ptr<Session> openSession() { return std::make_unique<Linux>(); }
}
