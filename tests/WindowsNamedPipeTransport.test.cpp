#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <platform/windows/WindowsNamedPipeTransport.h>

#include <cstddef>
#include <chrono>
#include <thread>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using nanshe::core::IEngine;
using nanshe::platform::windows::NamedPipeServer;
using nanshe::platform::windows::PipeResponse;
using nanshe::platform::windows::query_named_pipe;
using nanshe::transport::FrameType;
using nanshe::transport::MaxPromptBytes;
using nanshe::transport::MaxResponseBytes;

struct FakeEngine final : IEngine {
    std::string seen;
    std::string response = "mock response";
    int calls = 0;
    bool throws = false;
    std::chrono::milliseconds delay{0};

    bool load_model_asset(const std::string&) override { return true; }
    void unload_model_asset() override {}
    std::string predict_next_sequence(const std::string& prompt) override {
        ++calls;
        seen = prompt;
        if (delay.count() > 0) std::this_thread::sleep_for(delay);
        if (throws) throw std::runtime_error("sensitive internal failure");
        return response;
    }
    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void test(const std::string& name) {
    FakeEngine fake;
    NamedPipeServer server(fake);

    if (name == "invalid_timeout") {
        PipeResponse answer{};
        require(!query_named_pipe(nanshe::platform::windows::DefaultPipeName,
                                  "prompt", answer, 0),
                "zero response timeout accepted");
        require(!query_named_pipe(nanshe::platform::windows::DefaultPipeName,
                                  "prompt", answer, 120001),
                "unbounded response timeout accepted");
        require(fake.calls == 0, "invalid timeout invoked engine");
        return;
    }

    if (name == "reject_remote_name") {
        require(!server.serve_once(LR"(\\somehost\pipe\salix-nanshe-v1)"),
                "remote pipe name accepted");
        return;
    }

    if (name == "oversize_client") {
        PipeResponse reply{};
        require(!query_named_pipe(
                    nanshe::platform::windows::DefaultPipeName,
                    std::string(static_cast<std::size_t>(MaxPromptBytes) + 1U, 'x'),
                    reply),
                "oversized client prompt accepted");
        require(fake.calls == 0, "oversized prompt dispatched");
        return;
    }

    if (name == "slow_response_custom" || name == "short_response_timeout") {
        fake.delay = std::chrono::milliseconds(250);
    }
    if (name == "backend_failure") fake.throws = true;
    if (name == "response_too_large") {
        fake.response.assign(static_cast<std::size_t>(MaxResponseBytes) + 1U, 'x');
    }

    const std::wstring pipe_name =
        std::wstring(LR"(\\.\pipe\salix-nanshe-qa-)") +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::wstring(name.begin(), name.end());
    if (name == "two_requests") {
        auto server_future = std::async(
            std::launch::async, [&server, &pipe_name] {
                return server.serve_once(pipe_name) && server.serve_once(pipe_name);
            });
        PipeResponse first{};
        PipeResponse second{};
        const bool first_ok = query_named_pipe(pipe_name, "first", first);
        const bool second_ok = first_ok &&
            query_named_pipe(pipe_name, "second", second);
        const bool server_ok = server_future.get();
        require(first_ok && second_ok && server_ok, "sequential pipe cycle failed");
        require(first.type == FrameType::Response &&
                second.type == FrameType::Response,
                "wrong frame types on repeated connection");
        require(first.text == "mock response" &&
                second.text == "mock response",
                "repeated response mismatch");
        require(fake.calls == 2 && fake.seen == "second",
                "engine did not process two sequential requests");
        return;
    }

    auto server_future = std::async(
        std::launch::async, [&server, &pipe_name] {
            return server.serve_once(pipe_name);
        });

    const std::string prompt = (name == "empty_prompt")
        ? std::string{} : (name == "exact_limit")
        ? std::string(MaxPromptBytes, 'p') : std::string("hello");
    PipeResponse answer{};
    const std::uint32_t timeout_ms =
        name == "short_response_timeout" ? 50U :
        name == "slow_response_custom" ? 2000U : 5000U;
    const bool client_ok = query_named_pipe(pipe_name, prompt, answer, timeout_ms);
    const bool server_ok = server_future.get();

    if (name == "short_response_timeout") {
        require(!client_ok, "response wait timeout was ignored");
        require(fake.calls == 1 && fake.seen == prompt,
                "timeout did not exercise live backend");
        return;
    }

    require(client_ok, "named-pipe client operation failed");
    require(server_ok, "named-pipe server operation failed");

    if (name == "forward" || name == "exact_limit" ||
        name == "slow_response_custom") {
        require(answer.type == FrameType::Response, "expected response frame");
        require(answer.text == "mock response", "response content changed");
        require(fake.calls == 1 && fake.seen == prompt, "engine was not called correctly");
    } else if (name == "empty_prompt") {
        require(answer.type == FrameType::Error, "empty prompt accepted");
        require(fake.calls == 0, "empty prompt invoked engine");
    } else if (name == "backend_failure") {
        require(answer.type == FrameType::Error, "backend exception escaped");
        require(answer.text.find("sensitive") == std::string::npos, "internal error exposed");
        require(fake.calls == 1, "backend was not invoked");
    } else if (name == "response_too_large") {
        require(answer.type == FrameType::Error, "oversized backend response sent");
        require(answer.text.size() < 128U, "response limit not applied");
        require(fake.calls == 1, "backend was not called");
    } else {
        throw std::invalid_argument("Unknown scenario");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        test(argv[1]);
        std::cout << "PASS: " << argv[1] << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << argv[1] << ": " << e.what() << '\n';
        return 1;
    }
}
