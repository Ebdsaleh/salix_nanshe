// CP7/10: offline per-hop redirect revalidation. Scripted transport, resolver and
// clock only: no sockets, DNS, TLS or files. See ScriptedRedirect.h for the limit of
// what scripted evidence can prove.
#include "ScriptedRedirect.h"
#include <datapacket/RedirectPolicy.h>
#include <functional>
#include <iostream>
#include <set>
using namespace redirect_harness;

namespace {
using Fn = std::function<bool()>;
struct Case { const char* name; Fn fn; };

bool canon(const std::string& in, const std::string& want) {
    std::string out; return canonicalise_https_url(in, out) && out == want;
}
bool canon_bad(const std::string& in) { std::string out; return !canonicalise_https_url(in, out) && out.empty(); }
bool loc(const std::string& l, LocationVerdict v, const std::string& want = "") {
    std::string next;
    return resolve_redirect_target(A, l, next) == v && (v != LocationVerdict::Ok || next == want) &&
           (v == LocationVerdict::Ok || next.empty());
}
// Walk must fail with `f`, leave no hops, and close every connection it opened.
bool refused(const Walk& w, const Rig& r, RedirectFailure f) {
    return !w.ok && w.failure == f && w.info.hops.empty() && r.tr.opens == r.tr.closes;
}

// ---- policy ---------------------------------------------------------------------
std::vector<Case> policy_cases() { return {
    {"policy_redirect_status_set", [] {
        for (unsigned s : {301u, 302u, 303u, 307u, 308u}) if (!is_redirect_status(static_cast<std::uint16_t>(s))) return false;
        for (unsigned s : {0u, 200u, 201u, 204u, 300u, 304u, 305u, 306u, 309u, 400u, 404u, 500u})
            if (is_redirect_status(static_cast<std::uint16_t>(s))) return false;
        return true; }},
    {"policy_canon_host_scheme_case", [] { return canon("HTTPS://Docs.Example.ORG/research", A); }},
    {"policy_canon_empty_path", [] { return canon("https://docs.example.org", "https://docs.example.org/"); }},
    {"policy_canon_query_only_gets_root_path", [] { return canon("https://docs.example.org?a=1", "https://docs.example.org/?a=1"); }},
    {"policy_canon_dot_segments", [] {
        return canon("https://docs.example.org/a/./b/../c", "https://docs.example.org/a/c") &&
               canon("https://docs.example.org/a/..", "https://docs.example.org/") &&
               canon("https://docs.example.org/../../x", "https://docs.example.org/x") &&
               canon("https://docs.example.org/a/b/", "https://docs.example.org/a/b/") &&
               canon("https://docs.example.org/a/b/.", "https://docs.example.org/a/b/"); }},
    {"policy_canon_percent_normalised", [] {
        return canon("https://docs.example.org/%7euser/%41", "https://docs.example.org/~user/A") &&
               canon("https://docs.example.org/a%2fb", "https://docs.example.org/a%2Fb") &&
               canon("https://docs.example.org/%2E%2E/x", "https://docs.example.org/x"); }},
    {"policy_canon_query_preserved", [] { return canon("https://docs.example.org/p?Q=%7e&b=2", "https://docs.example.org/p?Q=~&b=2"); }},
    {"policy_canon_idempotent", [] {
        std::string once, twice;
        return canonicalise_https_url("HTTPS://Docs.Example.ORG/a/../b%7e?x=%41", once) &&
               canonicalise_https_url(once, twice) && once == twice; }},
    {"policy_canon_rejects_hostile_forms", [] {
        return canon_bad("http://docs.example.org/x") && canon_bad("https://user@docs.example.org/x") &&
               canon_bad("https://docs.example.org:443/x") && canon_bad("https://docs.example.org/x#frag") &&
               canon_bad("https://docs.example.org/a b") && canon_bad("https://docs.example.org/%00") &&
               canon_bad("https://docs.example.org/%1F") && canon_bad("https://docs.example.org/%ZZ") &&
               canon_bad("https://docs.example.org/%4") && canon_bad("https://8.8.8.8/x") &&
               canon_bad("https://localhost.local/x") && canon_bad("https://docs.example.org/\\x") &&
               canon_bad("ftp://docs.example.org/x") && canon_bad("") &&
               canon_bad("https://" + std::string(2000, 'a') + ".org/"); }},
    {"policy_loc_absolute_ok", [] { return loc("https://cdn.example.net/object", LocationVerdict::Ok, B); }},
    {"policy_loc_absolute_case_normalised", [] { return loc("HTTPS://CDN.Example.NET/object", LocationVerdict::Ok, B); }},
    {"policy_loc_path_absolute_ok", [] { return loc("/other?x=1", LocationVerdict::Ok, "https://docs.example.org/other?x=1"); }},
    {"policy_loc_path_absolute_dot_segments", [] { return loc("/a/../b", LocationVerdict::Ok, "https://docs.example.org/b"); }},
    {"policy_loc_http_is_downgrade", [] {
        return loc("http://cdn.example.net/object", LocationVerdict::Downgrade) &&
               loc("HTTP://cdn.example.net/object", LocationVerdict::Downgrade); }},
    {"policy_loc_other_schemes", [] {
        return loc("ftp://cdn.example.net/x", LocationVerdict::SchemeNotHttps) &&
               loc("javascript:alert(1)", LocationVerdict::SchemeNotHttps) &&
               loc("mailto:a@b.example.org", LocationVerdict::SchemeNotHttps) &&
               loc("data:text/plain,hi", LocationVerdict::SchemeNotHttps) &&
               loc("file:///etc/passwd", LocationVerdict::SchemeNotHttps) &&
               loc("httpss://cdn.example.net/x", LocationVerdict::SchemeNotHttps); }},
    {"policy_loc_unsupported_references", [] {
        return loc("//cdn.example.net/x", LocationVerdict::Unsupported) &&
               loc("next/page", LocationVerdict::Unsupported) && loc("../up", LocationVerdict::Unsupported) &&
               loc("?q=1", LocationVerdict::Unsupported) && loc("page.html", LocationVerdict::Unsupported); }},
    {"policy_loc_empty_and_oversized", [] {
        return loc("", LocationVerdict::Empty) &&
               loc("https://cdn.example.net/" + std::string(MaxLocationBytes, 'a'), LocationVerdict::TooLong); }},
    {"policy_loc_bad_characters", [] {
        return loc("https://cdn.example.net/a b", LocationVerdict::BadCharacters) &&
               loc(std::string("https://cdn.example.net/a\nb"), LocationVerdict::BadCharacters) &&
               loc(std::string("https://cdn.example.net/a\0b", 27), LocationVerdict::BadCharacters) &&
               loc("https://cdn.example.net/a\\b", LocationVerdict::BadCharacters) &&
               loc("https://cdn.example.net/\xC3\xA9", LocationVerdict::BadCharacters) &&
               loc(std::string("https://cdn.example.net/\x7f"), LocationVerdict::BadCharacters); }},
    {"policy_loc_malformed_targets", [] {
        return loc("https://cdn.example.net/x#frag", LocationVerdict::Malformed) &&
               loc("https://user:pw@cdn.example.net/x", LocationVerdict::Malformed) &&
               loc("https://cdn.example.net:8443/x", LocationVerdict::Malformed) &&
               loc("https://8.8.8.8/x", LocationVerdict::Malformed) &&
               loc("https://printer.internal/x", LocationVerdict::Malformed) &&
               loc("https://cdn.example.net/%GG", LocationVerdict::Malformed); }},
}; }

// ---- walker (RedirectingStream) --------------------------------------------------
std::vector<Case> walk_cases() { return {
    {"walk_single_hop_ok", [] {
        Rig r; Rig::two_hop(r); r.final(A); const Walk w = r.walk();
        return w.ok && w.info.hops.size() == 1 && w.info.hops[0].redirect_status == 0 &&
               w.info.hops[0].location.empty() && w.info.http_status == 200 && r.tr.opens == 1; }},
    {"walk_two_hop_cross_host_ok", [] {
        Rig r; Rig::two_hop(r); const Walk w = r.walk();
        return w.ok && w.info.hops.size() == 2 && w.info.hops[0].url == A && w.info.hops[1].url == B &&
               w.info.hops[0].redirect_status == 302 && w.info.hops[0].location == B &&
               w.info.hops[1].redirect_status == 0 && w.info.hops[0].dialed_ip == "8.8.8.8" &&
               w.info.hops[1].dialed_ip == "1.1.1.1" && r.tr.closes == 2; }},   // hop 1 closed on redirect, hop 2 by close()
    {"walk_each_redirect_status_accepted", [] {
        for (unsigned st : {301u, 302u, 303u, 307u, 308u}) {
            Rig r; Rig::two_hop(r); r.redirect(A, B, static_cast<std::uint16_t>(st));
            const Walk w = r.walk();
            if (!w.ok || w.info.hops[0].redirect_status != st) return false;
        }
        return true; }},
    {"walk_same_host_path_redirect_ok", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "/moved?x=1");
        r.final("https://docs.example.org/moved?x=1");
        const Walk w = r.walk();
        return w.ok && w.info.hops.size() == 2 && w.info.hops[1].url == "https://docs.example.org/moved?x=1" &&
               w.info.hops[0].location == "/moved?x=1" && r.res.asked.size() == 2; }},
    {"walk_max_redirects_ok", [] {
        Rig r; Rig::two_hop(r);
        r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5); r.final(E5);
        const Walk w = r.walk();
        return w.ok && w.info.hops.size() == 5 && r.tr.opens == 5 && r.tr.closes == 5; }},
    {"walk_one_past_max_redirects_refused", [] {
        Rig r; Rig::two_hop(r);
        r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5);
        r.redirect(E5, "https://last.example.net/x"); r.host("last.example.net", "9.9.9.9"); r.final("https://last.example.net/x");
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TooManyHops) && r.tr.opens == 5 && r.res.asked.size() == 5; }},
    {"walk_configured_redirect_limit", [] {
        Rig r; Rig::two_hop(r); r.limits.max_redirects = 1; r.redirect(B, C); r.final(C);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TooManyHops) && r.tr.opens == 2; }},
    {"walk_zero_redirects_allowed_refuses_first_redirect", [] {
        Rig r; Rig::two_hop(r); r.limits.max_redirects = 0;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TooManyHops) && r.tr.opens == 1; }},
    {"walk_fresh_resolution_every_hop", [] {
        Rig r; Rig::two_hop(r); r.redirect(B, C); r.final(C);
        const Walk w = r.walk();
        return w.ok && r.res.asked == std::vector<std::string>{"docs.example.org", "cdn.example.net", "files.example.com"}; }},
    {"walk_dials_only_the_pinned_first_answer", [] {
        Rig r; Rig::two_hop(r); r.res.answers["docs.example.org"] = {{"8.8.4.4", "8.8.8.8"}};
        const Walk w = r.walk();
        return w.ok && r.tr.dials[0].address == "8.8.4.4" && w.info.hops[0].resolved_ips.size() == 2 &&
               w.info.hops[0].dialed_ip == "8.8.4.4"; }},
    {"walk_same_host_dns_change_repins", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "/second"); r.final("https://docs.example.org/second");
        r.res.answers["docs.example.org"] = {{"8.8.8.8"}, {"8.8.4.4"}};
        const Walk w = r.walk();
        return w.ok && r.tr.dials[0].address == "8.8.8.8" && r.tr.dials[1].address == "8.8.4.4" &&
               w.info.hops[1].resolved_ips == std::vector<std::string>{"8.8.4.4"}; }},
    {"walk_same_host_dns_change_to_private_refused", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "/second"); r.final("https://docs.example.org/second");
        r.res.answers["docs.example.org"] = {{"8.8.8.8"}, {"10.0.0.7"}};
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PinFailed) && w.pin == PinVerdict::DisallowedAddress && r.tr.opens == 1; }},
    {"walk_private_answer_first_hop_never_dials", [] {
        Rig r; Rig::two_hop(r); r.host("docs.example.org", "10.0.0.7");
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PinFailed) && w.pin == PinVerdict::DisallowedAddress && r.tr.opens == 0; }},
    {"walk_private_ranges_refused_on_redirect_hop", [] {
        for (const char* ip : {"127.0.0.1", "10.1.2.3", "172.16.0.9", "192.168.1.1", "169.254.169.254", "100.64.0.1", "0.0.0.0", "224.0.0.1", "192.0.0.5"}) {
            Rig r; Rig::two_hop(r); r.host("cdn.example.net", ip);
            const Walk w = r.walk();
            if (!refused(w, r, RedirectFailure::PinFailed) || w.pin != PinVerdict::DisallowedAddress || r.tr.opens != 1) return false;
        }
        return true; }},
    {"walk_ipv6_answer_refused", [] {
        Rig r; Rig::two_hop(r); r.host("cdn.example.net", "2001:db8::1");
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PinFailed) && r.tr.opens == 1; }},
    {"walk_mixed_public_private_answers_refused", [] {
        Rig r; Rig::two_hop(r); r.res.answers["cdn.example.net"] = {{"1.1.1.1", "10.0.0.7"}};
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PinFailed) && w.pin == PinVerdict::DisallowedAddress && r.tr.opens == 1; }},
    {"walk_duplicate_and_excess_answers_refused", [] {
        Rig r; Rig::two_hop(r); r.res.answers["cdn.example.net"] = {{"1.1.1.1", "1.1.1.1"}};
        const Walk w = r.walk();
        Rig q; Rig::two_hop(q);
        q.res.answers["cdn.example.net"] = {{"1.1.1.1", "1.0.0.1", "8.8.8.1", "8.8.8.2", "8.8.8.3", "8.8.8.4", "8.8.8.5", "8.8.8.6", "8.8.8.7"}};
        const Walk v = q.walk();
        return refused(w, r, RedirectFailure::PinFailed) && w.pin == PinVerdict::DuplicateAddress &&
               refused(v, q, RedirectFailure::PinFailed) && v.pin == PinVerdict::TooManyAnswers; }},
    {"walk_resolver_failure_not_found_and_empty", [] {
        Rig r; Rig::two_hop(r); r.res.status["cdn.example.net"] = ResolveStatus::Failed;
        const Walk a = r.walk();
        Rig q; Rig::two_hop(q); q.res.answers.erase("cdn.example.net");
        const Walk b = q.walk();
        Rig z; Rig::two_hop(z); z.res.answers["cdn.example.net"] = {{}};
        const Walk c = z.walk();
        return refused(a, r, RedirectFailure::PinFailed) && a.pin == PinVerdict::ResolverFailed &&
               refused(b, q, RedirectFailure::PinFailed) && b.pin == PinVerdict::NotFound &&
               refused(c, z, RedirectFailure::PinFailed) && c.pin == PinVerdict::NoAnswers; }},
    {"walk_default_resolver_fails_closed", [] {
        Rig r; Rig::two_hop(r); IResolver none;
        RedirectingStream s(r.clock, none, r.tr, r.cancel, r.limits);
        StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
        return !s.connect(item, info) && info.hops.empty() && r.tr.opens == 0 && s.failure() == RedirectFailure::PinFailed; }},
    {"walk_default_transport_fails_closed", [] {
        Rig r; Rig::two_hop(r); IHopTransport none;
        RedirectingStream s(r.clock, r.res, none, r.cancel, r.limits);
        StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
        return !s.connect(item, info) && info.hops.empty() && s.failure() == RedirectFailure::ConnectFailed &&
               s.read(nullptr, 0).state == StreamState::Failed; }},
    {"walk_peer_substitution_first_hop", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].peer = "1.1.1.1";
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PeerMismatch) && r.tr.opens == 1 && r.res.asked.size() == 1; }},
    {"walk_peer_substitution_second_hop", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].peer = "8.8.4.4";
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PeerMismatch) && r.tr.opens == 2; }},
    {"walk_peer_substitution_to_private_or_garbage", [] {
        for (const char* p : {"10.0.0.7", "127.0.0.1", "not-an-ip", "0.0.0.0", "8.8.8.8 ", "1.1.1.01"}) {
            Rig r; Rig::two_hop(r); r.tr.hops[B].peer = p;
            if (!refused(r.walk(), r, RedirectFailure::PeerMismatch)) return false;
        }
        return true; }},
    {"walk_peer_in_answer_set_but_not_pinned_refused", [] {
        Rig r; Rig::two_hop(r); r.res.answers["cdn.example.net"] = {{"1.1.1.1", "1.0.0.1"}}; r.tr.hops[B].peer = "1.0.0.1";
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PeerMismatch); }},
    {"walk_tls_chain_untrusted_each_hop", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].chain = false;
        Rig q; Rig::two_hop(q); q.tr.hops[B].chain = false;
        const Walk a = r.walk(), b = q.walk();
        return refused(a, r, RedirectFailure::TlsUntrusted) && r.tr.opens == 1 &&
               refused(b, q, RedirectFailure::TlsUntrusted) && q.tr.opens == 2; }},
    {"walk_certificate_hostname_flag_false", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].name = false;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::CertificateNameMismatch) && r.tr.opens == 2; }},
    {"walk_certificate_name_for_other_host", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].server_name = "docs.example.org";   // flags say valid, name disagrees
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::CertificateNameMismatch); }},
    {"walk_certificate_name_missing", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].omit_server_name = true;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::CertificateNameMismatch) && r.tr.opens == 1; }},
    {"walk_downgrade_to_http_refused_before_next_resolution", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "http://cdn.example.net/object");
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Downgrade) && w.location == LocationVerdict::Downgrade &&
               r.tr.opens == 1 && r.res.asked.size() == 1; }},
    {"walk_other_scheme_refused", [] {
        for (const char* l : {"ftp://cdn.example.net/x", "javascript:alert(1)", "data:text/plain,x", "file:///etc/passwd"}) {
            Rig r; Rig::two_hop(r); r.redirect(A, l);
            if (!refused(r.walk(), r, RedirectFailure::BadLocation) || r.tr.opens != 1 || r.res.asked.size() != 1) return false;
        }
        return true; }},
    {"walk_unsupported_location_forms_refused", [] {
        for (const char* l : {"//cdn.example.net/x", "relative/path", "?q=1", "../x"}) {
            Rig r; Rig::two_hop(r); r.redirect(A, l);
            if (!refused(r.walk(), r, RedirectFailure::BadLocation) || r.tr.opens != 1) return false;
        }
        return true; }},
    {"walk_location_malformed_forms_refused", [] {
        for (const char* l : {"https://cdn.example.net/x#f", "https://u@cdn.example.net/x", "https://cdn.example.net:443/x",
                              "https://8.8.8.8/x", "https://host.local/x", "https://cdn.example.net/%zz"}) {
            Rig r; Rig::two_hop(r); r.redirect(A, l);
            if (!refused(r.walk(), r, RedirectFailure::BadLocation) || r.tr.opens != 1) return false;
        }
        return true; }},
    {"walk_missing_empty_multiple_location", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].locations.clear();
        Rig q; Rig::two_hop(q); q.tr.hops[A].locations = {""};
        Rig z; Rig::two_hop(z); z.tr.hops[A].locations = {B, C};
        Rig y; Rig::two_hop(y); y.tr.hops[A].locations = {B, B};
        return refused(r.walk(), r, RedirectFailure::MissingLocation) && refused(q.walk(), q, RedirectFailure::BadLocation) &&
               refused(z.walk(), z, RedirectFailure::AmbiguousLocation) && refused(y.walk(), y, RedirectFailure::AmbiguousLocation); }},
    {"walk_oversized_or_control_location", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "https://cdn.example.net/" + std::string(MaxLocationBytes, 'a'));
        Rig q; Rig::two_hop(q); q.redirect(A, "https://cdn.example.net/a\nb");
        return refused(r.walk(), r, RedirectFailure::BadLocation) && refused(q.walk(), q, RedirectFailure::BadLocation); }},
    {"walk_location_on_final_response_refused", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].locations = {C};
        return refused(r.walk(), r, RedirectFailure::UnexpectedLocation); }},
    {"walk_non_redirect_statuses_refused", [] {
        for (unsigned st : {100u, 201u, 204u, 206u, 300u, 304u, 305u, 306u, 309u, 400u, 401u, 403u, 404u, 410u, 429u, 500u, 503u, 0u, 999u}) {
            Rig r; Rig::two_hop(r); r.tr.hops[B].status = static_cast<std::uint16_t>(st);
            const Walk w = r.walk();
            if (!refused(w, r, RedirectFailure::BadStatus)) return false;
        }
        return true; }},
    {"walk_loop_direct_self_redirect", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, A);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Loop) && r.tr.opens == 1 && r.res.asked.size() == 1; }},
    {"walk_loop_two_cycle_stops_before_third_dial", [] {
        Rig r; Rig::two_hop(r); r.redirect(B, A);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Loop) && r.tr.opens == 2 && r.res.asked.size() == 2; }},
    {"walk_loop_canonical_equivalents", [] {
        for (const char* back : {"HTTPS://DOCS.EXAMPLE.ORG/research", "https://docs.example.org/x/../research",
                                 "https://docs.example.org/%72esearch", "https://Docs.example.org/./research"}) {
            Rig r; Rig::two_hop(r); r.redirect(B, back);
            if (!refused(r.walk(), r, RedirectFailure::Loop) || r.tr.opens != 2) return false;
        }
        return true; }},
    {"walk_similar_but_distinct_url_is_not_a_loop", [] {
        Rig r; Rig::two_hop(r); r.redirect(B, "https://docs.example.org/research/"); r.final("https://docs.example.org/research/");
        Rig q; Rig::two_hop(q); q.redirect(B, "https://docs.example.org/research?x=1"); q.final("https://docs.example.org/research?x=1");
        return r.walk().ok && q.walk().ok; }},
    {"walk_loop_with_non_canonical_manifest_url", [] {
        Rig r; Rig::two_hop(r);
        const std::string raw = "https://docs.example.org";                  // canonical form ends in "/"
        r.redirect(raw, B); r.redirect(B, "https://docs.example.org/");
        const Walk w = r.walk(raw);
        return refused(w, r, RedirectFailure::Loop) && r.tr.opens == 2; }},
    {"walk_invalid_request_url_never_resolves", [] {
        Rig r; Rig::two_hop(r);
        const Walk w = r.walk("http://docs.example.org/research");
        return refused(w, r, RedirectFailure::InvalidRequestUrl) && r.res.asked.empty() && r.tr.opens == 0; }},
    {"walk_cancel_before_start", [] {
        Rig r; Rig::two_hop(r); r.cancel.store(true);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Cancelled) && r.res.asked.empty() && r.tr.opens == 0; }},
    {"walk_cancel_during_first_connection_stops_chain", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].raise_cancel = true;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Cancelled) && r.tr.opens == 1 && r.res.asked.size() == 1; }},
    {"walk_cancel_during_final_connection_refused", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].raise_cancel = true;      // cancel lands while the LAST hop connects
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::Cancelled) && r.tr.opens == 2; }},
    {"walk_hop_cap_holds_even_if_redirect_limit_is_raised", [] {
        Rig r; Rig::two_hop(r); r.limits.max_redirects = 50;           // stream must not trust the limit alone
        const std::string F = "https://docs.example.org/again";
        r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5); r.redirect(E5, F); r.final(F);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TooManyHops) && r.tr.opens == MaxAttestedHops; }},
    {"walk_deadline_expired_during_first_resolution_never_dials", [] {
        Rig r; Rig::two_hop(r);
        r.limits.connect_timeout_ms = 1000; r.limits.total_timeout_ms = 1000;
        r.res.delay_ms["docs.example.org"] = 1500;                       // resolver is slow but the pin is still fresh
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.tr.opens == 0; }},
    {"walk_deadline_expired_during_later_resolution_never_dials", [] {
        Rig r; Rig::two_hop(r);
        r.limits.connect_timeout_ms = 10000; r.limits.total_timeout_ms = 12000;
        r.tr.hops[A].delay_ms = 9000;                                    // hop 0 legal: 9 s of 10 s
        r.res.delay_ms["cdn.example.net"] = 4000;                        // 13 s elapsed > 12 s total before hop 1 dials
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.tr.opens == 1; }},
    {"walk_connect_window_spent_in_resolution_never_dials", [] {
        Rig r; Rig::two_hop(r);
        r.limits.connect_timeout_ms = 5000;
        r.res.delay_ms["cdn.example.net"] = 5001;           // fresh (under the age limit) but over the hop window
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.tr.opens == 1; }},
    {"walk_deadline_expired_while_closing_hop_stops_before_next_resolution", [] {
        Rig r; Rig::two_hop(r);
        r.limits.connect_timeout_ms = 10000; r.limits.total_timeout_ms = 10000;
        r.tr.hops[A].delay_ms = 5000; r.tr.close_delay_ms = 5001;       // deadline passes between the hop check and the next iteration
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.res.asked.size() == 1 && r.tr.opens == 1; }},
    {"walk_deadline_boundary_exact_total_is_legal", [] {
        Rig r; Rig::two_hop(r);
        r.limits.connect_timeout_ms = 10000; r.limits.total_timeout_ms = 12000;
        r.tr.hops[A].delay_ms = 6000; r.tr.hops[B].delay_ms = 6000;     // exactly 12 s in total
        return r.walk().ok; }},
    {"walk_connect_timeout_per_hop", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].delay_ms = r.limits.connect_timeout_ms + 1;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.tr.opens == 2; }},
    {"walk_slow_resolution_makes_pin_stale", [] {
        Rig r; Rig::two_hop(r); r.res.delay_ms["cdn.example.net"] = MaxResolutionAgeMs + 1;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::PinFailed) && w.pin == PinVerdict::Stale && r.tr.opens == 1; }},
    {"walk_resolution_age_boundary_ok", [] {
        Rig r; Rig::two_hop(r); r.res.delay_ms["cdn.example.net"] = MaxResolutionAgeMs;
        return r.walk().ok; }},
    {"walk_connect_timeout_exact_boundary_ok", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].delay_ms = r.limits.connect_timeout_ms;
        return r.walk().ok; }},
    {"walk_total_timeout_across_hops", [] {
        Rig r; Rig::two_hop(r);
        r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.final(D);
        for (const auto* u : {&A, &B, &C, &D}) r.tr.hops[*u].delay_ms = 9000;   // each hop under the per-hop limit
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::TimedOut) && r.tr.opens == 4; }},
    {"walk_clock_regression_fails_closed", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].rewind_ms = 5;
        return refused(r.walk(), r, RedirectFailure::ClockFault); }},
    {"walk_connection_refused_on_redirect_hop_closes", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].refuse = true;
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::ConnectFailed) && r.tr.opens == 2 && r.tr.closes == 2; }},
    {"walk_every_open_is_closed_exactly_once", [] {
        Rig r; Rig::two_hop(r); r.redirect(B, C); r.final(C);
        const Walk w = r.walk();                       // success: final connection closed by close()
        Rig q; Rig::two_hop(q); q.tr.hops[B].peer = "8.8.4.4";
        const Walk x = q.walk();
        return w.ok && r.tr.opens == 3 && r.tr.closes == 3 && !x.ok && q.tr.opens == q.tr.closes; }},
    {"walk_declared_length_passes_through_from_final_hop_only", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].has_len = true; r.tr.hops[A].len = 5;
        r.tr.hops[B].has_len = true; r.tr.hops[B].len = 64; r.tr.hops[B].mime = "text/plain";
        const Walk w = r.walk();
        return w.ok && w.info.has_declared_length && w.info.declared_length == 64 && w.info.response_mime == "text/plain"; }},
    {"walk_read_only_after_success", [] {
        Rig r; Rig::two_hop(r);
        RedirectingStream s(r.clock, r.res, r.tr, r.cancel, r.limits);
        StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
        std::uint8_t buf[8];
        const bool before = s.read(buf, 8).state == StreamState::Failed;
        const bool ok = s.connect(item, info);
        const bool during = s.read(buf, 8).state == StreamState::Data;
        s.close();
        const bool after = s.read(buf, 8).state == StreamState::Failed;
        return before && ok && during && after && r.tr.reads == 1; }},
    {"walk_reconnect_resets_state", [] {
        Rig r; Rig::two_hop(r);
        RedirectingStream s(r.clock, r.res, r.tr, r.cancel, r.limits);
        StreamConnected a, b; const ManifestItem item{7, A, "text/plain", "research", 1024};
        const bool first = s.connect(item, a); s.close();
        const bool second = s.connect(item, b); s.close();
        return first && second && a.hops.size() == 2 && b.hops.size() == 2 && s.failure() == RedirectFailure::None; }},
}; }

