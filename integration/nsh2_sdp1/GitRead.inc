// Linux resident build only. The registry owns argument construction and parsing.
bool run_git(const fs::path& root, const std::vector<std::string>& args, std::string& output,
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
    const bool show = args.size() == 7 && revision(args.back()) &&
        std::vector<std::string>(args.begin(),args.end()-1) ==
            std::vector<std::string>{"show","--no-ext-diff","--no-textconv","--no-color","--unified=2","--format="};
    const bool names = args.size() == 6 && revision(args.back()) &&
        std::vector<std::string>(args.begin(),args.end()-1) ==
            std::vector<std::string>{"diff-tree","--root","--no-commit-id","--name-status","-r"};
    if (interop::gitStop() || (!allowed.count(args) && !show && !names &&
        args != std::vector<std::string>{"rev-parse","--verify","HEAD^{commit}"})) return false;
    std::vector<std::string> cmd{"/usr/bin/git","--no-pager","--no-optional-locks",
        "-c","core.fsmonitor=false","-c","core.hooksPath=/dev/null","-c","protocol.allow=never",
        "-c","submodule.recurse=false","-C",root.string()};
    cmd.insert(cmd.end(), args.begin(), args.end());
    if (args[0] == "status") cmd.emplace_back("--ignore-submodules=all");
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
            if (posix_spawn(&child,argv[0],&actions,nullptr,argv.data(),env)) child=-1;
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    close(fd[1]);
    if (child<1) { close(fd[0]); return false; }
    auto end = std::chrono::steady_clock::now()+std::chrono::seconds(2);
    bool eof=false;
    while (!interop::gitStop() && std::chrono::steady_clock::now()<end) {
        if (eof) {
            int status=0;
            auto res=waitpid(child,&status,WNOHANG);
            if (res==child) {
                close(fd[0]);
                if (!WIFEXITED(status)) return false;
                code=WEXITSTATUS(status);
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
    kill(child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    return false;
}
