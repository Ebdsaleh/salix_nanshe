// Local Windows named-pipe diagnostic client, not a model chatbot yet.
#include <platform/windows/WindowsNamedPipeTransport.h>

#include <iostream>
#include <string>

int main() {
    using nanshe::platform::windows::DefaultPipeName;
    using nanshe::platform::windows::PipeResponse;
    using nanshe::platform::windows::query_named_pipe;
    using nanshe::transport::FrameType;

    std::cout
        << "[Nanshe DEV] Interactive named-pipe transport test (NO AI).\n"
        << "Type 'quit' or 'exit' to leave the client.\n";

    std::string prompt;
    while (true) {
        std::cout << "\nYou> " << std::flush;
        if (!std::getline(std::cin, prompt) ||
            prompt == "quit" || prompt == "exit") {
            break;
        }

        PipeResponse response{};
        if (!query_named_pipe(DefaultPipeName, prompt, response)) {
            std::cerr << "[Nanshe DEV] Local server unavailable or request failed.\n";
            continue;
        }

        if (response.type == FrameType::Error) {
            std::cerr << "[Nanshe DEV] Server rejected request: "
                      << response.text << '\n';
        } else {
            std::cout << "Nanshe DEV> " << response.text << '\n';
        }
    }

    return 0;
}
