#include "Wire.h"
#include <algorithm>
#include <iostream>
#ifdef PEER_CODEC
extern "C" int transcode(int, std::uint64_t, const unsigned char *, unsigned, unsigned char *,
                         unsigned) noexcept;
#endif
using namespace interop;
template <class F> void refuses(F operation) {
    try {
        operation();
    } catch (const std::runtime_error &) {
        return;
    }
    throw std::logic_error("accepted invalid input");
}
void pipeTests();
void serviceTests();
int main() {
    pipeTests();
    serviceTests();
    Bytes session(48);
    for (unsigned j = 0; j < 32; ++j)
        session[j] = static_cast<std::uint8_t>(j);
    const auto correlation = correlate(session, std::string(32, '1'), 0);
    require(correlation == 0xc53c3e9d38f59a27ULL);
#ifdef PEER_CODEC
    unsigned char wireBuffer[1200]{};
    const std::string question = "hello";
    int size = transcode(1, correlation, reinterpret_cast<const unsigned char *>(question.data()), 5,
                         wireBuffer, 1200);
    require(size == 79 && text(Bytes(wireBuffer, wireBuffer + size), correlation, maxPrompt) == question);
    auto reply = packet(correlation, "Fixture: hello");
    size = transcode(0, correlation, reply.data(), static_cast<unsigned>(reply.size()), wireBuffer, 1200);
    require(size == 14 && std::string(wireBuffer, wireBuffer + size) == "Fixture: hello");
    reply.back() ^= 1;
    require(transcode(0, correlation, reply.data(), static_cast<unsigned>(reply.size()), wireBuffer, 1200) <
            0);
#endif
    Bytes hello{0, 64, 0, 0, 0, 4, 0, 0, 48, 0, 0, 0};
    auto l = negotiate(unpack(pack(Hello, 1, 0, hello)));
    require(l.body == legacyBody && l.prompt == legacyPrompt);
    Bytes offer;
    put(offer, maxBody, 4);
    put(offer, maxPrompt, 4);
    put(offer, features, 4);
    const auto expanded = negotiate(unpack(pack(Hello, 1, 0, offer)));
    require(expanded.body == maxBody && expanded.prompt == maxPrompt);
    for (const auto offset : {0u, 4u}) {
        auto bad = offer;
        ++bad[offset];
        refuses([&] { negotiate(unpack(pack(Hello, 1, 0, bad))); });
    }
    const std::string glyph = "\xf0\x9f\x8c\xbf";
    const auto user = std::string(maxPrompt - 4, 'a') + glyph;
    require(admitPrompt(packet(42, user), 42, expanded.prompt).user == user);
    refuses([&] { admitPrompt(packet(42, user), 42, legacyPrompt); });
    refuses([&] { admitPrompt(packet(42, user + "x"), 42, expanded.prompt); });
    refuses([&] { packet(42, user.substr(0, user.size()-1)); });
    const auto replyText = std::string(maxBody - 4, 'b') + glyph;
    auto record = pack(Body, 2, 1, packet(42, replyText));
    require(text(unpack(record).payload, 42, maxBody) == replyText);
    refuses([&] { text(unpack(record).payload, 42, legacyBody); });
    refuses([&] { packet(42, replyText + "x"); });
    record.pop_back();
    refuses([&] { unpack(record); });
    std::cout << "PASS legacy and capacity/1 offers, UTF-8 edges, oversize and truncated Body\n";
    hello[8] = 16;
    refuses([&] { negotiate(unpack(pack(Hello, 1, 0, hello))); });
    const auto p = packet(42, "abc");
    const auto wire = pack(Prompt, 2, 0, p);
    require(text(unpack(wire).payload, 42, 3) == "abc");
    for (std::size_t i = 0; i < p.size(); ++i) {
        auto bad = p;
        bad[i] ^= 1;
        refuses([&] { text(bad, 42, 3); });
    }
    auto truncated = wire;
    while (!truncated.empty()) {
        truncated.pop_back();
        refuses([&] { unpack(truncated); });
    }
    refuses([&] { text(p, 41, 3); });
    refuses([&] { text(p, 42, 2); });
    refuses([&] { packet(0, "abc"); });
    refuses([&] { packet(42, "<|assistant|>"); });
    auto cap = packet(42, std::string(maxBody, 'a'));
    require(text(cap, 42, maxBody).size() == maxBody);
    auto wrong = pack(Body, 2, 1, cap);
    wrong.push_back(0);
    refuses([&] { unpack(wrong); });
    Bytes nonce(16, 3), control = nonce;
    put(control, 42, 8);
    Frame c{Cancel, 2, 8, control};
    validateCancel(c, nonce, 42, 8);
    refuses([&] { validateCancel(c, nonce, 42, 7); });
    refuses([&] { validateCancel(c, nonce, 43, 8); });
    c.sequence = 9;
    refuses([&] { validateCancel(c, nonce, 42, 9); });
    require(cancelReply({Worker::CancelResult::AlreadyFinished, Worker::RequestPhase::Finished}, 2) ==
            Bytes({4, 0, 3, 0, 2, 0, 0, 0}));
    refuses([] { cancelReply({}, 1); });
    std::cout << "PASS NSH2 framing, SDP1 mutations, caps, cancellation and refusal vectors\n";
}
