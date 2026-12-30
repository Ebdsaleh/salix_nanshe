#include "ResearchPages.h"
#include <cstdint>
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
    // Keep source order independent of map order. Check both links in the
    // source -> claim -> conflict chain, plus the separate coverage view.
    J records = a;
    records["complete"]=true;
    records["next_cursor"]=nullptr;
    records["total_records"]=6;
    records["records"]=J::array({
        J{{"type","summary"},{"id","rq"},{"sources",2},{"claims",2},{"conflicts",1},{"unknowns",0}},
        J{{"type","source"},{"id","high"},{"n",65536}},
        J{{"type","source"},{"id","low"},{"n",1}},
        J{{"type","claim"},{"id","A"},{"source","low"},{"n",1}},
        J{{"type","claim"},{"id","B"},{"source","high"},{"n",65536}},
        J{{"type","conflict"},{"sides",J::array({J{{"claim","A"},{"n",1}},J{{"claim","B"},{"n",65536}}})}}});
    auto render=[](const J &data) {
        ResearchPages p;
        p.consume(data.dump(),"123");
        return J::parse(p.render("[1]"));
    };
    const auto valid=render(records);
    if (valid.at("sources")[0].at("id")!="high" || valid.at("sources")[1].at("id")!="low" ||
        valid.at("claims")[1].at("n")!=65536 || valid.at("conflicts")[0].at("sides")[1].at("claim")!="B")
        return 8;
    const std::uint64_t max32=UINT32_MAX;
    for (const auto &bad : J::array({0,65537,max32,max32+1,max32+2,UINT64_MAX,-1,1.5,"1",true})) {
        auto changed=records;
        changed["records"][2]["n"]=bad;
        changed["records"][3]["n"]=bad;
        changed["records"][5]["sides"][0]["n"]=bad;
        if (!rejects([&]{render(changed);})) return 9;
        auto wrong=extra;
        wrong["records"][1]["sources"][0]="s1";
        wrong["records"][1]["n"][0]=bad;
        if (!rejects([&]{project(wrong);})) return 10;
        if (!bad.is_number_integer() || bad!=0) {
            auto index=records;
            index["cursor"]=bad;
            if (!rejects([&]{render(index);})) return 11;
        }
    }
    auto collision=records;
    collision["records"][2]["n"]=65536;
    if (!rejects([&]{render(collision);})) return 12;
    auto mismatch=records;
    mismatch["records"][5]["sides"][0]["n"]=65536;
    if (!rejects([&]{render(mismatch);})) return 13;
    std::cout<<"PASS source order, claim and conflict provenance, bounded indices through UINT64_MAX\n";
    std::cout<<"PASS optional coverage, legacy records, foreign request and citation mismatch\n";
    std::cout<<"PASS partial, split source, citation, replay, identity, cursor, offset and size checks\n";
}
