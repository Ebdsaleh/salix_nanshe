#include <core/ConversationHistory.h>

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using History = nanshe::core::ConversationHistory;
void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}
void scenario(const std::string& s) {
    History h;
    if (s == "first_pair") {
        require(h.append_user("Hello") && h.append_assistant("Hi"), "pair");
        const auto m = h.snapshot();
        require(m.size() == 2 && m[0].role == History::Role::User &&
                m[1].role == History::Role::Assistant && m[0].text == "Hello" &&
                m[1].text == "Hi", "order");
        require(h.bytes_in_use() == 7 && h.complete_pairs() == 1, "counters");
    } else if (s == "three_turns") {
        for (int i = 0; i < 3; ++i) {
            require(h.append_user("Ask " + std::to_string(i)), "user");
            require(h.append_assistant("Reply " + std::to_string(i)), "assistant");
        }
        require(h.complete_pairs() == 3 && h.snapshot().size() == 6, "three turns");
    } else if (s == "pending_reject") {
        require(h.append_user("one"), "first");
        require(!h.append_user("two"), "second user accepted");
        require(h.snapshot().size() == 1 && h.has_pending_user(), "changed pending");
    } else if (s == "assistant_without_user") {
        require(!h.append_assistant("reply"), "orphan assistant");
        require(h.snapshot().empty(), "changed empty");
    } else if (s == "discard_pending") {
        require(h.append_user("one") && h.discard_pending(), "discard");
        require(h.snapshot().empty() && !h.discard_pending(), "discard state");
        require(h.append_user("two") && h.append_assistant("yes"), "recovery");
    } else if (s == "pair_eviction") {
        History limited({2, 32, 128});
        for (int i = 0; i < 3; ++i) {
            require(limited.append_user("u" + std::to_string(i)) &&
                    limited.append_assistant("a" + std::to_string(i)), "pair");
        }
        auto m = limited.snapshot();
        require(m.size() == 4 && m[0].text == "u1" &&
                m[1].text == "a1" && m[2].text == "u2", "eviction");
    } else if (s == "byte_eviction") {
        History limited({5, 32, 9});
        require(limited.append_user("ab") && limited.append_assistant("cd"), "pair1");
        require(limited.append_user("ef") && limited.append_assistant("gh"), "pair2");
        require(limited.append_user("ijk"), "user");
        require(limited.snapshot().front().text == "ef" &&
                limited.bytes_in_use() == 7, "old pair not evicted");
    } else if (s == "failure_atomic") {
        History limited({2, 8, 9});
        require(limited.append_user("one") && limited.append_assistant("two"), "pair");
        require(limited.append_user("four"), "user rejected unexpectedly");
        const auto before = limited.snapshot();
        const auto bytes = limited.bytes_in_use();
        require(!limited.append_assistant("bigger"), "oversize response accepted");
        require(limited.snapshot().size() == before.size() &&
                limited.snapshot()[0].text == before[0].text &&
                limited.bytes_in_use() == bytes && limited.has_pending_user(),
                "failed append mutated history");
    } else if (s == "utf8_valid") {
        require(h.append_user("caf\xC3\xA9") &&
                h.append_assistant("\xE3\x81\x82\xF0\x9F\x90\x88"), "unicode");
        require(h.snapshot()[0].text.size() == 5, "UTF8 changed");
    } else if (s == "utf8_invalid") {
        require(!h.append_user("\xC0\xAF") && !h.append_user("\xED\xA0\x80") &&
                !h.append_user("\xF4\x90\x80\x80") &&
                !h.append_user(std::string("a\0b", 3)) &&
                !h.append_user("\x1B"), "invalid accepted");
        require(h.snapshot().empty(), "invalid changed state");
    } else if (s == "reset_isolation") {
        History other;
        require(h.append_user("secret") && other.append_user("public"), "setup");
        h.clear();
        require(h.snapshot().empty() && h.bytes_in_use() == 0 &&
                other.snapshot().size() == 1 && other.snapshot()[0].text == "public", "state leaked");
    } else if (s == "bad_limits") {
        bool threw = false;
        try { History bad({0, 100, 1000}); (void) bad; }
        catch (const std::invalid_argument&) { threw = true; }
        require(threw, "bad config allowed");
        require(!h.append_user(std::string(1025, 'x')) && h.snapshot().empty(), "big turn");
    } else {
        throw std::invalid_argument("unknown case");
    }
}
} // namespace
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try { scenario(argv[1]); std::cout << "PASS: " << argv[1] << '\n'; return 0; }
    catch (const std::exception& e) { std::cerr << "FAIL: " << argv[1] << ": " << e.what() << '\n'; return 1; }
}
