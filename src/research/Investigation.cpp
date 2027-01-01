#include <research/Investigation.h>
#include <research/GroundedPrompt.h>
#include <research/HtmlText.h>
#include <algorithm>
#include <set>
namespace nanshe::research {
namespace {
std::string lower(const std::string& s) {
    std::string r(s);
    for (char& c : r) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return r;
}
bool alnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80;
}
bool digit(char c) { return c >= '0' && c <= '9'; }
std::vector<std::string> tokens(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (std::size_t i = 0; i <= s.size(); ++i) {
        const unsigned char c = i < s.size() ? static_cast<unsigned char>(s[i]) : ' ';
        if (alnum(c) || (!cur.empty() && std::string(".-+#_()").find(static_cast<char>(c)) != std::string::npos)) {
            cur.push_back(static_cast<char>(c));
            continue;
        }
        while (!cur.empty() && std::string(".-_(").find(cur.back()) != std::string::npos) cur.pop_back();
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
    }
    return out;
}
// Whole-word (prefix allowed for stems of 5+ letters) match of `cue` in lower-case text.
bool mentions(const std::string& text, const std::string& cue) {
    for (std::size_t at = text.find(cue); at != std::string::npos; at = text.find(cue, at + 1)) {
        const bool left = at == 0 || !alnum(static_cast<unsigned char>(text[at - 1]));
        const std::size_t end = at + cue.size();
        const bool right = end >= text.size() || !alnum(static_cast<unsigned char>(text[end])) || cue.size() >= 5;
        if (left && right) return true;
    }
    return false;
}
// "SDL3" also matches "SDL 3" and "SDL 3.x".
bool names_subject(const std::string& text, const std::string& subject) {
    const std::string s = lower(subject);
    if (mentions(text, s)) return true;
    std::size_t d = s.size();
    while (d > 0 && digit(s[d - 1])) --d;
    return d > 0 && d < s.size() && s[d - 1] != ' ' && mentions(text, s.substr(0, d) + " " + s.substr(d));
}
std::vector<std::string> keywords(const std::string& text) {
    static const std::set<std::string> drop = {
        "explain", "identify", "describe", "list", "compare", "comparison", "summarise", "summarize", "their",
        "important", "which", "could", "affect", "existing", "tell", "also", "and", "the", "difference", "differences",
        "between", "versus", "vs", "give", "show", "main", "key", "my", "an", "a", "of", "in", "to", "with", "me"};
    std::vector<std::string> out;
    const auto q = search_queries(text);
    if (q.empty()) return out;
    for (const auto& w : tokens(q.front())) if (!drop.count(lower(w))) out.push_back(w);
    return out;
}
std::string join(const std::vector<std::string>& v, const char* sep = " ") {
    std::string out;
    for (const auto& s : v) out += (out.empty() ? "" : sep) + s;
    return out;
}
void add_query(std::vector<std::string>& queries, const std::string& q, std::size_t limit) {
    const std::string bounded = utf8_prefix(q, 200);
    if (queries.size() < limit && query_acceptable(bounded) &&
        std::find(queries.begin(), queries.end(), bounded) == queries.end())
        queries.push_back(bounded);
}
// The one or two words naming a compared thing, read outward from a connector.
bool subject_word(const std::string& w) {
    static const std::set<std::string> no = {
        "compare", "comparing", "comparison", "between", "the", "a", "an", "of", "and", "with", "to", "vs", "versus",
        "please", "nanshe", "latest", "current", "newest", "their", "its", "what", "which", "is", "are", "difference",
        "differences", "explain", "identify", "describe", "how", "do", "does", "should", "i", "use", "or", "can", "you",
        "contrast", "differ", "differs", "compares", "compared", "from", "against", "than", "pros", "cons", "advantages",
        "disadvantages", "tradeoffs", "trade-offs", "in", "for", "on", "between", "it", "they", "them", "one", "two",
        "my", "me", "we", "would", "could", "will", "also", "both", "some", "any"};
    return !no.count(lower(w));
}
std::vector<std::string> parts(const std::string& question) {
    static const char* const breaks[] = {"?", ";", ", and ", ", then ", " and also ", ". Also ", ". Then "};
    std::vector<std::string> out{question};
    for (const char* b : breaks) {
        std::vector<std::string> next;
        for (const auto& piece : out) {
            std::size_t from = 0;
            for (std::size_t at = piece.find(b); at != std::string::npos; at = piece.find(b, from)) {
                next.push_back(piece.substr(from, at - from));
                from = at + std::string(b).size();
            }
            next.push_back(piece.substr(from));
        }
        out = next;
    }
    std::vector<std::string> meaningful;
    for (const auto& p : out) if (keywords(p).size() >= 2) meaningful.push_back(p);
    return meaningful;
}
std::vector<std::string> sentences(const std::string& text) {
    std::vector<std::string> out;
    std::string cur;
    for (std::size_t i = 0; i <= text.size() && out.size() < 600; ++i) {
        const char c = i < text.size() ? text[i] : '\n';
        if (c != '\n') cur.push_back(c);
        const bool stop = c == '\n' || ((c == '.' || c == '!' || c == '?') && (i + 1 >= text.size() || text[i + 1] == ' '));
        if (!stop && cur.size() < 400) continue;
        const auto a = cur.find_first_not_of(' ');
        if (a != std::string::npos && cur.size() - a >= 20) out.push_back(cur.substr(a));
        cur.clear();
    }
    return out;
}
std::string dotted_version(const std::string& s) {
    for (const auto& w : tokens(s)) {
        std::string v = !w.empty() && (w[0] == 'v' || w[0] == 'V') ? w.substr(1) : w;
        if (v.size() < 3 || !digit(v[0])) continue;
        bool dot = false, ok = true;
        for (const char c : v) { dot = dot || c == '.'; ok = ok && (digit(c) || c == '.'); }
        if (ok && dot) return v;
    }
    return {};
}
std::string year(const std::string& s) {
    for (const auto& w : tokens(s))
        if (w.size() == 4 && (w.compare(0, 2, "19") == 0 || w.compare(0, 2, "20") == 0) && digit(w[2]) && digit(w[3])) return w;
    return {};
}
bool any_of(const std::string& text, std::initializer_list<const char*> list) {
    for (const char* p : list) if (mentions(text, p)) return true;
    return false;
}
bool known_aspect(const std::string& phrase) {
    static const char* const stems[] = {"render", "input", "api", "compatib", "migrat", "audio", "perform", "licen", "platform"};
    const std::string l = lower(phrase);
    for (const char* s : stems) if (mentions(l, s) || l.rfind(s, 0) == 0) return true;
    return false;
}
// Words of one sentence, with "," and ":" kept as words of their own.
std::vector<std::vector<std::string>> clauses(const std::string& question) {
    std::vector<std::vector<std::string>> out(1);
    std::size_t from = 0;
    auto flush = [&](std::size_t to) {
        for (auto& w : tokens(question.substr(from, to - from))) out.back().push_back(w);
    };
    for (std::size_t i = 0; i < question.size(); ++i) {
        const char c = question[i];
        const bool space_after = i + 1 >= question.size() || question[i + 1] == ' ' || question[i + 1] == '\n';
        const bool stop = c == '?' || c == '!' || c == ';' || c == '\n' || (c == '.' && space_after);
        if (!stop && c != ',' && c != ':') continue;
        // "vs. SDL3" is one sentence.
        const bool abbreviation = c == '.' && i >= 2 && lower(question.substr(i - 2, 2)) == "vs";
        flush(i);
        from = i + 1;
        if (abbreviation) continue;
        if (stop) out.emplace_back();
        else out.back().push_back(std::string(1, c));
    }
    flush(question.size());
    return out;
}
bool punct(const std::string& w) { return w == "," || w == ":"; }
struct Comparison {
    std::vector<std::string> subjects, aspects;
    std::string form;
    bool pros_cons = false;
};
// Splits words[from, to) at commas, "and", "or" and "as well as" into short noun phrases.
std::vector<std::string> aspect_list(const std::vector<std::string>& w, std::size_t from, std::size_t to) {
    static const std::set<std::string> verb = {"explain", "identify", "describe", "which", "what", "how", "tell", "list",
                                               "give", "show", "summarise", "summarize", "whether", "if", "then", "please",
                                               "compare", "decide", "recommend"};
    static const std::set<std::string> article = {"the", "their", "its", "a", "an"};
    std::vector<std::string> out, words;
    bool open = true;
    auto close = [&]() {
        while (!words.empty() && article.count(lower(words.front()))) words.erase(words.begin());
        if (words.empty()) return;
        if (words.size() > 4 || verb.count(lower(words.front()))) { open = false; words.clear(); return; }   // a sentence, not a list
        const std::string phrase = utf8_prefix(join(words), 60);
        if (std::find(out.begin(), out.end(), phrase) == out.end() && out.size() < 12) out.push_back(phrase);
        words.clear();
    };
    for (std::size_t i = from; i < to && i < w.size() && open; ++i) {
        const std::string l = lower(w[i]);
        if (l == "as" && i + 2 < to && lower(w[i + 1]) == "well" && lower(w[i + 2]) == "as") { close(); i += 2; }
        else if (l == "and" || l == "or" || punct(w[i])) close();
        else words.push_back(w[i]);
    }
    if (open) close();
    return out;
}
bool is_seq(const std::vector<std::string>& l, std::size_t at, std::initializer_list<const char*> seq) {
    for (const char* s : seq) { if (at >= l.size() || l[at] != s) return false; ++at; }
    return true;
}
Comparison comparison_in(const std::vector<std::string>& w) {
    Comparison out;
    std::vector<std::string> l;
    for (const auto& x : w) l.push_back(lower(x));
    const std::size_t n = w.size();
    for (std::size_t i = 0; i < n; ++i)
        if (is_seq(l, i, {"pros", "and", "cons"}) || is_seq(l, i, {"advantages", "and", "disadvantages"}) ||
            l[i] == "tradeoffs" || l[i] == "trade-offs")
            out.pros_cons = true;
    auto is = [&](std::size_t i, std::initializer_list<const char*> list) {
        if (i < n) for (const char* s : list) if (l[i] == s) return true;
        return false;
    };
    // The one or two words left of `end` and right of `begin` name the two things.
    std::size_t b_end = 0;
    auto take = [&](std::size_t a_end, std::size_t b_begin) {
        std::string a, b;
        for (std::size_t k = a_end; k-- > 0 && a_end - k <= 2;) {
            if (punct(w[k]) || !subject_word(w[k])) break;
            a = a.empty() ? w[k] : w[k] + " " + a;
        }
        std::size_t k = b_begin;
        while (k < n && !punct(w[k]) && !subject_word(w[k]) && k < b_begin + 3) ++k;
        if (k < n && !punct(w[k]) && subject_word(w[k])) {
            b = w[k++];
            if (a.find(' ') != std::string::npos && k < n && !punct(w[k]) && subject_word(w[k]) &&
                ((w[k][0] >= 'A' && w[k][0] <= 'Z') || digit(w[k][0])))
                b += " " + w[k++];
        }
        auto number = [](const std::string& s) { return s.find_first_not_of("0123456789") == std::string::npos; };
        if (a.empty() || b.empty() || lower(a) == lower(b) || (number(a) && number(b))) return false;
        out.subjects = {a, b};
        b_end = k;
        return true;
    };
    // First connector within a few words after `from`.
    auto connector = [&](std::size_t from, std::initializer_list<const char*> list) {
        for (std::size_t k = from + 1; k < n && k < from + 6 && !punct(w[k]); ++k) if (is(k, list)) return k;
        return std::size_t{0};
    };
    // Aspects listed before the two things: "differences in x, y and z between A and B".
    auto leading = [&](std::size_t marker) {
        for (std::size_t i = 0; i < marker; ++i) {
            std::size_t from = 0;
            if (is(i, {"compare", "comparing"})) from = i + 1;
            else if (is(i, {"differences", "difference", "comparison"}) && is(i + 1, {"in", "of"})) from = i + 2;
            if (!from || from >= marker) continue;
            auto list = aspect_list(w, from, marker);
            if (list.size() >= 2 && !out.pros_cons) return list;
        }
        return std::vector<std::string>{};
    };
    std::size_t marker = 0;
    for (std::size_t i = 1; i < n && out.subjects.empty(); ++i)
        if (is(i, {"vs", "vs.", "versus"}) && take(i, i + 1)) out.form = "versus";
    for (std::size_t i = 0; i < n && out.subjects.empty(); ++i)
        if (l[i] == "between") {
            const std::size_t k = connector(i, {"and", "or"});
            if (k && take(k, k + 1)) { out.form = "between"; marker = i; }
        }
    for (std::size_t i = 2; i < n && out.subjects.empty(); ++i) {
        if (!is(i, {"differ", "differs", "compare", "compares"})) continue;
        bool how = false;
        for (std::size_t k = 0; k < i; ++k) how = how || l[k] == "how";
        if (!how) continue;
        if (is(i + 1, {"from", "to", "with", "against"}) && take(i, i + 2)) out.form = "how-differ";
        else {
            for (std::size_t k = i; k-- > 1 && i - k <= 4;)
                if (is(k, {"and", "or"}) && take(k, k + 1) && b_end == i) { out.form = "how-differ"; ++b_end; break; }
            if (out.form.empty()) out.subjects.clear();
        }
    }
    for (std::size_t i = 1; i + 1 < n && out.subjects.empty(); ++i)
        if (l[i] == "compared" && is(i + 1, {"to", "with", "against"}) && take(i, i + 2)) out.form = "compared-to";
    for (std::size_t i = 0; i < n && out.subjects.empty(); ++i) {
        if (!(is_seq(l, i, {"pros", "and", "cons"}) || is_seq(l, i, {"advantages", "and", "disadvantages"}) ||
              l[i] == "tradeoffs" || l[i] == "trade-offs"))
            continue;
        const std::size_t after = i + (l[i] == "pros" || l[i] == "advantages" ? 3 : 1);
        if (!is(after, {"of", "for"})) continue;
        const std::size_t k = connector(after, {"and", "or"});
        if (k && take(k, k + 1)) out.form = "pros-cons";
    }
    for (std::size_t i = 0; i < n && out.subjects.empty(); ++i) {
        if (!is(i, {"compare", "comparing", "comparison"})) continue;
        const std::size_t start = is_seq(l, i + 1, {"and", "contrast"}) ? i + 2 : i;
        // "compare the performance and licensing of A and B": the things follow "of".
        for (std::size_t k = start + 2; k < n && k < start + 14 && out.subjects.empty(); ++k)
            if (l[k] == "of" && !leading(k).empty()) {
                const std::size_t j = connector(k, {"and", "with"});
                if (j && take(j, j + 1)) { out.form = "compare"; marker = k; }
            }
        if (!out.subjects.empty()) break;
        for (std::size_t k = start + 2; k < n && k < start + 6; ++k)
            if (is(k, {"and", "with", "to", "against"})) {
                if (take(k, k + 1)) out.form = "compare";
                break;
            }
    }
    if (out.subjects.empty()) return out;

    // Aspects listed after the two things.
    std::size_t at = b_end;
    while (is(at, {"differ", "differs", "compare", "compares"})) ++at;
    bool named = false, opened = true;
    std::size_t skip = 0;
    if (is_seq(l, at, {"in", "terms", "of"})) { skip = 3; named = true; }
    else if (is_seq(l, at, {"with", "respect", "to"})) { skip = 3; named = true; }
    else if (is_seq(l, at, {"when", "it", "comes", "to"})) { skip = 4; named = true; }
    else if (is(at, {"regarding", "concerning"})) { skip = 1; named = true; }
    else if (is(at, {"in", "across", "on", "for", ":"})) skip = 1;
    else opened = false;
    if (opened) {
        auto list = aspect_list(w, at + skip, n);
        if (list.size() >= 2 || (list.size() == 1 && (named || known_aspect(list[0])))) out.aspects = list;
    }
    if (out.aspects.empty() && marker) out.aspects = leading(marker);
    return out;
}
Comparison parse_comparison(const std::string& question) {
    for (const auto& clause : clauses(question)) {
        Comparison c = comparison_in(clause);
        if (!c.subjects.empty()) return c;
    }
    return {};
}
struct Page { Citation cite; std::string title, requested; std::vector<std::string> lines; };

std::vector<std::string> aspect_cues(const std::string& phrase) {
    static const std::pair<const char*, std::vector<const char*>> known[] = {
        {"render", {"render", "draw", "drawing", "graphics", "gpu"}},
        {"input", {"input", "keyboard", "mouse", "gamepad", "joystick", "controller"}},
        {"api", {"api", "compatib", "renamed", "removed", "replaced"}},
        {"compatib", {"compatib", "renamed", "removed", "replaced"}},
        {"migrat", {"migrat", "upgrade", "upgrading", "porting"}},
        {"audio", {"audio", "sound", "mixing"}},
        {"perform", {"performance", "faster", "slower", "speed", "benchmark"}},
        {"licen", {"licen"}},
        {"platform", {"platform", "windows", "linux", "macos", "android"}}};
    static const std::set<std::string> generic = {"handling", "requirements", "requirement", "changes", "support", "features"};
    const std::string l = lower(phrase);
    std::vector<std::string> cues;
    for (const auto& k : known)
        if (mentions(l, k.first) || l.rfind(k.first, 0) == 0)
            for (const char* cue : k.second)
                if (std::find(cues.begin(), cues.end(), cue) == cues.end()) cues.push_back(cue);
    if (cues.empty())
        for (const auto& w : tokens(l)) if (!generic.count(w) && w.size() > 2) cues.push_back(w);
    if (cues.empty()) cues.push_back(l);
    return cues;
}

// Which subject a sentence is about: exactly one of them named in it, else in the title.
std::string subject_of(const std::string& line, const std::string& title, const std::vector<std::string>& subjects) {
    for (const std::string* where : {&line, &title}) {
        std::string found;
        unsigned n = 0;
        for (const auto& s : subjects) if (names_subject(*where, s)) { found = s; ++n; }
        if (n == 1) return found;
    }
    return {};
}
std::vector<Conflict> disagreements(const std::vector<Page>& pages, const std::vector<std::string>& subjects) {
    std::vector<Conflict> all;
    auto claim = [&](const std::string& topic, const Page& p, const std::string& value, const std::string& line) {
        auto it = std::find_if(all.begin(), all.end(), [&](const Conflict& c) { return c.topic == topic; });
        if (it == all.end()) { all.push_back({topic, {}}); it = all.end() - 1; }
        for (const auto& c : it->claims) if (c.source == p.cite.number) return;   // first statement per source
        it->claims.push_back({p.cite.number, value, utf8_prefix(line, kMaxQuote)});
    };
    for (const auto& p : pages) {
        const std::string title = lower(p.title);
        for (const auto& line : p.lines) {
            const std::string l = lower(line);
            std::string subject = subject_of(l, title, subjects);
            if (subject.empty() && subjects.empty()) subject = "the topic";
            if (!subject.empty() && any_of(l, {"latest", "stable", "current"}) && any_of(l, {"release", "version"})) {
                const std::string v = dotted_version(l);
                if (!v.empty()) claim("latest version of " + subject, p, v, line);
            }
            if (!subject.empty() && any_of(l, {"first released", "initial release"})) {
                const std::string y = year(l);
                if (!y.empty()) claim("first release year of " + subject, p, y, line);
            }
            const bool gone = any_of(l, {"removed", "no longer", "dropped", "deleted"});
            const bool kept = any_of(l, {"still supported", "still available", "still works", "retained", "unchanged", "remains available"});
            if (gone == kept) continue;
            if (subject.empty()) continue;      // "kept in SDL2, removed in SDL3" is a change, not a dispute
            for (const auto& w : tokens(line)) {
                const bool identifier = w.find('_') != std::string::npos || (w.size() > 3 && w.compare(w.size() - 2, 2, "()") == 0);
                if (identifier) claim("status in " + subject + " of " + w, p, gone ? "removed" : "kept", line);
            }
        }
    }
    std::vector<Conflict> out;
    for (auto& c : all) {
        std::set<std::string> values;
        for (const auto& k : c.claims) values.insert(k.value);
        if (values.size() > 1 && out.size() < 4) out.push_back(std::move(c));
    }
    return out;
}
std::vector<Finding> cover(const std::vector<Page>& pages, const Plan& plan) {
    std::vector<Finding> out;
    for (const auto& need : plan.needs) {
        std::vector<std::pair<std::size_t, Quote>> best;          // at most one quote per source
        for (const auto& p : pages) {
            const std::string title = lower(p.title);
            std::size_t top = 0;
            Quote q;
            for (const auto& line : p.lines) {
                const std::string l = lower(line);
                std::size_t hits = 0;
                for (const auto& cue : need.cues) hits += mentions(l, cue) ? 1 : 0;
                if (hits < need.required) continue;
                bool named = false;
                if (!need.about.empty()) named = names_subject(l, need.about);
                else for (const auto& s : plan.subjects) named = named || names_subject(l, s);
                const bool titled = !need.about.empty() ? names_subject(title, need.about) : false;
                bool on_topic = named || titled || plan.subjects.empty();
                for (const auto& s : plan.subjects) if (need.about.empty()) on_topic = on_topic || names_subject(title, s);
                if (!on_topic) continue;
                const std::size_t score = hits * 2 + (named ? 3 : 0) + 1;
                if (score > top) { top = score; q = {p.cite.number, utf8_prefix(line, kMaxQuote)}; }
            }
            if (top) best.emplace_back(top, q);
        }
        std::stable_sort(best.begin(), best.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        Finding f;
        f.need = need.label;
        const std::size_t per_need = plan.needs.size() > 4 ? 2 : 3;
        for (std::size_t i = 0; i < best.size() && i < per_need; ++i) f.quotes.push_back(best[i].second);
        out.push_back(std::move(f));
    }
    return out;
}
bool conflicting(const std::vector<Conflict>& conflicts, const Quote& q) {
    for (const auto& c : conflicts)
        for (const auto& k : c.claims) if (k.source == q.source && k.quote == q.text) return true;
    return false;
}
std::string status_of(const Finding& f, const Need& need, const std::vector<Conflict>& conflicts,
                      const std::vector<std::string>& queries, const Plan& plan) {
    for (const auto& q : f.quotes) if (conflicting(conflicts, q)) return "conflicting";
    if (!f.quotes.empty()) return "supported-by-source";
    // Was anything asked about it? A comparison's "about X" is asked by any search naming X.
    const std::string label = lower(need.label);
    for (const auto& q : queries) {
        const std::string l = lower(q);
        if (!need.about.empty() && names_subject(l, need.about)) return "missing";
        if (need.about.empty() && plan.aspects.empty()) return "missing";
        if (l.find(label) != std::string::npos) return "missing";
    }
    return "not-checked";
}
std::string url_key(const std::string& url) {
    std::string u = url.substr(0, url.find('#'));
    while (!u.empty() && u.back() == '/') u.pop_back();
    const auto path = u.find('/', 8);
    return lower(u.substr(0, path)) + (path == std::string::npos ? "" : u.substr(path));
}
} // namespace

std::string without_citation_marks(const std::string& text) {
    std::string out(text);
    for (std::size_t open = out.find('['); open != std::string::npos; open = out.find('[', open + 1)) {
        std::size_t k = open + 1;
        while (k < out.size() && digit(out[k])) ++k;
        if (k > open + 1 && k < out.size() && out[k] == ']') { out[open] = '('; out[k] = ')'; }
    }
    return out;
}
Plan plan_investigation(const std::string& question) {
    Plan plan;
    if (question.size() > 1024 || !https_urls(question).empty()) return plan;
    const Comparison comparison = parse_comparison(question);
    plan.subjects = comparison.subjects;
    plan.form = comparison.form;
    const std::string l = lower(question);
    if (!plan.subjects.empty()) {
        plan.composite = true;
        const std::string a = plan.subjects[0], b = plan.subjects[1];
        for (const auto& s : plan.subjects) {
            add_query(plan.queries, s, kMaxInitialQueries);
            plan.needs.push_back({"about " + s, s, {lower(s)}, 0, s + " documentation"});
        }
        auto listed = comparison.aspects;
        if (!listed.empty()) {
            if (listed.size() > kMaxAspects) {
                plan.over_limit.assign(listed.begin() + static_cast<std::ptrdiff_t>(kMaxAspects), listed.end());
                listed.resize(kMaxAspects);
            }
            plan.aspects = listed;
            // Three or more aspects: every search is an aspect search (they find both subjects).
            if (listed.size() >= 3) plan.queries.clear();
            for (const auto& phrase : listed) {
                plan.needs.push_back({phrase, "", aspect_cues(phrase), 1, b + " " + phrase});
                add_query(plan.queries, a + " " + b + " " + phrase, kMaxInitialQueries);
            }
            return plan;
        }
        if (comparison.pros_cons) {
            plan.implicit_aspects = true;
            plan.needs.push_back({"advantages", "", {"advantage", "benefit", "faster", "easier", "simpler", "supports", "better", "improved"},
                                  1, b + " advantages"});
            add_query(plan.queries, a + " " + b + " advantages", kMaxInitialQueries);
            plan.needs.push_back({"drawbacks", "", {"drawback", "disadvantage", "limitation", "slower", "harder", "lacks", "deprecated", "worse"},
                                  1, b + " limitations"});
            add_query(plan.queries, a + " " + b + " limitations", kMaxInitialQueries);
            return plan;
        }
        const bool api = mentions(l, "api");
        const bool migrate = any_of(l, {"affect", "migrat", "port", "upgrade", "upgrading", "existing", "breaking", "switch"});
        auto aspect = [&](const std::string& label, std::vector<std::string> cues, const std::string& query, const std::string& retry) {
            plan.implicit_aspects = true;
            plan.needs.push_back({label, "", std::move(cues), 1, retry});
            add_query(plan.queries, query, kMaxInitialQueries);
        };
        if (api || (!migrate && mentions(l, "differ")))
            aspect(api ? "API differences" : "differences",
                   {"api", "function", "renamed", "removed", "replaced", "changed", "differ", "differences", "instead"},
                   a + " " + b + (api ? " API differences" : " differences"), b + " API changes");
        if (migrate)
            aspect("migration impact",
                   {"migrat", "upgrade", "porting", "renamed", "removed", "replaced", "must", "breaking", "no longer", "existing"},
                   a + " to " + b + " migration", b + " migration guide");
        if (mentions(l, "performance") || mentions(l, "faster"))
            aspect("performance", {"performance", "faster", "slower", "speed", "benchmark"}, a + " " + b + " performance", b + " performance");
        if (mentions(l, "licen"))
            aspect("licensing", {"licen"}, a + " " + b + " licence", b + " license");
        if (plan.needs.size() == plan.subjects.size())
            aspect("differences", {"differ", "differences", "unlike", "instead", "changed", "compared"}, a + " vs " + b, a + " " + b + " comparison");
        return plan;
    }
    const auto pieces = parts(question);
    if (pieces.size() < 2) return plan;
    plan.composite = true;
    for (std::size_t i = 0; i < pieces.size() && plan.needs.size() < 3; ++i) {
        const auto keys = keywords(pieces[i]);
        std::vector<std::string> cues;
        for (const auto& k : keys) cues.push_back(lower(k));
        const std::string query = join(keys);
        add_query(plan.queries, query, kMaxInitialQueries);
        plan.needs.push_back({utf8_prefix(query, 60), "", cues, std::min<std::size_t>(2, cues.size()), query + " documentation"});
    }
    return plan;
}

Investigation run_investigation(ResearchSession& session, const std::string& question, bool online,
                                const std::atomic<bool>& cancelled, const ProgressFn& progress,
                                std::chrono::steady_clock::time_point soft_end) {
    using Clock = std::chrono::steady_clock;
    Investigation out;
    out.plan = plan_investigation(question);
    auto note = [&](const std::string& s) { if (progress) progress(s); };
    auto finish = [&](AutoStatus status, const std::string& why) {
        out.status = status;
        out.explanation = why;
        if (status == AutoStatus::Cancelled) { out.sources.clear(); out.findings.clear(); out.conflicts.clear(); out.coverage.clear(); out.selection.clear(); }
        return out;
    };
    if (!online) return finish(AutoStatus::Offline, "online access is OFF, so nothing was sent anywhere");
    if (!out.plan.composite || out.plan.queries.empty()) return finish(AutoStatus::NoResults, "the question has no parts to investigate");

    std::vector<Page> pages;
    std::set<std::string> seen_urls, seen_content, topics;
    for (const auto& n : out.plan.needs) for (const auto& c : n.cues) topics.insert(c);
    for (const auto& s : out.plan.subjects) topics.insert(lower(s));
    bool searched = false;
    std::string search_error;
    std::vector<Selection> seen;                 // one per address, first decision stands
    auto decide = [&](const std::string& url, const std::string& reason, bool selected) -> Selection* {
        for (auto& s : seen) if (url_key(s.url) == url_key(url)) { s.reason = reason; s.selected = selected; return &s; }
        return nullptr;
    };
    unsigned pass_number = 0;
    auto hinted = [&](const std::string& text) {
        std::vector<std::string> out_labels;
        for (const auto& n : out.plan.needs) {
            if (!n.about.empty()) continue;
            for (const auto& cue : n.cues) if (mentions(text, cue)) { out_labels.push_back(n.label); break; }
        }
        return out_labels;
    };

    // One pass: search every query, then read the best unseen results in batches of three.
    auto pass = [&](const std::vector<std::string>& queries, std::size_t source_limit, Clock::time_point end,
                    std::vector<std::string>& issued) -> bool {
        ++pass_number;
        struct Candidate { std::string url, title; std::size_t terms; std::vector<std::string> aspects; };
        std::vector<std::vector<Candidate>> picks;   // per query
        for (const auto& q : queries) {
            if (cancelled.load()) return false;
            if (Clock::now() >= end) { out.time_limited = true; break; }
            note("searching " + (session.provider() ? session.provider()->id() : std::string("?")) + " for \"" + q + "\"");
            issued.push_back(q);
            const SearchOutcome s = session.search(q, 8, cancelled);
            if (cancelled.load()) return false;
            if (!s.ok) {
                search_error = s.category + (s.detail.empty() ? "" : " - " + s.detail);
                out.failures.push_back("search \"" + q + "\": " + search_error);
                if (s.category == "offline" || s.category == "no-provider" || s.category == "provider-not-configured") break;
                continue;
            }
            searched = true;
            picks.emplace_back();
            const auto terms = tokens(lower(q));
            for (const auto& result : s.results) {
                ++out.candidates;
                const std::string title = lower(result.title), snippet = lower(result.snippet);
                std::size_t score = 0;
                for (const auto& t : terms) score += (names_subject(title, t) ? 3 : 0) + (names_subject(snippet, t) ? 1 : 0);
                const bool known = std::any_of(seen.begin(), seen.end(),
                                               [&](const Selection& c) { return url_key(c.url) == url_key(result.url); });
                if (!known && seen.size() < 64)
                    seen.push_back({result.url, result.title, false,
                                    !result.fetchable ? "not-fetchable" : (score ? "source-budget" : "no-query-term"),
                                    0, pass_number, score, hinted(title + " " + snippet)});
                if (result.fetchable && score) picks.back().push_back({result.url, result.title, score, hinted(title + " " + snippet)});
            }
        }
        // First every query contributes its best candidate, then the remaining places go to
        // whatever hints at parts not yet hinted at, then to the closer query match.
        std::vector<std::string> urls, titles;
        std::set<std::string> aimed;
        auto gain = [&](const Candidate& c) {
            std::size_t n = 0;
            for (const auto& label : c.aspects) n += !aimed.count(label);
            return n;
        };
        auto take = [&](std::vector<Candidate>& list) {
            while (!list.empty()) {
                auto best = list.begin();
                for (auto it = list.begin(); it != list.end(); ++it)
                    if (gain(*it) > gain(*best) || (gain(*it) == gain(*best) && it->terms > best->terms)) best = it;
                const Candidate chosen = *best;
                list.erase(best);
                if (!seen_urls.insert(url_key(chosen.url)).second) { ++out.duplicates; continue; }
                urls.push_back(chosen.url);
                titles.push_back(chosen.title);
                aimed.insert(chosen.aspects.begin(), chosen.aspects.end());
                if (Selection* s = decide(chosen.url, "time-limit", false)) s->pass = pass_number;   // until read
                return;
            }
        };
        for (bool more = true; more && urls.size() < source_limit;) {
            more = false;
            for (auto& list : picks) {
                if (urls.size() >= source_limit || list.empty()) continue;
                take(list);
                more = true;
            }
        }
        for (std::size_t from = 0; from < urls.size(); from += 3) {
            if (cancelled.load()) return false;
            if (Clock::now() >= end) { out.time_limited = true; break; }
            const std::size_t to = std::min(urls.size(), from + 3);
            note("reading " + std::to_string(to - from) + " pages");
            const ReadOutcome r = session.read({urls.begin() + static_cast<std::ptrdiff_t>(from), urls.begin() + static_cast<std::ptrdiff_t>(to)},
                                               {titles.begin() + static_cast<std::ptrdiff_t>(from), titles.begin() + static_cast<std::ptrdiff_t>(to)},
                                               cancelled);
            out.failures.insert(out.failures.end(), r.failures.begin(), r.failures.end());
            if (cancelled.load()) return false;
            for (std::size_t k = from; k < to; ++k)                                          // until seen below
                if (Selection* c = decide(urls[k], "read-failed", false)) c->fetch = "attempted";
            for (const unsigned n : r.added) {
                for (const auto& s : session.sources()) {
                    if (s.number != n) continue;
                    // Which requested address this is (redirects change the final one).
                    std::string requested = s.final_url;
                    for (std::size_t k = from; k < to; ++k)
                        if (url_key(urls[k]) == url_key(s.final_url) || url_key(urls[k]) == url_key(s.requested_url)) requested = urls[k];
                    for (auto& c : seen) if (url_key(c.url) == url_key(requested)) c.fetch = "fetched";
                    // Same bytes, or two addresses that redirected to one page: one source.
                    if (!seen_content.insert(s.digest_hex).second ||
                        std::any_of(pages.begin(), pages.end(), [&](const Page& p) { return url_key(p.cite.url) == url_key(s.final_url); })) {
                        ++out.duplicates;
                        decide(requested, "duplicate-content", false);
                        continue;
                    }
                    Page p;
                    p.title = s.title.empty() ? s.host : s.title;
                    const std::string clean = sanitize_for_model(s.text), all = lower(p.title + " " + clean);
                    bool relevant = false;
                    for (const auto& t : topics) relevant = relevant || names_subject(all, t);
                    if (!relevant) { decide(requested, "off-topic", false); continue; }
                    p.lines = sentences(without_citation_marks(clean));
                    // A copy with different markup adds no statement of its own.
                    if (p.lines.size() >= 2 && std::any_of(pages.begin(), pages.end(), [&](const Page& other) {
                            return std::all_of(p.lines.begin(), p.lines.end(), [&](const std::string& line) {
                                return std::find(other.lines.begin(), other.lines.end(), line) != other.lines.end();
                            });
                        })) {
                        ++out.duplicates;
                        decide(requested, "duplicate-text", false);
                        continue;
                    }
                    p.requested = requested;
                    decide(requested, "no-subquestion-match", true);
                    p.cite.number = static_cast<unsigned>(pages.size() + 1);
                    p.cite.title = p.title;
                    p.cite.url = s.final_url;
                    p.cite.fetched_utc = s.fetched_utc;
                    p.cite.digest_hex = s.digest_hex;
                    p.cite.injection_warning = s.injection_warning;
                    p.cite.truncated = s.truncated;
                    note("source [" + std::to_string(p.cite.number) + "] " + p.title);
                    pages.push_back(std::move(p));
                }
            }
        }
        return true;
    };

    if (!pass(out.plan.queries, kMaxInitialSources, soft_end, out.queries)) return finish(AutoStatus::Cancelled, "research cancelled");
    out.findings = cover(pages, out.plan);
    out.conflicts = disagreements(pages, out.plan.subjects);

    // At most one follow-up, only for a gap or a disagreement.
    std::vector<std::string> follow, reasons;
    const auto already = [&](const std::string& q) { return std::find(out.queries.begin(), out.queries.end(), q) != out.queries.end(); };
    auto want = [&](const std::string& q) { if (!already(q)) add_query(follow, q, kMaxFollowUpQueries); };
    for (std::size_t i = 0; i < out.findings.size(); ++i)
        out.coverage.push_back({out.findings[i].need,
                                status_of(out.findings[i], out.plan.needs[i], out.conflicts, out.queries, out.plan), {}, {}, {}});
    // Priority: uncovered parts of the question in the order asked, then uncovered subjects,
    // then disagreements.
    for (const bool subject_needs : {false, true})
        for (std::size_t i = 0; i < out.findings.size(); ++i)
            if (out.findings[i].quotes.empty() && out.plan.needs[i].about.empty() != subject_needs &&
                follow.size() < kMaxFollowUpQueries) {
                want(out.plan.needs[i].follow_up);
                reasons.push_back("missing: " + out.findings[i].need);
            }
    for (const auto& c : out.conflicts) {
        const auto of = c.topic.find(" of ");
        if (of == std::string::npos) continue;
        const std::string what = c.topic.substr(of + 4);
        if (c.topic.compare(0, 10, "status in ") == 0)
            want(c.topic.substr(10, of - 10) + " " + what.substr(0, what.find('(')) + " removed");
        else want(what + " latest stable release");
        reasons.push_back("disagreement: " + c.topic);
    }
    if (!follow.empty() && searched) {
        const auto now = Clock::now();
        if (now >= soft_end) out.time_limited = true;
        else {
            out.follow_up_reason = join(reasons, "; ");
            note("follow-up retrieval");
            if (!pass(follow, kMaxFollowUpSources, now + (soft_end - now) / 2, out.follow_up_queries))
                return finish(AutoStatus::Cancelled, "research cancelled");
            out.findings = cover(pages, out.plan);
            out.conflicts = disagreements(pages, out.plan.subjects);
        }
    }

    const bool nothing_read = std::none_of(seen.begin(), seen.end(), [](const Selection& c) { return c.fetch == "fetched"; });
    auto cut_short = [&](const Need& need) {
        if (!out.time_limited) return false;
        if (nothing_read) return true;
        return std::any_of(seen.begin(), seen.end(), [&](const Selection& c) {
            if (c.reason != "time-limit") return false;
            if (!need.about.empty()) return names_subject(lower(c.title), need.about);
            return std::find(c.aspects.begin(), c.aspects.end(), need.label) != c.aspects.end();
        });
    };
    std::vector<std::string> asked = out.queries;
    asked.insert(asked.end(), out.follow_up_queries.begin(), out.follow_up_queries.end());
    for (std::size_t i = 0; i < out.findings.size(); ++i) {
        auto& row = out.coverage[i];
        row.after = status_of(out.findings[i], out.plan.needs[i], out.conflicts, asked, out.plan);
        if (row.after == "missing" && cut_short(out.plan.needs[i])) row.after = "not-checked";
        row.origin = !out.plan.needs[i].about.empty() ? "subject" : (out.plan.implicit_aspects ? "implicit" : "asked");
        for (const auto& q : out.findings[i].quotes) {
            row.sources.push_back(q.source);
            const std::string l = lower(q.text);
            for (const auto& subject : out.plan.subjects)
                if (names_subject(l, subject) && std::find(row.subjects.begin(), row.subjects.end(), subject) == row.subjects.end())
                    row.subjects.push_back(subject);
        }
    }
    for (const auto& phrase : out.plan.over_limit) out.coverage.push_back({phrase, "not-checked", "not-checked", {}, {}});

    // Keep only what is quoted; a source's passage is its quoted lines.
    // Every quoted source gets a share of the byte budget, so no citation is left without one.
    std::set<unsigned> quoted_sources;
    for (const auto& c : out.conflicts) for (const auto& k : c.claims) quoted_sources.insert(k.source);
    for (const auto& f : out.findings) for (const auto& q : f.quotes) quoted_sources.insert(q.source);
    std::size_t waiting = quoted_sources.size();
    for (auto& p : pages) {
        std::vector<std::string> quoted;
        auto keep = [&](unsigned n, const std::string& text) {
            if (n == p.cite.number && std::find(quoted.begin(), quoted.end(), text) == quoted.end()) quoted.push_back(text);
        };
        for (const auto& c : out.conflicts) for (const auto& k : c.claims) keep(k.source, k.quote);
        for (const auto& f : out.findings) for (const auto& q : f.quotes) keep(q.source, q.text);
        const std::size_t room = kMaxEvidenceBytes - out.evidence_bytes;
        p.cite.passage = utf8_prefix(join(quoted), std::min<std::size_t>(1100, waiting ? room / waiting : 0));
        if (!quoted.empty() && waiting) --waiting;
        p.cite.excerpt_clipped = join(quoted).size() > p.cite.passage.size();
        out.evidence_bytes += p.cite.passage.size();
        if (Selection* c = decide(p.requested, quoted.empty() ? "no-subquestion-match" : "cited",
                                  !p.cite.passage.empty())) {
            if (c->selected) {
                c->source = p.cite.number;
                c->aspects.clear();
                for (std::size_t i = 0; i < out.findings.size(); ++i)
                    for (const auto& q : out.findings[i].quotes)
                        if (q.source == p.cite.number) { c->aspects.push_back(out.findings[i].need); break; }
            }
        }
        if (!p.cite.passage.empty()) out.sources.push_back(p.cite);
    }
    // Cited first, then why others were not used; bounded.
    std::stable_sort(seen.begin(), seen.end(), [](const Selection& a, const Selection& b) {
        const auto rank = [](const Selection& c) { return c.reason == "cited" ? 0 : (c.reason == "source-budget" || c.reason == "no-query-term" ? 2 : 1); };
        return rank(a) < rank(b);
    });
    for (const auto& c : seen) {
        out.fetched += c.fetch == "fetched";
        out.attempted_failed += c.fetch == "attempted";
        out.not_attempted += c.reason == "time-limit";
    }
    if (seen.size() > kMaxSelectionRecords) {
        out.selection_omitted = seen.size() - kMaxSelectionRecords;
        seen.resize(kMaxSelectionRecords);
    }
    out.selection = std::move(seen);
    if (out.sources.empty()) {
        if (!searched) return finish(AutoStatus::SearchFailed, search_error.empty() && out.time_limited
                                         ? "the time limit was reached before any search" : "no search completed (" + search_error + ")");
        return finish(pages.empty() && out.failures.empty() ? AutoStatus::NoResults : AutoStatus::InsufficientEvidence,
                      "nothing retrieved covers the question, so there is nothing to compare or cite");
    }
    return finish(AutoStatus::Extracts, "evidence assembled from keyword-matched passages; statements are not fact-verified");
}
} // namespace nanshe::research