// ---- end to end: real stream -> real driver -> real pipeline --------------------
std::vector<Case> e2e_cases() { return {
    {"e2e_cross_host_redirect_admitted", [] {
        Rig r; Rig::two_hop(r); const E2E e = r.e2e();
        return e.fetch == FetchOutcome::Ok && e.admitted && r.res.asked.size() == 2; }},
    {"e2e_same_host_redirect_admitted", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "/moved"); r.final("https://docs.example.org/moved");
        return r.e2e().admitted; }},
    {"e2e_three_hop_chain_admitted", [] {
        Rig r; Rig::two_hop(r); r.redirect(B, C); r.final(C);
        return r.e2e().admitted && r.captured.attestation.observed.hops.size() == 3; }},
    {"e2e_maximum_chain_admitted", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5); r.final(E5);
        return r.e2e().admitted && r.captured.attestation.observed.hops.size() == MaxAttestedHops; }},
    {"e2e_chain_over_limit_refused_no_evidence", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5);
        r.redirect(E5, "https://last.example.net/x"); r.final("https://last.example.net/x"); r.host("last.example.net", "9.9.9.9");
        const E2E e = r.e2e();
        return !e.admitted && e.fetch == FetchOutcome::ConnectFailed && !r.captured.attested && r.captured.bytes.empty(); }},
    {"e2e_attestation_records_linkage_and_original_request", [] {
        Rig r; Rig::two_hop(r); const E2E e = r.e2e();
        const auto& o = r.captured.attestation.observed;
        return e.admitted && o.hops.size() == 2 && o.hops.front().url == A && o.hops[0].redirect_status == 302 &&
               o.hops[0].location == B && o.hops[1].redirect_status == 0 && o.manifest_id == 101 &&
               o.correlation_id == 303 && o.item_id == 7; }},
    {"e2e_relative_location_preserved_verbatim_in_attestation", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "/a/../moved"); r.final("https://docs.example.org/moved");
        const E2E e = r.e2e();
        return e.admitted && r.captured.attestation.observed.hops[0].location == "/a/../moved" &&
               r.captured.attestation.observed.hops[1].url == "https://docs.example.org/moved"; }},
    {"e2e_peer_substitution_mid_chain_refused", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].peer = "8.8.4.4";
        const E2E e = r.e2e();
        return !e.admitted && e.fetch == FetchOutcome::ConnectFailed && e.failure == RedirectFailure::PeerMismatch &&
               !r.captured.attested && r.captured.bytes.empty(); }},
    {"e2e_private_rebind_on_redirect_stops_before_dial", [] {
        Rig r; Rig::two_hop(r); r.host("cdn.example.net", "10.0.0.7");
        const E2E e = r.e2e();
        return !e.admitted && r.tr.opens == 1 && e.failure == RedirectFailure::PinFailed; }},
    {"e2e_downgrade_and_loop_refused", [] {
        Rig r; Rig::two_hop(r); r.redirect(A, "http://cdn.example.net/object");
        Rig q; Rig::two_hop(q); q.redirect(B, A);
        return !r.e2e().admitted && r.tr.opens == 1 && !q.e2e().admitted && q.tr.opens == 2; }},
    {"e2e_tls_evidence_failure_on_redirect_refused", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].chain = false;
        Rig q; Rig::two_hop(q); q.tr.hops[B].name = false;
        return !r.e2e().admitted && !q.e2e().admitted; }},
    {"e2e_cancel_mid_chain_leaves_no_evidence", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].raise_cancel = true;
        const E2E e = r.e2e();
        return !e.admitted && e.fetch == FetchOutcome::Cancelled && !r.captured.attested && r.tr.opens == 1 && r.tr.closes == 1; }},
    {"e2e_slow_but_legal_chain_admitted", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[A].delay_ms = 6000; r.tr.hops[B].delay_ms = 6000;   // 12 s total, 6 s per hop
        return r.e2e().admitted; }},
    {"e2e_slow_chain_times_out_with_no_evidence", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].delay_ms = r.limits.connect_timeout_ms + 1;
        const E2E e = r.e2e();
        return !e.admitted && e.fetch == FetchOutcome::ConnectFailed && !r.captured.attested; }},
    {"e2e_replayed_chain_evidence_refused", [] {
        Rig r; Rig::two_hop(r);
        if (!r.e2e().admitted) return false;
        Canned c; c.ev = r.captured;                  // authentic attestation presented again
        Rig s; Rig::two_hop(s);
        return !r.admit(c) && c.calls == 1 && s.admit(c); }},   // refused only by r's ledger; valid for a fresh one
    {"e2e_evidence_for_other_request_refused", [] {
        Rig q; Rig::two_hop(q); if (!q.e2e().admitted) return false;
        Rig r; Rig::two_hop(r);                       // fresh ledger: only the request binding can refuse it
        Canned good; good.ev = q.captured;
        Rig s; Rig::two_hop(s);
        Canned other; other.ev = q.captured;
        return s.admit(good) && !r.admit(other, "https://other.example.org/x"); }},
    {"e2e_tampered_location_breaks_attestation", [] {
        Rig r; Rig::two_hop(r); if (!r.e2e().admitted) return false;
        Rig s; Rig::two_hop(s);                       // fresh ledger so replay cannot be the reason
        Canned c; c.ev = r.captured; c.ev.attestation.observed.hops[0].location = "/forged";
        return !s.admit(c); }},
    {"e2e_tampered_redirect_status_breaks_attestation", [] {
        Rig r; Rig::two_hop(r); if (!r.e2e().admitted) return false;
        Rig s; Rig::two_hop(s);
        Canned c; c.ev = r.captured; c.ev.attestation.observed.hops[0].redirect_status = 301;
        return !s.admit(c); }},
    {"e2e_default_stack_fails_closed", [] {
        Rig r; IResolver none; IHopTransport nothing;
        RedirectingStream s(r.clock, none, nothing, r.cancel, r.limits);
        BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
        Bridge bridge(driver, s);
        return !r.admit(bridge) && bridge.last == FetchOutcome::ConnectFailed; }},
}; }

