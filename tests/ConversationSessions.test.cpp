#include <core/ConversationSessions.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Sessions = nanshe::core::ConversationSessions;
using History = nanshe::core::ConversationHistory;
void check(bool b, const char* why) { if (!b) throw std::runtime_error(why); }
Sessions::SessionId new_id(Sessions& s) {
    auto id = s.open();
    check(id.has_value(), "open failed");
    return *id;
}
std::vector<Sessions::Message> history(const Sessions& s, Sessions::SessionId id) {
    std::vector<Sessions::Message> result;
    check(s.snapshot(id, result), "snapshot failed");
    return result;
}
void run(const std::string& name) {
    if (name == "create") {
        Sessions s; auto a = new_id(s);
        check(a != 0 && s.contains(a) && s.size() == 1 &&
              s.capacity() == 8 && history(s,a).empty(), "create");
    } else if (name == "isolation") {
        Sessions s; auto a = new_id(s), b = new_id(s);
        check(s.append_user(a,"private A") && s.append_assistant(a,"reply A") &&
              s.append_user(b,"public B") && s.append_assistant(b,"reply B"), "append");
        check(history(s,a)[0].text == "private A" &&
              history(s,b)[0].text == "public B", "cross-session leak");
    } else if (name == "pending") {
        Sessions s; auto a = new_id(s), b = new_id(s);
        check(s.append_user(a,"waiting") && !s.append_user(a,"again") &&
              s.append_user(b,"ready") && s.append_assistant(b,"ok") &&
              s.discard_pending(a), "pending");
        check(history(s,a).empty() && history(s,b).size() == 2, "leaked pending");
    } else if (name == "capacity") {
        Sessions s(2); auto a=new_id(s), b=new_id(s);
        check(a!=b && !s.open().has_value() && s.size()==2, "capacity");
    } else if (name == "close_stale") {
        Sessions s(1); auto a=new_id(s);
        std::vector<Sessions::Message> out{{History::Role::User,"sentinel"}};
        check(s.close(a) && !s.contains(a) && !s.close(a) &&
              !s.append_user(a,"late") && !s.append_assistant(a,"late") &&
              !s.discard_pending(a) && !s.reset(a) && !s.snapshot(a,out) &&
              out[0].text=="sentinel", "stale ID");
    } else if (name == "id_nonreuse") {
        Sessions s(1); auto a=new_id(s);
        check(s.close(a), "close");
        auto b=new_id(s);
        check(b>a && !s.contains(a) && !s.append_user(a,"stale") &&
              history(s,b).empty(), "ID reused");
    } else if (name == "reclaim") {
        Sessions s(1); auto a=new_id(s);
        check(!s.open().has_value() && s.close(a), "full");
        auto b=new_id(s);
        check(b!=a && s.size()==1, "reclaim");
    } else if (name == "eviction") {
        Sessions s(2,{2,32,128}); auto a=new_id(s), b=new_id(s);
        check(s.append_user(b,"B") && s.append_assistant(b,"BB"), "B setup");
        for (int i=0;i<3;++i) {
            check(s.append_user(a,"u"+std::to_string(i)) &&
                  s.append_assistant(a,"a"+std::to_string(i)), "pair");
        }
        check(history(s,a).size()==4 && history(s,a)[0].text=="u1" &&
              history(s,b).size()==2 && history(s,b)[0].text=="B", "eviction");
    } else if (name == "reset") {
        Sessions s; auto a=new_id(s), b=new_id(s);
        check(s.append_user(a,"A") && s.append_user(b,"B") && s.reset(a), "setup");
        check(history(s,a).empty() && history(s,b)[0].text=="B", "reset leaked");
    } else if (name == "unknown_atomic") {
        Sessions s; auto a=new_id(s);
        check(s.append_user(a,"kept"), "setup");
        std::vector<Sessions::Message> out{{History::Role::Assistant,"original"}};
        check(!s.append_user(0,"no") && !s.append_assistant(999,"no") &&
              !s.snapshot(999,out) && out.size()==1 &&
              out[0].text=="original" && history(s,a).size()==1, "unknown");
    } else if (name == "invalid_limits") {
        bool cap=false, hist=false;
        try { Sessions s(0); (void)s; }
        catch (const std::invalid_argument&) { cap=true; }
        try { Sessions s(1,{0,32,128}); (void)s; }
        catch (const std::invalid_argument&) { hist=true; }
        check(cap && hist, "bad config");
    } else if (name == "invalid_utf8") {
        Sessions s; auto a=new_id(s), b=new_id(s);
        check(!s.append_user(a,"\xC0\xAF") &&
              !s.append_user(a,std::string("a\0b",3)) &&
              s.append_user(b,"valid") &&
              history(s,a).empty() && history(s,b)[0].text=="valid", "bad UTF8");
    } else { throw std::invalid_argument("unknown scenario"); }
}
}
int main(int argc,char** argv) {
    if (argc!=2) return 2;
    try { run(argv[1]); std::cout << "PASS: " << argv[1] << '\n'; return 0; }
    catch (const std::exception& e) {
        std::cerr << "FAIL: " << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}
