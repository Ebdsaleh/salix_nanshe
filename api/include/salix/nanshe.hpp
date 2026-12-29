#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace salix::nanshe::v1 {
inline constexpr unsigned api_version = 1;
enum class Profile { Granite33, Qwen4 };
enum class Device { CPU, CUDA };
struct Config {
    std::string path;
    Profile profile = Profile::Granite33;
    Device device = Device::CPU;
    std::string pci;
    unsigned layers = 0, vram_mib = 0, ram_mib = 0, threads = 4;
    unsigned context = 2048, load_ms = 120000, pool_mib = 0, pool_vram_mib = 0;
};
enum class Status { Ok, Busy, Invalid, NotLoaded, InvalidSession, Capacity, Cancelled,
                    Used, StartupFailed, CallbackFailed, Failed, Partial, Refused };
struct Result {
    Status status;
    std::string reason;
    explicit operator bool() const noexcept { return status == Status::Ok; }
};
struct Reply : Result {
    std::string text, backend;
    std::uint64_t load = 0, prefill_ms = 0, decode_ms = 0, total_ms = 0;
    unsigned prompt = 0, evaluated = 0, sampled = 0, accepted = 0, omitted_pairs = 0;
    unsigned verified_gpu_layers = 0;
    bool committed = false, excerpted = false;
    explicit Reply(Status s, std::string why) : Result{s, std::move(why)} {}
};
struct Diagnostics {
    bool loaded = false;
    std::uint64_t loads = 0, unloads = 0, model_bytes = 0, device_bytes = 0;
    unsigned pci_key = 0, layers = 0, context = 0;
    std::string last_retirement;
};
struct Message { bool assistant; std::string text; };
class Session {
    friend class Engine;
    std::weak_ptr<const int> owner;
    std::uint64_t id = 0;
};
class Request {
    friend class Engine;
    enum State { Fresh, Active, Stopped, Done };
    std::atomic<State> state{Fresh};
    std::atomic<bool> stop{false};
    bool begin() noexcept;
    bool seal() noexcept;
public:
    // One request per load or send. May be called from any thread.
    bool cancel() noexcept;
};
// Each preview replaces the previous prefix. View expires on callback return.
// Only the synchronous return is terminal. Never destroy the engine in a callback.
using Preview = std::function<void(std::string_view)>;
class Engine final {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Result load(const Config&, Request&);
    Result unload();
    Result open(Session&);
    Result close(const Session&);
    Result history(const Session&, std::vector<Message>&);
    Result diagnostics(Diagnostics&);
    Reply send(const Session&, std::string_view, Request&, Preview = {},
               unsigned deadline_ms = 240000, unsigned max_tokens = 0);
};
} // namespace salix::nanshe::v1
