// Explicitly non-AI local transport demonstration. Never enable tools or load models here.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <platform/windows/WindowsNamedPipeTransport.h>

#include <atomic>
#include <cstddef>
#include <iostream>
#include <string>

namespace {

std::atomic<bool> stop_requested{false};

BOOL WINAPI on_console_event(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        stop_requested.store(true);
        return TRUE;
    }
    return FALSE;
}

class DevelopmentEchoEngine final : public nanshe::core::IEngine {
public:
    bool load_model_asset(const std::string&) override { return false; }
    void unload_model_asset() override {}

    std::string predict_next_sequence(const std::string& prompt) override {
        return "DEV ECHO (NOT AI): " + prompt;
    }

    std::size_t get_memory_footprint() const override { return 0; }
    void clear_compute_state() override {}
};

} // namespace

int main() {
    if (!SetConsoleCtrlHandler(on_console_event, TRUE)) {
        std::cerr << "[Nanshe DEV] Cannot install console stop handler.\n";
        return 2;
    }

    DevelopmentEchoEngine engine;
    nanshe::platform::windows::NamedPipeServer server(engine);
    std::cout
        << "[Nanshe DEV] Local named-pipe demonstrator. NO AI model loaded.\n"
        << "[Nanshe DEV] Run 'nanshe client' in another CMD window.\n"
        << "[Nanshe DEV] Press Ctrl+C here to stop.\n";

    // Each accept has a bounded wait; Ctrl+C is checked between accepts.
    // This is not a Windows Service Control Manager implementation.
    while (!stop_requested.load()) {
        if (!server.serve_once() && !stop_requested.load()) {
            Sleep(50);
        }
    }
    SetConsoleCtrlHandler(on_console_event, FALSE);
    std::cout << "[Nanshe DEV] Server stopped.\n";
    return 0;
}
