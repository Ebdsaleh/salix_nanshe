#include <salix/nanshe.hpp>
#include <iostream>
#include <chrono>
#include <thread>
#include <type_traits>

namespace api = salix::nanshe::v1;
static_assert(api::api_version == 1);
static_assert(!std::is_copy_constructible_v<api::Engine>);
static_assert(!std::is_copy_constructible_v<api::Request>);
#define CHECK(expr) do { if (!(expr)) { std::cerr << "FAIL " << __LINE__ << " " #expr "\n"; return 1; } } while (false)

int main(int argc, char** argv) {
    using namespace api;
    CHECK(argc == 2 || argc == 3);
    Config cpu;
    cpu.path = argv[1];
    Engine e;
    Session a, b;
    Diagnostics d;
    if (argc == 3) {
        Request start, again;
        CHECK(e.load(cpu, start) && e.open(a));
        std::this_thread::sleep_for(std::chrono::seconds(32));
        CHECK(e.diagnostics(d) && d.loaded);
        std::this_thread::sleep_for(std::chrono::seconds(29));
        CHECK(e.diagnostics(d) && !d.loaded && d.unloads == 1 && d.last_retirement == "idle");
        CHECK(e.load(cpu, again) && e.close(a).status == Status::InvalidSession);
        std::cout << "PASS idle renewal, retirement and readmission\n";
        return 0;
    }
    CHECK(e.open(a).status == Status::NotLoaded);
    auto load = [&](Config config) {
        Request r;
        auto result = e.load(config, r);
        std::cout << "load " << result.reason << '\n';
        return result;
    };
    Config bad = cpu;
    bad.path += ".absent";
    CHECK(load(bad).status == Status::StartupFailed);
    bad = cpu;
    bad.ram_mib = 1;
    CHECK(load(bad).status == Status::StartupFailed);
    bad = cpu;
    bad.layers = 1;
    CHECK(load(bad).status == Status::Invalid);
    bad.device = Device::CUDA;
    bad.pci = "invalid";
    CHECK(load(bad).status == Status::Invalid);
    bad.pci = "0000:fe:1f.7";
    CHECK(load(bad).status == Status::StartupFailed);
    Request early;
    CHECK(early.cancel() && e.load(cpu, early).status == Status::Cancelled);
    CHECK(e.diagnostics(d) && !d.loaded && d.loads == 0);
    CHECK(load(cpu) && load(cpu).status == Status::Busy);
    Engine other;
    Request duplicate;
    CHECK(other.load(cpu, duplicate).status == Status::Busy);
    CHECK(e.open(a) && e.open(b));
    Session extra[7];
    for (int i=0; i<6; ++i) CHECK(e.open(extra[i]));
    CHECK(e.open(extra[6]).status == Status::Capacity);
    std::vector<Message> h;
    CHECK(other.history(a,h).status == Status::InvalidSession);
    Request invalid;
    CHECK(e.send(a, "hi", invalid, {}, 240001).status == Status::Invalid);
    CHECK(e.send(a, std::string(1025,'x'), invalid).status == Status::Invalid);
    CHECK(e.send(a, "<|assistant|>", invalid).status == Status::Invalid);
    CHECK(invalid.cancel() && e.send(a, "hi", invalid).status == Status::Cancelled);
    CHECK(e.history(a,h) && h.empty());

    Request first;
    std::vector<std::string> events;
    const auto one = e.send(a, "remember 123", first, [&](auto prefix){ events.emplace_back(prefix); });
    events.emplace_back("terminal");
    CHECK(one && one.committed && one.accepted == 2 && one.evaluated == one.prompt);
    CHECK(one.backend == "cpu" && one.text == "Hello synthetic");
    CHECK((events == std::vector<std::string>{"Hello","Hello synthetic","terminal"}));
    CHECK(!first.cancel() && e.send(a, "again", first).status == Status::Used);
    CHECK(e.history(a,h) && h.size() == 2 && !h[0].assistant && h[0].text=="remember 123");
    CHECK(h[1].assistant && h[1].text == one.text);
    CHECK(e.history(b,h) && h.empty());

    Request stop;
    unsigned calls = 0;
    bool won = false, busy = false;
    auto partial = e.send(a, "cancel", stop, [&](auto) {
        ++calls;
        busy = e.unload().status == Status::Busy;
        std::thread stopper([&]{ won = stop.cancel(); });
        stopper.join();
    });
    std::cout << "cancel callbacks=" << calls << " accepted=" << partial.accepted
              << " committed=" << partial.committed << '\n';
    CHECK(won && busy && calls == 1 && !partial.committed && !stop.cancel());
    CHECK(partial.status == Status::Cancelled && partial.accepted > 0);
    Request callback, cut;
    auto failed = e.send(a, "throw", callback, [](auto){ throw 1; });
    CHECK(failed.status == Status::CallbackFailed && !failed.committed);
    auto limited = e.send(a, "limit", cut, {}, 240000, 1);
    CHECK(limited.status == Status::Partial && !limited.committed && limited.accepted == 1);
    CHECK(e.history(a,h) && h.size() == 2 && h[1].text == one.text);

    Request second, isolated;
    auto two = e.send(a, "recall", second);
    auto clean = e.send(b, "recall", isolated);
    std::cout << "same load=" << two.load << " second prompt=" << two.prompt
              << " isolated prompt=" << clean.prompt << '\n';
    CHECK(two && clean && two.load == one.load && two.prompt > clean.prompt && !two.omitted_pairs);
    CHECK(e.history(a,h) && h.size() == 4 && h[2].text == "recall");
    CHECK(e.history(b,h) && h.size() == 2 && h[0].text == "recall");
    CHECK(e.close(a) && e.history(a,h).status == Status::InvalidSession);
    CHECK(e.diagnostics(d) && d.loaded && d.loads == 1 && !d.device_bytes && !d.layers);
    CHECK(e.unload() && e.unload() && load(cpu));
    Session fresh;
    CHECK(e.open(fresh) && e.history(fresh,h) && h.empty());
    CHECK(e.history(b,h).status == Status::InvalidSession);
    CHECK(e.diagnostics(d) && d.loads == 2 && d.unloads == 1 && d.model_bytes > 0);
    CHECK(e.unload() && e.diagnostics(d) && !d.loaded && d.unloads == 2);
    std::cout << "PASS API v1\n";
}
