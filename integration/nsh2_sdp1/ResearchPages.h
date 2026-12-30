#pragma once
#include <nlohmann/json.hpp>
#include <charconv>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>

namespace interop {
// Turn-local only. No user-provided handles, cursors or session labels.
class ResearchPages {
    using Json = nlohmann::json;
    std::string key, state;
    bool synthetic = false, done = false;
    std::size_t total = 0, bytes = 0, count = 0;
    Json rows = Json::array();
    static void check(bool ok) {
        if (!ok) throw std::runtime_error("inconsistent research records");
    }
    static std::size_t number(const Json &v) {
        check(v.is_number_unsigned());
        const auto raw = v.get<Json::number_unsigned_t>();
        // Validate the original JSON width before conversion on any host.
        check(raw <= 65536u);
        return static_cast<std::size_t>(raw);
    }
public:
    static constexpr unsigned pageLimit = 6, pageBytes = 8192;
    std::size_t cursor = 0, offset = 0;
    bool complete() const { return done; }
    void consume(const std::string &payload, const std::string &ref) {
        check(!done && ++count <= pageLimit && payload.size() <= pageBytes);
        bytes += payload.size();
        const auto p = Json::parse(payload, [](int depth, Json::parse_event_t, Json &) {
            check(depth <= 12);
            return true;
        });
        check(p.at("contract") == "nanshe.research-detail/1" && p.at("ref") == ref &&
              p.at("untrusted") == true && number(p.at("cursor")) == cursor &&
              p.at("records").is_array() && !p.at("records").empty());
        if (count == 1) {
            key = p.at("request_id").get<std::string>();
            state = p.at("state").get<std::string>();
            synthetic = p.at("synthetic").get<bool>();
            total = number(p.at("total_records"));
            check(!key.empty() && (state=="ok" || state=="partial") && total<=128);
        }
        check(p.at("request_id")==key && p.at("state")==state && p.at("synthetic")==synthetic &&
              number(p.at("total_records"))==total);
        for (const auto &r : p.at("records")) {
            check(cursor < total && r.at("type")!="omitted");
            if (offset) {
                auto &prior=rows.back();
                check(r.at("type")=="source" && prior.at("id")==r.at("id") &&
                      prior.at("n")==r.at("n") && prior.at("excerpt_total")==r.at("excerpt_total"));
                prior["excerpt"]=prior.at("excerpt").get<std::string>()+r.at("excerpt").get<std::string>();
                prior["excerpt_next"]=r.at("excerpt_next");
            } else rows.push_back(r);
            if (r.contains("excerpt")) {
                check(number(r.at("excerpt_offset"))==offset);
                const auto size=rows.back().at("excerpt").get_ref<const std::string &>().size();
                const auto length=number(r.at("excerpt_total"));
                if (!r.at("excerpt_next").is_null()) {
                    check(size>offset && size<length && number(r.at("excerpt_next"))==size);
                    offset=size;
                    continue;
                }
                check(size==length);
            }
            ++cursor;
            offset=0;
        }
        done=p.at("complete").get<bool>();
        check(done==(cursor==total) && number(p.at("next_offset"))==offset &&
              (done ? p.at("next_cursor").is_null() : number(p.at("next_cursor"))==cursor));
    }

    void associate(const ResearchPages &extra) {
        check(done && extra.done && count+extra.count<=pageLimit &&
              key==extra.key && state==extra.state && synthetic==extra.synthetic &&
              extra.rows.front().at("type")=="coverage_summary");
        for (const auto &row: extra.rows) {
            const auto &type=row.at("type");
            check(type=="coverage_summary" || type=="coverage" || type=="selection");
            rows.push_back(row);
        }
        count+=extra.count;
        bytes+=extra.bytes;
    }

    std::string guidance() const {
        std::string result;
        if (state=="partial" || !rows.front().at("incomplete").empty()) result="Incomplete. ";
        if (number(rows.front().at("conflicts"))) result+="Report disagreement. ";
        return result;
    }

    std::string render(const std::string &shortText) const {
        check(done && rows.front().at("type")=="summary" && rows.front().at("id")==key);
        Json out={{"contract","nanshe.research-detail/1"},{"request_id",key},{"state",state},
            {"synthetic",synthetic},{"untrusted",true},{"pages",count},{"bytes",bytes},
            {"summary",rows.front()},{"sources",Json::array()},{"claims",Json::array()},
            {"conflicts",Json::array()},{"unknowns",Json::array()},{"failures",Json::array()}};
        std::map<std::size_t,std::string> sources;
        std::map<std::string,std::size_t> claims;
        Json parts=Json::array(), summary;
        for (auto r: rows) {
            const auto type=r.at("type").get<std::string>();
            if (type=="coverage_summary") {
                check(summary.is_null() && r.at("id")==key);
                summary=r;
                continue;
            }
            if (type=="selection") continue;
            if (type=="coverage") {
                check(parts.size()<24);
                parts.push_back(r);
                continue;
            }
            if (type=="source") {
                auto n=number(r.at("n"));
                check(n && sources.emplace(n,r.at("id").get<std::string>()).second);
                // Preserve attribution and content digests, not duplicate passage bodies.
                r.erase("excerpt");
                r.erase("excerpt_next");
                r.erase("excerpt_offset");
                r["excerpt_omitted"]=true;
            } else if (type=="claim") {
                check(claims.emplace(r.at("id").get<std::string>(),number(r.at("n"))).second);
            } else if (type=="summary" || type=="query") continue;
            else check(type=="conflict" || type=="unknown" || type=="failure");
            out.at(type+"s").push_back(r);
        }
        for (auto name: {"sources","claims","conflicts","unknowns"})
            check(number(rows.front().at(name))==out.at(name).size());
        for (const auto &c: out.at("claims"))
            check(sources.at(number(c.at("n")))==c.at("source"));
        for (const auto &c: out.at("conflicts"))
            for (const auto &side: c.at("sides"))
                check(claims.at(side.at("claim").get<std::string>())==number(side.at("n")));
        for (std::size_t i=0;i<shortText.size();++i) {
            if (shortText[i]!='[') continue;
            const auto end=shortText.find(']',i+1);
            if (end==std::string::npos || end==i+1 || end-i>4) continue;
            const auto s=shortText.substr(i+1,end-i-1);
            if (s.find_first_not_of("0123456789")==s.npos) {
                std::size_t index = 0;
                const auto parsed = std::from_chars(s.data(), s.data()+s.size(), index);
                check(parsed.ec == std::errc{} && parsed.ptr == s.data()+s.size() && sources.count(index)==1);
            }
        }
        if (!summary.is_null() || !parts.empty()) {
            check(number(summary.at("parts"))==parts.size() && number(summary.at("cited"))==sources.size());
            for (const auto &part : parts) {
                const auto &ns=part.at("n"), &ids=part.at("sources"), &status=part.at("after");
                check(part.at("need").is_string() && ns.is_array() && ids.is_array() && ns.size()==ids.size());
                check(status=="missing" || status=="not-checked" ||
                      ((status=="supported-by-source" || status=="conflicting") && !ns.empty()));
                for (std::size_t j=0;j<ns.size();++j)
                    check(sources.at(number(ns.at(j)))==ids.at(j));
            }
            out["coverage"]=parts;
        }
        auto result=out.dump();
        check(result.size()<=12000);
        return result;
    }
};
}
