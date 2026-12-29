#include <salix/nanshe.hpp>
#include <iostream>

int main(int argc, char** argv) {
    using namespace salix::nanshe::v1;
    if (argc < 2 || argc > 4 || (argc >= 3 && std::string(argv[2]) != "qwen4")) {
        std::cerr << "salix-chat MODEL [qwen4 [PCI-for-12-layers]]\n";
        return 2;
    }
    Config c;
    c.path = argv[1];
    if (argc >= 3) c.profile = Profile::Qwen4;
    if (argc == 4) {
        c.device = Device::CUDA;
        c.pci = argv[3];
        c.layers = 12;
    }
    Engine engine;
    Request loading;
    auto started = engine.load(c, loading);
    if (!started) { std::cerr << started.reason << '\n'; return 3; }
    Session s;
    if (!engine.open(s)) return 4;
    std::vector<Message> history;
    for (auto prompt : {"Remember the value 721.", "What value did I ask you to remember?"}) {
        Request turn;
        std::size_t shown = 0;
        std::cout << prompt << '\n';
        auto r = engine.send(s, prompt, turn, [&](std::string_view prefix) {
            std::cout << prefix.substr(shown) << std::flush;
            shown = prefix.size();
        });
        std::cout << "\nload=" << r.load << " backend=" << r.backend << " stop=" << r.reason
                  << " prompt=" << r.prompt << " evaluated=" << r.evaluated
                  << " accepted=" << r.accepted << " verified_gpu_layers=" << r.verified_gpu_layers
                  << " prefill_ms=" << r.prefill_ms << " decode_ms=" << r.decode_ms << " committed=" << r.committed << '\n';
        if (!r || r.verified_gpu_layers != c.layers || !shown || !r.committed || r.load != 1 || !engine.history(s, history)) return 5;
    }
    Diagnostics d;
    if (!engine.diagnostics(d)) return 6;
    std::cout << "messages=" << history.size() << " layers=" << d.layers << " pci_key=" << d.pci_key
              << " device_bytes=" << d.device_bytes << " model_bytes=" << d.model_bytes << '\n';
    return history.size() == 4 && engine.close(s) && engine.unload() ? 0 : 7;
}
