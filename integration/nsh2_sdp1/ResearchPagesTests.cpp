#include "ResearchPages.h"
#include <iostream>

using J=nlohmann::json;
using interop::ResearchPages;
int main() {
    J header={{"type","summary"},{"id","rq"},{"sources",1},{"claims",0},{"conflicts",0},
              {"unknowns",0},{"incomplete",J::array({"gap"})}};
    J a={{"contract","nanshe.research-detail/1"},{"untrusted",true},{"request_id","rq"},
         {"ref","123"},{"state","partial"},{"synthetic",true},{"total_records",2},
         {"cursor",0},{"next_cursor",1},{"next_offset",0},{"complete",false},{"records",J::array({header})}};
    J b=a;
    b["cursor"]=1;
    b["next_offset"]=2;
    b["records"]=J::array({J{{"type","source"},{"id","s1"},{"n",1},{"excerpt","ab"},
        {"excerpt_offset",0},{"excerpt_total",4},{"excerpt_next",2}}});
    J c=b;
    c["next_cursor"]=nullptr;
    c["complete"]=true;
    c["next_offset"]=0;
    auto &end=c["records"][0];
    end["excerpt"]="cd";
    end["excerpt_offset"]=2;
    end["excerpt_next"]=nullptr;
    ResearchPages pages;
    for (auto &page:{a,b,c}) pages.consume(page.dump(),"123");
    if (!pages.complete() || pages.guidance()!="Incomplete. " ||
        J::parse(pages.render("[1]")).at("state")!="partial") return 1;
    auto rejects=[](auto fn) {
        try { fn(); } catch (const std::exception &) { return true; }
        return false;
    };
    if (!rejects([&]{pages.render("[2]");}) || !rejects([&]{pages.consume(c.dump(),"123");})) return 2;
    for (auto key:{"ref","request_id","state","synthetic","cursor","next_offset","next_cursor","complete",
                   "untrusted","total_records","contract"}) {
        J altered=b;
        altered[key]="wrong";
        if (!rejects([&]{ResearchPages p; p.consume(a.dump(),"123");p.consume(altered.dump(),"123");})) return 3;
    }
    if (!rejects([&]{ResearchPages p; p.consume(a.dump(),"123");p.consume(a.dump(),"123");}) ||
        !rejects([&]{ResearchPages p; p.consume(a.dump(),"123");p.consume(c.dump(),"123");}) ||
        !rejects([&]{ResearchPages p; p.consume(a.dump()+std::string(8192,' '),"123");})) return 4;
    J extra=a;
    extra["complete"]=true;
    extra["next_cursor"]=nullptr;
    extra["records"]=J::array({
        J{{"type","coverage_summary"},{"id","rq"},{"parts",1},{"cited",1}},
        J{{"type","coverage"},{"need","rendering"},{"after","supported-by-source"},
          {"n",J::array({1})},{"sources",J::array({"s1"})}}});
    auto project=[&](const J &data) {
        ResearchPages copy=pages, coverage;
        coverage.consume(data.dump(),"123");
        copy.associate(coverage);
        return J::parse(copy.render("[1]"));
    };
    if (project(extra).at("coverage").size()!=1 || J::parse(pages.render("[1]")).contains("coverage")) return 5;
    auto foreign=extra;
    foreign["request_id"]="other";
    if (!rejects([&]{project(foreign);})) return 6;
    extra["records"][1]["sources"][0]="wrong";
    if (!rejects([&]{project(extra);})) return 7;
    std::cout<<"PASS optional coverage, legacy records, foreign request and citation mismatch\n";
    std::cout<<"PASS partial, split source, citation, replay, identity, cursor, offset and size checks\n";
}
