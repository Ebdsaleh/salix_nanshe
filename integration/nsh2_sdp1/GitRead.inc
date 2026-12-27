// Policy and projection execute inside the single generated registry.
namespace provider = interop::git_provider;
static_assert(kGitMaxOutput==provider::maxBytes);
struct GitInvocation {
    provider::Budget budget{provider::Clock::now()+std::chrono::seconds(6), interop::gitStop};
    std::unique_ptr<provider::Session> session;
    fs::path root;
    std::string head, resolved;
    bool failed=false;
    bool live() const {return budget.live();}
};
thread_local GitInvocation* gitView=nullptr;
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
// Projection precedes registry parsing. Preserve counts even for private paths.
std::string publicGitPath(const std::string& path) {
    return privateGitPath(path) ? "REDACTED" : path;
}
bool projectGitNames(const std::string& bytes, std::string& output) {
    std::istringstream rows(bytes);
    std::string row;
    while(std::getline(rows,row)) {
        const auto tab=row.find('\t');
        if(tab==row.npos || tab==0 || tab>4 || tab+1==row.size()) return false;
        const bool pair=row.front()=='R' || row.front()=='C';
        if(pair) {
            if(tab<2 || row.substr(1,tab-1).find_first_not_of("0123456789")!=row.npos) return false;
        } else if(tab!=1 || std::string("ADMTUXB").find(row.front())==row.npos) return false;
        const auto next=row.find('\t',tab+1);
        if(pair!=(next!=row.npos)) return false;
        output+=row.substr(0,tab+1)+publicGitPath(row.substr(tab+1,next-tab-1));
        if(pair) {
            if(next==tab+1 || next+1==row.size() || row.find('\t',next+1)!=row.npos) return false;
            output+="\t"+publicGitPath(row.substr(next+1));
        }
        output+='\n';
    }
    return true;
}
bool attributeGitResult(const ExtensionRequest& req, ExtensionResponse& response) {
    if(!response.ok) return true;
    if(gitView->head.empty()) return false;
    const auto end=response.payload.find('\n');
    if(end==response.payload.npos) return false;
    const auto first=response.payload.substr(0,end);
    std::string scope;
    if(req.op=="show" || req.op=="diff") {
        if(first=="INSPECT rev=STAGED" || first=="INSPECT rev=WORKTREE") scope=first.substr(12);
        else if(!gitView->resolved.empty() && first=="INSPECT rev="+gitView->resolved)
            scope="COMMIT id="+gitView->resolved;
        else return false;
    } else if(req.op=="log") scope="HISTORY";
    else if(req.op=="identify" || req.op=="changes" || req.op=="status") scope="STATUS";
    else return false;
    const auto tag="SOURCE git_workspace op="+req.op+" head="+gitView->head+"\nSCOPE "+scope+"\n";
    if(response.payload.size()+tag.size()>6144) return false;
    response.payload.insert(end+1,tag);
    return true;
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
    if(!gitView->live() || args.empty() || !root.is_absolute() || root==root.root_path() ||
       fs::canonical(root)!=root || root.string().find_first_of("\r\n")!=std::string::npos) return false;
    if(gitView->root.empty()) gitView->root=root;
    if(gitView->root!=root) return false;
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
    if(args[0]=="log") args.back()="--format=%H%x09%h";
    if(args[0]=="status") args.emplace_back("--ignore-submodules=all");
    if(patch) args.insert(args.begin()+1,{"--find-renames","--ignore-submodules=all"});
    const bool headQuery=args==Args{"rev-parse","HEAD"};
    if(headQuery) args={"rev-parse","--verify","HEAD^{commit}"};
    truncated=false;
    auto budget=gitView->budget;
    budget.deadline=std::min(budget.deadline,provider::Clock::now()+std::chrono::seconds(2));
    std::string bytes;
    if(!gitView->session->read(root,args,budget,bytes,code) || !budget.live() ||
       bytes.size()>kGitMaxOutput || bytes.find('\0')!=bytes.npos) return false;
    if(code!=0) return args[0]=="symbolic-ref" && code==1;
    if(args[0]=="status") {
        // Never let malformed/empty provider output turn into a clean tree.
        std::istringstream rows(bytes);
        std::string row;
        if(!std::getline(rows,row) || row.rfind("## ",0)!=0 || row.size()<4) return false;
        output="## HEAD\n";
        while(std::getline(rows,row)) {
            if(row.size()<4 || row[2]!=' ' || row.substr(0,2)=="  " ||
               row.substr(0,2).find_first_not_of(" MADRCUT?")!=row.npos) return false;
            output+=row.substr(0,3)+publicGitPath(row.substr(3))+"\n";
        }
    } else if(args[0]=="diff-tree" || (args[0]=="diff" && !patch)) {
        if(!projectGitNames(bytes,output)) return false;
    } else if(args[0]=="log") {
        if(bytes.empty()) return false;
        // Accept only full and abbreviated object IDs, never provider subjects.
        std::istringstream rows(bytes);
        std::string row;
        while(std::getline(rows,row)) {
            auto tab=row.find('\t');
            if(tab==row.npos || !revision(row.substr(0,tab))) return false;
            auto id=row.substr(tab+1);
            if(id.size()<4 || id.size()>tab || row.compare(0,id.size(),id)!=0) return false;
            output+=row+"\t[subject withheld]\n";
        }
    } else if(args.back()=="--git-dir" || args.back()=="--git-common-dir") output=".git\n";
    else if(patch) {
        output=projectGitPatch(bytes);
        if(scoped) output.resize(output.find(char(10))+1);
    } else {
        if(args[0]=="rev-parse" && args[1]=="--verify") {
            const auto id=trim_copy(bytes);
            if(!revision(id)) return false;
            if(headQuery) gitView->head=id;
            else {
                if(args.back()=="HEAD^{commit}" && gitView->head!=id) return false;
                gitView->resolved=id;
            }
        } else if(args[0]=="symbolic-ref") {
            auto branch=trim_copy(bytes);
            if(branch.rfind("refs/heads/",0)!=0) return false;
            bytes="refs/heads/"+publicGitPath(branch.substr(11))+"\n";
        }
        output=std::move(bytes);
    }
    error.clear();
    return output.size()<=kGitMaxOutput;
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