// ---- pipeline re-verification of a signed (possibly hostile) chain ---------------
std::vector<Case> pipeline_cases() {
    return {
    {"pipe_linked_chain_admitted", [] {
        Rig r; return r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), mk(B, "1.1.1.1", 1010)}); }},
    {"pipe_path_absolute_location_linked_admitted", [] {
        Rig r; return r.pipeline_with({mk(A, "8.8.8.8", 1000, 301, "/next"),
                                       mk("https://docs.example.org/next", "8.8.4.4", 1010)}); }},
    {"pipe_unlinked_next_hop_refused", [] {
        Rig r; return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), mk(C, "9.9.9.9", 1010)}); }},
    {"pipe_non_redirect_status_on_intermediate_refused", [] {
        for (unsigned st : {0u, 200u, 300u, 304u, 404u, 500u}) {
            Rig r; if (r.pipeline_with({mk(A, "8.8.8.8", 1000, static_cast<std::uint16_t>(st), B), mk(B, "1.1.1.1", 1010)})) return false;
        }
        return true; }},
    {"pipe_final_hop_must_not_redirect", [] {
        Rig r; Rig q;
        return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), mk(B, "1.1.1.1", 1010, 302, C)}) &&
               !q.pipeline_with({mk(A, "8.8.8.8", 1000, 0, B)}); }},
    {"pipe_single_hop_with_redirect_fields_refused", [] {
        Rig r; Rig q;
        return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, "")}) && !q.pipeline_with({mk(A, "8.8.8.8", 1000, 0, "/x")}); }},
    {"pipe_location_downgrade_refused", [] {
        Rig r; return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, "http://cdn.example.net/object"), mk(B, "1.1.1.1", 1010)}); }},
    {"pipe_location_that_resolves_elsewhere_refused", [] {
        Rig r; return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, "https://cdn.example.net/other"), mk(B, "1.1.1.1", 1010)}); }},
    {"pipe_empty_or_unsupported_location_refused", [] {
        for (const char* l : {"", "//cdn.example.net/object", "object", "ftp://cdn.example.net/object"}) {
            Rig r; if (r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, l), mk(B, "1.1.1.1", 1010)})) return false;
        }
        return true; }},
    {"pipe_non_canonical_later_hop_refused", [] {
        Rig r; return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, "https://cdn.example.net"), mk("https://cdn.example.net", "1.1.1.1", 1010)}); }},
    {"pipe_canonical_equivalent_revisit_refused", [] {
        // Hop 0 is the manifest URL in non-canonical form; hop 2 is its canonical twin.
        Rig r; const std::string raw = "https://docs.example.org";
        return !r.pipeline_with({mk(raw, "8.8.8.8", 1000, 302, B), mk(B, "1.1.1.1", 1010, 302, "https://docs.example.org/"),
                                 mk("https://docs.example.org/", "8.8.8.8", 1020)}, raw); }},
    {"pipe_exact_revisit_refused", [] {
        Rig r; return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), mk(B, "1.1.1.1", 1010, 302, A), mk(A, "8.8.8.8", 1020)}); }},
    {"pipe_first_hop_must_equal_manifest_url", [] {
        Rig r; return !r.pipeline_with({mk(B, "1.1.1.1", 1000)}); }},
    {"pipe_redirect_hop_policy_still_applies", [] {
        Rig a, b, c, d;
        AttestedHop priv = mk(B, "10.0.0.7", 1010);
        AttestedHop sub = mk(B, "1.1.1.1", 1010); sub.connected_ip = "1.0.0.1";
        AttestedHop notls = mk(B, "1.1.1.1", 1010); notls.tls_chain_validated = false;
        AttestedHop badname = mk(B, "1.1.1.1", 1010); badname.tls_hostname_validated = false;
        return !a.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), priv}) && !b.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), sub}) &&
               !c.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), notls}) && !d.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), badname}); }},
    {"pipe_redirect_hop_resolution_must_be_fresh", [] {
        Rig r; AttestedHop reused = mk(B, "1.1.1.1", 1010); reused.resolved_at_ms = 1000; reused.dialed_at_ms = 1011;
        return !r.pipeline_with({mk(A, "8.8.8.8", 1000, 302, B), reused}); }},
    {"pipe_hop_count_over_limit_cannot_even_be_signed", [] {
        Rig r; std::vector<AttestedHop> h;
        for (std::size_t i = 0; i <= MaxAttestedHops; ++i)
            h.push_back(mk(i == 0 ? A : "https://h" + std::to_string(i) + ".example.net/x", "8.8.8.8", 1000 + 10 * i, 302, "https://h" + std::to_string(i + 1) + ".example.net/x"));
        return !r.pipeline_with(h); }},
}; }

} // namespace

