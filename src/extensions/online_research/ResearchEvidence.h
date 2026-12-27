#pragma once
// Typed consumer interface for Core: ask, then page through the evidence. Header only, so no
// new source file has to be listed by a build. Every call goes through the registry, so the
// operator's enable switch applies. Set up the host scope first (Registration.h): the same
// ScopedCaller (or one enclosing ScopedStopCheck) must be in force for ask and every page.
#include <extensions/online_research/Registration.h>
#include <research/Json.h>
namespace nanshe::online_research_extension {

struct ResearchCall {
    std::string state_dir;
    std::string session;                 // optional label; identical for ask and pages
};
struct ResearchAnswer {
    bool ok = false;
    std::string status;                  // nanshe.extensions/1 status
    std::string text;                    // the 768-byte short result, empty unless ok
    std::string ref;                     // evidence reference; may be set when not ok
};
struct EvidencePage {
    bool ok = false;                     // payload holds records
    bool complete = false;               // no further page
    std::string state;                   // evidence state, or why retrieval was refused
    std::string payload;                 // nanshe.research-detail/1 JSON, at most max_bytes
    std::string next_page;               // pass to the next call; empty when complete
};

inline ResearchAnswer research_ask(const ResearchCall& call, const std::string& question, bool online,
                                   unsigned deadline_ms = 12000) {
    extensions::ExtensionRequest req;
    req.id = kId;
    req.op = "ask";
    req.state_dir = call.state_dir;
    req.args = {{"question", question}, {"online", online ? "1" : "0"}, {"deadline_ms", std::to_string(deadline_ms)}};
    if (!call.session.empty()) req.args["session"] = call.session;
    const auto r = extensions::invoke_extension(req);
    ResearchAnswer out{r.ok, r.status, r.payload, {}};
    const auto at = r.detail.find("detail_ref=");
    if (at != std::string::npos) out.ref = r.detail.substr(at + 11);
    return out;
}

// `page` empty: the first page. The caller bounds the number of pages and total bytes.
inline EvidencePage research_page(const ResearchCall& call, const std::string& ref, const std::string& page = {},
                                  std::size_t max_bytes = kDetailMaxBytes) {
    extensions::ExtensionRequest req;
    req.id = kId;
    req.op = "detail";
    req.state_dir = call.state_dir;
    req.args = {{"ref", ref}, {"view", "records"}, {"max_bytes", std::to_string(max_bytes)}};
    if (!page.empty()) req.args["page"] = page;
    if (!call.session.empty()) req.args["session"] = call.session;
    const auto r = extensions::invoke_extension(req);
    EvidencePage out;
    out.ok = r.ok;
    out.state = r.status;
    out.payload = r.payload;
    research::JsonValue v;
    std::string why;
    if (!r.payload.empty() && research::parse_json(r.payload, v, why)) {
        if (const auto* s = v.str("state")) out.state = *s;
        if (const auto* s = v.str("next_page")) out.next_page = *s;
        const auto* done = v.get("complete");
        out.complete = out.ok && done && done->boolean;
    }
    return out;
}
} // namespace nanshe::online_research_extension
