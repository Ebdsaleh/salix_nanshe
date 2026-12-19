// Real, deterministic contract tests for production PromptRequestProcessor.
// These never load llama.cpp or require sockets, a model or a GPU.
#include <core/PromptRequestProcessor.h>

#include <cstddef>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using nanshe::core::IEngine;
using nanshe::core::PromptRequestProcessor;
using nanshe::core::PromptStatus;

struct FakeEngine final : IEngine {
    int calls = 0;
    std::string seen;
    std::string reply = "model answer";
    bool throw_on_predict = false;

    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string& prompt) override {
        ++calls;
        seen = prompt;
        if (throw_on_predict) {
            throw std::runtime_error("secret backend diagnostic");
        }
        return reply;
    }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
};

void check(bool condition, const std::string& label) {
    if (!condition) {
        throw std::runtime_error(label);
    }
}

void test(const std::string& scenario) {
    FakeEngine engine;
    PromptRequestProcessor processor(engine, 4);

    if (scenario == "forward") {
        const auto result = processor.process("ping");
        check(result.status == PromptStatus::Ok, "valid prompt rejected");
        check(result.text == "model answer", "response not forwarded");
        check(engine.calls == 1 && engine.seen == "ping", "engine invocation wrong");
    } else if (scenario == "empty_prompt") {
        const auto result = processor.process("");
        check(result.status == PromptStatus::EmptyPrompt, "empty prompt accepted");
        check(result.text.empty() && engine.calls == 0, "empty prompt invoked engine");
    } else if (scenario == "exact_limit") {
        const auto result = processor.process("1234");
        check(result.status == PromptStatus::Ok, "exact boundary must be accepted");
        check(engine.calls == 1, "exact boundary was not dispatched");
    } else if (scenario == "over_limit") {
        const auto result = processor.process("12345");
        check(result.status == PromptStatus::PromptTooLarge, "oversize accepted");
        check(result.text.empty() && engine.calls == 0, "oversize dispatched");
    } else if (scenario == "multibyte_limit") {
        // UTF-8: two euro signs occupy six bytes, despite two code points.
        const std::string utf8 = "\xE2\x82\xAC\xE2\x82\xAC";
        const auto result = processor.process(utf8);
        check(result.status == PromptStatus::PromptTooLarge, "UTF-8 byte limit bypassed");
        check(engine.calls == 0, "oversize UTF-8 request dispatched");
    } else if (scenario == "backend_failure") {
        engine.throw_on_predict = true;
        const auto result = processor.process("ping");
        check(result.status == PromptStatus::EngineFailure, "engine exception escaped");
        check(result.text.empty(), "raw backend diagnostic escaped");
        check(engine.calls == 1, "backend must be invoked");
    } else if (scenario == "zero_limit") {
        bool rejected = false;
        try {
            PromptRequestProcessor invalid(engine, 0);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        check(rejected, "zero limit must be rejected");
        check(engine.calls == 0, "invalid construction invoked engine");
    } else if (scenario == "empty_response") {
        engine.reply.clear();
        const auto result = processor.process("ping");
        check(result.status == PromptStatus::Ok, "empty engine reply must be OK");
        check(result.text.empty(), "empty engine reply mutated");
        check(engine.calls == 1, "request not dispatched");
    } else {
        throw std::invalid_argument("unknown test scenario: " + scenario);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Expected exactly one scenario argument" << std::endl;
        return 2;
    }
    try {
        test(argv[1]);
        std::cout << "PASS: " << argv[1] << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << argv[1] << ": " << error.what() << std::endl;
        return 1;
    }
}