int main(int argc, char** argv) {
    std::vector<Case> all;
    for (auto g : {policy_cases(), walk_cases(), e2e_cases(), pipeline_cases()}) for (auto& c : g) all.push_back(c);
    all.push_back({"contract_per_hop_revalidation", [] { return redirect_contract(); }});
    if (argc == 2 && std::string(argv[1]) == "--list") {
        for (const auto& c : all) std::cout << c.name << '\n';
        return 0;
    }
    if (argc >= 2 && std::string(argv[1]) == "--expect-list") {   // drift guard against CMakeLists.txt
        std::set<std::string> have, want;
        for (const auto& c : all) have.insert(c.name);
        for (int i = 2; i < argc; ++i) want.insert(argv[i]);
        const bool same = have == want && want.size() == static_cast<std::size_t>(argc - 2);
        if (!same) {
            for (const auto& n : have) if (!want.count(n)) std::cerr << "not registered in CMake: " << n << '\n';
            for (const auto& n : want) if (!have.count(n)) std::cerr << "unknown scenario in CMake: " << n << '\n';
        }
        std::cout << (same ? "PASS" : "FAIL") << " redirect registry " << have.size() << " scenarios\n";
        return same ? 0 : 1;
    }
    if (argc != 2) return 2;
    for (const auto& c : all) {
        if (argv[1] == std::string(c.name)) {
            const bool ok = c.fn();
            std::cout << (ok ? "PASS" : "FAIL") << " redirect " << c.name << '\n';
            return ok ? 0 : 1;
        }
    }
    return 2;
}
