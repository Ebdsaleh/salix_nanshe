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
        // Well-formed but wrong address: the pin comparison refuses. Not an address at all:
        // the observation is refused earlier (CP8), before any comparison.
        for (const char* p : {"10.0.0.7", "127.0.0.1", "0.0.0.0", "1.1.1.01"}) {
            Rig r; Rig::two_hop(r); r.tr.hops[B].peer = p;
            if (!refused(r.walk(), r, RedirectFailure::PeerMismatch)) return false;
        }
        for (const char* p : {"not-an-ip", "8.8.8.8 ", "8.8.8.8\r\n"}) {
            Rig r; Rig::two_hop(r); r.tr.hops[B].peer = p;
            if (!refused(r.walk(), r, RedirectFailure::BadObservation)) return false;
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
        // Oversized values never reach the policy: the observation bound refuses them first.
        return refused(r.walk(), r, RedirectFailure::BadObservation) && refused(q.walk(), q, RedirectFailure::BadLocation); }},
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
    {"walk_raised_redirect_limit_refused_before_any_resolution", [] {
        Rig r; Rig::two_hop(r); r.limits.max_redirects = 50;           // CP8: invalid limits are refused up front
        const std::string F = "https://docs.example.org/again";
        r.redirect(A, B); r.redirect(B, C); r.redirect(C, D); r.redirect(D, E5); r.redirect(E5, F); r.final(F);
        const Walk w = r.walk();
        return refused(w, r, RedirectFailure::InvalidLimits) && r.tr.opens == 0 && r.res.asked.empty(); }},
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
    {"limits_authority_matches_the_budget", [] {
        // limits_valid() is the budget's own predicate: both must agree on every combination.
        const std::size_t bytes[] = {0, 1, RestrictedMaxItemBytes, RestrictedMaxItemBytes + 1, ~std::size_t{0}};
        const unsigned reds[] = {0, 1, 4, 5, ~0u};
        const std::uint64_t ms[] = {0, 1, 10000, 30000, 30001, 120000, 120001, ~std::uint64_t{0}};
        for (auto b : bytes) for (auto rd : reds) for (auto c : ms) for (auto t : ms) {
            RestrictedFetchLimits l; l.max_bytes = b; l.max_redirects = rd; l.connect_timeout_ms = c; l.total_timeout_ms = t;
            RestrictedFetchBudget budget;
            if (limits_valid(l) != budget.begin(1, l, 0)) return false;
        }
        return limits_valid(RestrictedFetchLimits{}); }},
    {"limits_within_is_never_weaker", [] {
        RestrictedFetchLimits a, w;
        if (!limits_within(a, a)) return false;
        w = a; w.max_redirects = 2; if (!limits_within(w, a)) return false;          // stricter is fine
        w = a; w.connect_timeout_ms = 5000; w.total_timeout_ms = 20000; if (!limits_within(w, a)) return false;
        w = a; w.max_redirects = 5; if (limits_within(w, a)) return false;           // invalid
        a.max_redirects = 2; w = a; w.max_redirects = 3; if (limits_within(w, a)) return false;
        a = RestrictedFetchLimits{}; w = a; w.connect_timeout_ms = 10001; if (limits_within(w, a)) return false;
        w = a; w.total_timeout_ms = 30001; if (limits_within(w, a)) return false;
        RestrictedFetchLimits bad = a; bad.total_timeout_ms = 1;                     // total below connect
        return !limits_within(bad, a) && !limits_within(a, bad); }},
    {"walk_invalid_limits_refused_before_any_resolution_or_dial", [] {
        for (int v = 0; v < 9; ++v) {
            Rig r; Rig::two_hop(r);
            switch (v) {
            case 0: r.limits.max_bytes = 0; break;
            case 1: r.limits.max_bytes = RestrictedMaxItemBytes + 1; break;
            case 2: r.limits.max_redirects = 5; break;
            case 3: r.limits.connect_timeout_ms = 0; break;
            case 4: r.limits.connect_timeout_ms = 30001; break;
            case 5: r.limits.total_timeout_ms = r.limits.connect_timeout_ms - 1; break;
            case 6: r.limits.total_timeout_ms = 120001; break;
            case 7: r.limits.connect_timeout_ms = ~std::uint64_t{0}; r.limits.total_timeout_ms = ~std::uint64_t{0}; break;
            default: r.limits.total_timeout_ms = ~std::uint64_t{0}; break;
            }
            const Walk w = r.walk();
            if (w.ok || w.failure != RedirectFailure::InvalidLimits || r.tr.opens != 0 || !r.res.asked.empty()) return false;
        }
        return true; }},
    {"e2e_walker_allowed_more_than_driver_refused_before_any_dial", [] {
        for (int v = 0; v < 3; ++v) {
            Rig r; Rig::two_hop(r);
            RestrictedFetchLimits walker = r.limits;
            if (v == 0) walker.max_redirects = 4, r.limits.max_redirects = 2;
            if (v == 1) walker.connect_timeout_ms = 20000;
            if (v == 2) walker.total_timeout_ms = 60000;
            RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker);
            BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
            FetchEvidence ev;
            if (fetch_direct(r, driver, stream, ev) != FetchOutcome::LimitsMismatch ||
                r.tr.opens != 0 || !r.res.asked.empty() || ev.attested) return false;
        }
        return true; }},
    {"e2e_stricter_walker_than_driver_is_admitted", [] {
        // The walker is stricter than the driver (driver: 4 redirects / 10 s hop / 30 s total). Admission must not
        // loosen it: the walker's own limits decide the refusal point; a default walker admits the same worlds.
        auto chain = [](Rig& r) {                           // A -> B -> C (final): two redirects, three dials
            Rig::two_hop(r); r.redirect(A, B); r.redirect(B, C); r.final(C); };
        auto walker_of = [](Rig& r, unsigned mr, std::uint64_t conn, std::uint64_t total) {
            RestrictedFetchLimits w = r.limits; w.max_redirects = mr; w.connect_timeout_ms = conn; w.total_timeout_ms = total; return w; };
        {   // (1) admitted: one redirect fits the stricter walker; two hops signed, nothing extra dialed
            Rig r; Rig::two_hop(r);
            RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker_of(r, 1, 8000, 20000));
            BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
            FetchEvidence ev;
            if (fetch_direct(r, driver, stream, ev) != FetchOutcome::Ok || !ev.attested) return false;
            if (r.tr.opens != 2 || r.tr.opens != r.tr.closes) return false;
        }
        {   // (2) stricter redirect limit is the effective one: the third dial never happens (driver alone allows it)
            Rig r; chain(r);
            RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker_of(r, 1, 8000, 20000));
            BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
            FetchEvidence ev;
            const FetchOutcome o = fetch_direct(r, driver, stream, ev);
            if (o == FetchOutcome::Ok || ev.attested || stream.failure() != RedirectFailure::TooManyHops) return false;
            if (r.tr.opens != 2 || r.tr.opens != r.tr.closes || r.res.asked.size() != 2) return false;   // C never resolved or dialed
            Rig q; chain(q);                                // same world, default walker: all three hops are admitted
            RedirectingStream open_stream(q.clock, q.res, q.tr, q.cancel, q.limits);
            BoundedFetchDriver qd(q.clock, q.signer, q.limits, 256);
            FetchEvidence qe;
            if (fetch_direct(q, qd, open_stream, qe) != FetchOutcome::Ok || !qe.attested || q.tr.opens != 3) return false;
        }
        {   // (3) stricter hop window: exactly 8000 ms passes, 8001 ms is refused (driver would accept up to 10000)
            for (std::uint64_t d : {std::uint64_t{8000}, std::uint64_t{8001}}) {
                Rig r; Rig::two_hop(r); r.tr.hops[A].delay_ms = d;
                RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker_of(r, 1, 8000, 20000));
                BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
                FetchEvidence ev;
                const FetchOutcome o = fetch_direct(r, driver, stream, ev);
                if (d == 8000) { if (o != FetchOutcome::Ok || !ev.attested) return false; }
                else if (o == FetchOutcome::Ok || ev.attested || stream.failure() != RedirectFailure::TimedOut ||
                         r.tr.opens != 1 || r.tr.opens != r.tr.closes) return false;     // refused right after the first dial
            }
        }
        {   // (4) stricter total: three hops of 7000 ms each reach 21000 > 20000 (driver would accept up to 30000)
            Rig r; chain(r);
            for (const auto* u : {&A, &B, &C}) r.tr.hops[*u].delay_ms = 7000;
            RedirectingStream stream(r.clock, r.res, r.tr, r.cancel, walker_of(r, 4, 8000, 20000));
            BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
            FetchEvidence ev;
            const FetchOutcome o = fetch_direct(r, driver, stream, ev);
            if (o == FetchOutcome::Ok || ev.attested || stream.failure() != RedirectFailure::TimedOut) return false;
            if (r.tr.opens != 3 || r.tr.opens != r.tr.closes) return false;               // refused after the third dial, before signing
        }
        return true; }},
    {"e2e_unreporting_multi_hop_stream_refused_single_hop_allowed", [] {
        struct Silent final : IConnectionStream {            // forwards, but never reports limits
            IConnectionStream& in; explicit Silent(IConnectionStream& s) : in(s) {}
            bool connect(const ManifestItem& i, StreamConnected& c) override { return in.connect(i, c); }
            StreamRead read(std::uint8_t* b, std::size_t n) override { return in.read(b, n); }
            void close() override { in.close(); }
        };
        Rig r; Rig::two_hop(r);
        RedirectingStream inner(r.clock, r.res, r.tr, r.cancel, r.limits); Silent s(inner);
        BoundedFetchDriver driver(r.clock, r.signer, r.limits, 256);
        FetchEvidence ev;
        if (fetch_direct(r, driver, s, ev) != FetchOutcome::LimitsMismatch || ev.attested) return false;
        Rig q; Rig::two_hop(q); q.final(A);                    // a single hop needs no redirect authority
        RedirectingStream inner2(q.clock, q.res, q.tr, q.cancel, q.limits); Silent s2(inner2);
        BoundedFetchDriver d2(q.clock, q.signer, q.limits, 256);
        return fetch_direct(q, d2, s2, ev) == FetchOutcome::Ok; }},
    {"observation_bounds_are_exact", [] {
        HopResponse ok; ok.peer_ip = "8.8.8.8"; ok.tls_server_name = "docs.example.org"; ok.mime = "text/plain";
        if (!hop_response_well_formed(ok)) return false;
        HopResponse r = ok; r.mime = std::string(MaxResponseMimeBytes, 'a'); if (!hop_response_well_formed(r)) return false;
        r.mime += 'a'; if (hop_response_well_formed(r)) return false;
        r = ok; r.tls_server_name = std::string(MaxServerNameBytes, 'a'); if (!hop_response_well_formed(r)) return false;
        r.tls_server_name += 'a'; if (hop_response_well_formed(r)) return false;
        r = ok; r.peer_ip = std::string(MaxPeerBytes, '1'); if (!hop_response_well_formed(r)) return false;
        r.peer_ip += '1'; if (hop_response_well_formed(r)) return false;
        r = ok; r.locations.assign(MaxHopLocations, "/x"); if (!hop_response_well_formed(r)) return false;
        r.locations.push_back("/x"); if (hop_response_well_formed(r)) return false;
        r = ok; r.locations = {std::string(MaxLocationBytes, 'a')}; if (!hop_response_well_formed(r)) return false;
        r.locations = {std::string(MaxLocationBytes + 1, 'a')}; if (hop_response_well_formed(r)) return false;
        r = ok; r.peer_ip.clear(); return !hop_response_well_formed(r); }},
    {"observation_control_and_non_ascii_refused", [] {
        HopResponse ok; ok.peer_ip = "8.8.8.8"; ok.tls_server_name = "docs.example.org"; ok.mime = "text/plain";
        for (const char* bad : {"text/plain\r\nX: 1", "text/plain\n", "text/plain\t", "text/\x01plain", "text/pl\x7f" "ain", "t\xc3\xa9xt/plain"}) {
            HopResponse r = ok; r.mime = std::string(bad, std::char_traits<char>::length(bad)); if (hop_response_well_formed(r)) return false;
        }
        { HopResponse r = ok; r.mime = std::string("text/plain\0x", 12); if (hop_response_well_formed(r)) return false; }   // embedded NUL
        for (const char* bad : {"docs example.org", "docs.example.org\r\n", "d\xc3\xb6" "cs.example.org", "docs.example.org\x01"}) {
            HopResponse r = ok; r.tls_server_name = bad; if (hop_response_well_formed(r)) return false;
        }
        for (const char* bad : {"8.8.8.8\r\n", "8.8.8.8 ", "8.8.8.8/32", "fe80::1%eth0", "google.com", "8.8.8.8\x01"}) {
            HopResponse r = ok; r.peer_ip = bad; if (hop_response_well_formed(r)) return false;
        }
        return true; }},
    {"walk_hostile_response_metadata_refused_with_bounded_dials", [] {
        struct Arm { std::function<void(Rig&)> f; unsigned max_opens; };
        const Arm arms[] = {
            {[](Rig& r) { r.tr.hops[A].mime = "text/plain\r\nSet-Cookie: a=b"; }, 1},
            {[](Rig& r) { r.tr.hops[A].mime = std::string(MaxResponseMimeBytes + 1, 'a'); }, 1},
            {[](Rig& r) { r.tr.hops[B].server_name = "cdn.example.net\r\nHost: evil"; }, 2},
            {[](Rig& r) { r.tr.hops[B].peer = "1.1.1.1\n"; }, 2},
            {[](Rig& r) { r.tr.hops[A].locations = std::vector<std::string>(MaxHopLocations + 1, B); }, 1},
            {[](Rig& r) { r.tr.hops[A].locations = {B + std::string(MaxLocationBytes, 'a')}; }, 1},
        };
        for (const auto& a : arms) {
            Rig r; Rig::two_hop(r); a.f(r);
            const Walk w = r.walk();
            if (!refused(w, r, RedirectFailure::BadObservation) || r.tr.opens > a.max_opens) return false;
        }
        return true; }},
    {"walk_location_header_forms_refused", [] {
        struct Arm { std::vector<std::string> loc; RedirectFailure why; };
        const Arm arms[] = {
            {{}, RedirectFailure::MissingLocation},
            {{B, B}, RedirectFailure::AmbiguousLocation},                      // identical duplicates are still ambiguous
            {{B, C}, RedirectFailure::AmbiguousLocation},                      // conflicting duplicates
            {{"https://cdn.example.net/a\r\nSet-Cookie: x=1"}, RedirectFailure::BadLocation},
            {{"https://cdn.example.net/a\rb"}, RedirectFailure::BadLocation},
            {{"https://cdn.example.net/a%0d%0ab"}, RedirectFailure::BadLocation},   // encoded CRLF
            {{"https://cdn.example.net/a b"}, RedirectFailure::BadLocation},
            {{"https://cd\xc3\xb1.example.net/a"}, RedirectFailure::BadLocation},   // non-ASCII authority
            {{"//cdn.example.net/a"}, RedirectFailure::BadLocation},                // network-path reference
            {{"cdn/a"}, RedirectFailure::BadLocation},                              // document-relative
            {{"?q=1"}, RedirectFailure::BadLocation},
            {{"https://u:p@cdn.example.net/a"}, RedirectFailure::BadLocation},      // userinfo
            {{"https://cdn.example.net:8443/a"}, RedirectFailure::BadLocation},     // explicit port
            {{"https://cdn.example.net/a#frag"}, RedirectFailure::BadLocation},
            {{"ftp://cdn.example.net/a"}, RedirectFailure::BadLocation},
            {{"http://cdn.example.net/a"}, RedirectFailure::Downgrade},
            {{""}, RedirectFailure::BadLocation},
        };
        for (const auto& a : arms) {
            Rig r; Rig::two_hop(r); r.tr.hops[A].locations = a.loc;
            const Walk w = r.walk();
            if (!refused(w, r, a.why) || r.tr.opens != 1) return false;
        }
        return true; }},
    {"e2e_hostile_metadata_never_becomes_signed_evidence", [] {
        Rig r; Rig::two_hop(r); r.tr.hops[B].mime = "text/plain\r\nX-Injected: 1";
        const E2E e = r.e2e();
        return !e.admitted && e.failure == RedirectFailure::BadObservation && !r.captured.attested &&
               r.tr.opens == 2 && r.tr.closes == 2; }},
    {"walk_cancel_raised_at_every_clock_read_never_dials_after_the_signal", [] {
        unsigned reads = 0; bool set = false;
        if (!no_dial_after_cancel(0, reads, set) || set || reads < 6) return false;      // baseline: never raised
        unsigned seen_set = 0;
        for (unsigned k = 1; k <= reads + 1; ++k) {
            unsigned t; bool s;
            if (!no_dial_after_cancel(k, t, s)) return false;
            if (s) ++seen_set;
        }
        return seen_set >= reads; }},
    {"walk_cancel_raised_by_the_dial_gate_clock_read_blocks_that_dial", [] {
        // Identify, from a clean walk, the clock read that immediately precedes each dial. Raising cancel
        // exactly on that read must stop that dial: the transport sees one open fewer, never one more.
        struct ReadProbe final : IHopTransport {
            ScriptedHopTransport& in; const RaceClock& rc; std::vector<unsigned> reads_at_open;
            ReadProbe(ScriptedHopTransport& t, const RaceClock& c) : in(t), rc(c) {}
            bool open(const HopDial& d, HopResponse& r) override { reads_at_open.push_back(rc.reads); return in.open(d, r); }
            StreamRead read(std::uint8_t* b, std::size_t n) override { return in.read(b, n); }
            void close() override { in.close(); }
        };
        std::vector<unsigned> gate_reads;
        {
            Rig r; Rig::two_hop(r);
            RaceClock rc(r.clock, r.cancel, r.tr, 0);                       // 0: never raises
            ReadProbe probe(r.tr, rc);
            RedirectingStream s(rc, r.res, probe, r.cancel, r.limits);
            StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
            if (!s.connect(item, info)) return false;
            s.close();
            gate_reads = probe.reads_at_open;
        }
        if (gate_reads.size() != 2) return false;
        for (std::size_t d = 0; d < gate_reads.size(); ++d) {
            Rig r; Rig::two_hop(r);
            RaceClock rc(r.clock, r.cancel, r.tr, gate_reads[d]);
            RedirectingStream s(rc, r.res, r.tr, r.cancel, r.limits);
            StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
            const bool ok = s.connect(item, info); s.close();
            if (ok || s.failure() != RedirectFailure::Cancelled || r.tr.opens != d || r.tr.opens != r.tr.closes) return false;
        }
        return true; }},

    {"walk_clock_near_uint64_max_does_not_wrap", [] {
        const std::uint64_t Max = ~std::uint64_t{0};
        {   // far from the top: both dials succeed and the recorded dial times are exactly start and start + delay
            Rig r; Rig::two_hop(r); r.clock.now = Max - 100000;
            r.tr.hops[A].delay_ms = 100; r.tr.hops[B].delay_ms = 100;
            const Walk w = r.walk();
            if (!w.ok || w.info.hops.size() != 2 || w.info.hops[0].dialed_at_ms != Max - 100000 ||
                w.info.hops[1].dialed_at_ms != Max - 100000 + 100) return false;
        }
        {   // landing exactly on the maximum value is legal (no wrap): the second hop is still resolved and dialed
            Rig r; Rig::two_hop(r); r.clock.now = Max - 50; r.tr.hops[A].delay_ms = 50;
            const Walk w = r.walk();
            if (!w.ok || w.info.hops.size() != 2 || w.info.hops[1].dialed_at_ms != Max) return false;
        }
        {   // already at the maximum with no advance: nothing may overflow an interval or a deadline
            Rig r; Rig::two_hop(r); r.clock.now = Max;
            if (!r.walk().ok) return false;
        }
        {   // one millisecond past the maximum wraps to 0: a clock regression, refused at the sample after the first
            // dial. The first dial happened (the clock was valid when it was authorised); the second hop was never
            // resolved or dialed, nothing was retained, and the transport is closed.
            Rig r; Rig::two_hop(r); r.clock.now = Max - 50; r.tr.hops[A].delay_ms = 51;
            const Walk w = r.walk();
            if (w.ok || w.failure != RedirectFailure::ClockFault) return false;
            if (r.tr.opens != 1 || r.tr.closes != 1 || r.res.asked.size() != 1 || !w.info.hops.empty()) return false;
        }
        {   // a deadline must be an interval, never start + limit (which would wrap near the top): at Max - 50 the
            // first dial must be authorised, and the failure must be the clock fault, not a spurious timeout
            Rig r; Rig::two_hop(r); r.clock.now = Max - 50; r.tr.hops[A].delay_ms = 100;
            const Walk w = r.walk();
            if (w.ok || w.failure != RedirectFailure::ClockFault || r.tr.opens != 1 || r.tr.opens != r.tr.closes) return false;
        }
        return true; }},
    {"walk_clock_regression_at_each_boundary_refused", [] {
        for (int v = 0; v < 2; ++v) {
            Rig r; Rig::two_hop(r);
            if (v == 0) r.tr.hops[A].rewind_ms = 5;                 // rewinds while the first hop connects
            else r.tr.hops[B].rewind_ms = 5;                        // rewinds while the second hop connects
            const Walk w = r.walk();
            if (!refused(w, r, RedirectFailure::ClockFault)) return false;
        }
        return true; }},
    {"policy_resolved_target_is_canonical_fixed_point_bounded_exhaustive", [] {
        // Bounded-model proof obligation behind the loop checks: every accepted redirect target is
        // already canonical, so canonicalising it again changes nothing. Every path suffix of up to
        // 5 symbols over {a A . % 2 5 4 1 e E /} after a path-absolute or absolute-https prefix.
        static const char sym[] = {'a', 'A', '.', '%', '2', '5', '4', '1', 'e', 'E', '/'};
        const std::string base = "https://docs.example.org/dir/page";
        const std::string prefixes[] = {"/", "https://DOCS.example.org/"};
        unsigned long accepted = 0, total = 0;
        for (const std::string& pre : prefixes) {
            std::string s;
            for (unsigned len = 0; len <= 5; ++len) {
                std::size_t n = 1; for (unsigned i = 0; i < len; ++i) n *= sizeof(sym);
                for (std::size_t code = 0; code < n; ++code) {
                    s.assign(len, 'a'); std::size_t c = code;
                    for (unsigned i = 0; i < len; ++i) { s[i] = sym[c % sizeof(sym)]; c /= sizeof(sym); }
                    std::string next, again;
                    ++total;
                    if (resolve_redirect_target(base, pre + s, next) != LocationVerdict::Ok) continue;
                    ++accepted;
                    if (!canonicalise_https_url(next, again) || again != next) return false;
                }
            }
        }
        return accepted > 10000 && total > 200000; }},
    {"walk_cancel_is_observed_before_the_clock_at_the_top_of_a_hop", [] {
        // Pins diagnostic precedence: with cancel already raised the walker reports Cancelled after exactly
        // one clock read (the start), even when the next read would show a regression. Neither order dials.
        for (unsigned k : {2u, 3u}) {
            Rig r; Rig::two_hop(r); r.cancel.store(true);
            RewindClock rc(k);
            RedirectingStream s(rc, r.res, r.tr, r.cancel, r.limits);
            StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
            const bool ok = s.connect(item, info); s.close();
            if (ok || s.failure() != RedirectFailure::Cancelled || rc.reads != 1 || r.tr.opens != 0 || !r.res.asked.empty()) return false;
        }
        Rig q; Rig::two_hop(q); RewindClock rq(2);                         // without cancel the regression is what refuses
        RedirectingStream s2(rq, q.res, q.tr, q.cancel, q.limits);
        StreamConnected info2; const ManifestItem item2{7, A, "text/plain", "research", 1024};
        const bool ok2 = s2.connect(item2, info2); s2.close();
        return !ok2 && s2.failure() == RedirectFailure::ClockFault && q.tr.opens == 0; }},
    // ---- CP8-R1 / NSH-SEC-001: DNS freshness is judged at the one final pre-dial timestamp ----
    {"walk_dns_pin_is_fresh_at_the_final_pre_dial_timestamp_swept", [] {
        // Wide connect/total windows (30 s / 120 s) so only freshness (10 s) can refuse. The jump is placed at
        // the k-th clock read after the n-th resolution, for every k and a boundary-focused set of jumps.
        auto limits = [](Rig& r) { r.limits.connect_timeout_ms = 30000; r.limits.total_timeout_ms = 120000; };
        const std::uint64_t jumps[] = {0, 1, 5000, 9999, 10000, 10001, 12000, 20000};
        unsigned refused_stale = 0;
        for (unsigned n = 1; n <= 2; ++n)
            for (unsigned k = 1; k <= 5; ++k)
                for (std::uint64_t j : jumps) {
                    Rig r; Rig::two_hop(r); limits(r);
                    JumpClock jc(r.clock, r.res, n, k, j);
                    AgeProbe probe(r.tr, jc);
                    RedirectingStream s(jc, r.res, probe, r.cancel, r.limits);
                    StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
                    const bool ok = s.connect(item, info); s.close();
                    for (std::uint64_t age : probe.age_at_open) if (age > MaxResolutionAgeMs) return false;   // never dial a stale pin
                    if (r.tr.opens != r.tr.closes) return false;
                    if (j <= MaxResolutionAgeMs && !ok) return false;                       // inclusive bound: age == 10000 dials
                    if (!ok && j > MaxResolutionAgeMs) {
                        if (s.failure() != RedirectFailure::PinFailed || s.pin_verdict() != PinVerdict::Stale) return false;
                        if (!info.hops.empty() || r.tr.opens != n - 1) return false;        // hop n never dialed; nothing retained
                        ++refused_stale;
                    }
                }
        return refused_stale >= 4; }},
    {"walk_dns_pin_expiring_on_the_read_that_authorises_the_dial_is_refused", [] {
        // Aim the jump at exactly the read that immediately precedes each dial (learned from a clean run).
        for (unsigned n = 1; n <= 2; ++n) {
            unsigned gate = 0;
            {   Rig r; Rig::two_hop(r); r.limits.connect_timeout_ms = 30000; r.limits.total_timeout_ms = 120000;
                JumpClock jc(r.clock, r.res, n, 0, 0); AgeProbe probe(r.tr, jc);
                RedirectingStream s(jc, r.res, probe, r.cancel, r.limits);
                StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
                if (!s.connect(item, info)) return false;
                s.close();
                if (probe.reads_at_open.size() != 2) return false;
                gate = probe.reads_at_open[n - 1];
            }
            for (std::uint64_t j : {std::uint64_t{10000}, std::uint64_t{10001}}) {
                Rig r; Rig::two_hop(r); r.limits.connect_timeout_ms = 30000; r.limits.total_timeout_ms = 120000;
                JumpClock jc(r.clock, r.res, n, gate, j); AgeProbe probe(r.tr, jc);
                RedirectingStream s(jc, r.res, probe, r.cancel, r.limits);
                StreamConnected info; const ManifestItem item{7, A, "text/plain", "research", 1024};
                const bool ok = s.connect(item, info); s.close();
                if (j == 10000) {                               // equality dials, and the recorded dial time is that sample
                    if (!ok || r.tr.opens != 2 || info.hops.empty()) return false;
                    if (info.hops[n - 1].dialed_at_ms - info.hops[n - 1].resolved_at_ms != 10000) return false;
                } else {                                         // one past: typed refusal, no open for this hop, no evidence
                    if (ok || s.failure() != RedirectFailure::PinFailed || s.pin_verdict() != PinVerdict::Stale) return false;
                    if (r.tr.opens != n - 1 || r.tr.opens != r.tr.closes || !info.hops.empty()) return false;
                }
            }
        }
        return true; }},
    {"e2e_stale_pin_at_the_final_timestamp_yields_no_open_and_no_signed_evidence", [] {
        unsigned gate = 0;
        {   Rig r; Rig::two_hop(r); r.limits.connect_timeout_ms = 30000; r.limits.total_timeout_ms = 120000;
            JumpClock jc(r.clock, r.res, 1, 0, 0); AgeProbe probe(r.tr, jc);
            RedirectingStream s(jc, r.res, probe, r.cancel, r.limits);
            BoundedFetchDriver driver(jc, r.signer, r.limits, 256);
            FetchEvidence ev;
            if (fetch_direct(r, driver, s, ev) != FetchOutcome::Ok || !ev.attested || probe.reads_at_open.empty()) return false;
            gate = probe.reads_at_open[0];
        }
        for (std::uint64_t j : {std::uint64_t{10000}, std::uint64_t{10001}}) {
            Rig r; Rig::two_hop(r); r.limits.connect_timeout_ms = 30000; r.limits.total_timeout_ms = 120000;
            JumpClock jc(r.clock, r.res, 1, gate, j); AgeProbe probe(r.tr, jc);
            RedirectingStream s(jc, r.res, probe, r.cancel, r.limits);
            BoundedFetchDriver driver(jc, r.signer, r.limits, 256);
            FetchEvidence ev;
            const FetchOutcome o = fetch_direct(r, driver, s, ev);
            if (j == 10000) { if (o != FetchOutcome::Ok || !ev.attested) return false; }
            else if (o == FetchOutcome::Ok || ev.attested || r.tr.opens != 0 || r.tr.closes != 0 || !probe.age_at_open.empty()) return false;
        }
        return true; }},
    {"walk_dial_count_is_exactly_redirect_limit_plus_one", [] {
        // For every valid limit, a long straight chain is dialed exactly limit+1 times, never more.
        for (unsigned mr = 0; mr <= MaxRedirectsCeiling; ++mr) {
            Rig r; Rig::two_hop(r); r.tr.hops.clear(); r.limits.max_redirects = mr;
            for (unsigned i = 0; i < 7; ++i) {
                const std::string u = "https://docs.example.org/p" + std::to_string(i);
                if (i == 6) r.final(u); else r.redirect(u, "/p" + std::to_string(i + 1));
            }
            RedirectingStream s(r.clock, r.res, r.tr, r.cancel, r.limits);
            StreamConnected info; const ManifestItem item{7, "https://docs.example.org/p0", "text/plain", "research", 1024};
            const bool ok = s.connect(item, info); s.close();
            if (ok || s.failure() != RedirectFailure::TooManyHops || r.tr.opens != mr + 1 || r.tr.opens != r.tr.closes ||
                s.hops_dialed() != mr + 1) return false;
        }
        return MaxAttestedHops == MaxRedirectsCeiling + 1; }},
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
