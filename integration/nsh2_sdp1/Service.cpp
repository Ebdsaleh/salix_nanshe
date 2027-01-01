#include "Service.h"
#include <engine/llama/QuickChatBudget.h>
#include <charconv>
#include <core/GenerationTurn.h>
#include <core/InferencePlanner.h>
#include <core/StagePrompt.h>
#include <limits>
#include <set>

namespace interop {
using namespace core;
void ModelPolicy::promptComplete(p1::TurnDeadlines &d, Id connected, Id prompted) const {
    d.prompt_complete(prompted);
    if (!generationMs) return;
    // Opt-in at trusted launch, before any settlement trigger. Keep Profile 1
    // handshake, early seal, cancellation and Final grace windows unchanged.
    using nanshe::engine::llama::detail::after_ms;
    d.turn = after_ms(prompted, generationMs);
    d.accepted = std::min(d.accepted, d.turn);
    d.delivery = d.settlement = after_ms(d.turn, 10000);
    d.receipt = after_ms(connected, generationMs + 25000ULL);
}
void ModelPolicy::validateResident(bool supervised, bool report, bool offlineChat) const {
    validate(false);
    require(supervised && !report && offlineChat && ((gpuLayers != 0) == (cudaKey != 0)));
}
void ModelPolicy::validate(bool fixture) const {
    require(!cudaKey || gpuLayers);
    require(poolWaitMs <= 5000 && (!fixture || !poolWaitMs));
    require(leaseMs >= 250 && leaseMs <= 30000 && (!poolVramMiB || gpuLayers));
    require(!fixture || (!poolMiB && !poolVramMiB && leaseMs == 30000));
    namespace budget = nanshe::engine::llama::detail;
    require(!generationMs || (!fixture && generationMs >= 1000 && generationMs <= budget::MaxTurnMs));
    require(context >= 256 && context <= (generationMs ? budget::MaxLongContext : 2048u) && context % 256 == 0 && (!vramMiB || gpuLayers));
    require(!fixture || (!rssMiB && !vramMiB && context == 2048));
    require(loadMs >= 1 && loadMs <= 120000 && (!fixture || (!ramMiB && loadMs == 120000)));
    require(threads && threads <= 4 && gpuLayers <= 128 && tokens <= (generationMs ? budget::MaxLongOutput : PlannerPolicy{}.max_total_tokens));
    require(!fixture || (!qwen && !gpuLayers && !modelMiB && threads == 4));
}
std::vector<std::string> ModelPolicy::arguments(bool fixture) const {
    validate(fixture);
    std::vector<std::string> result;
    if (poolWaitMs)
        result.push_back("--pool-wait-ms=" + std::to_string(poolWaitMs));
    if (poolMiB)
        result.push_back("--pool-mib=" + std::to_string(poolMiB));
    if (poolVramMiB)
        result.push_back("--pool-vram-mib=" + std::to_string(poolVramMiB));
    if (leaseMs != 30000)
        result.push_back("--lease-ms=" + std::to_string(leaseMs));
    if (generationMs)
        result.push_back("--generation-ms=" + std::to_string(generationMs));
    if (context != 2048)
        result.push_back("--context=" + std::to_string(context));
    if (rssMiB)
        result.push_back("--rss-mib=" + std::to_string(rssMiB));
    if (vramMiB)
        result.push_back("--vram-mib=" + std::to_string(vramMiB));
    if (ramMiB)
        result.push_back("--ram-mib=" + std::to_string(ramMiB));
    if (loadMs != 120000)
        result.push_back("--load-ms=" + std::to_string(loadMs));
    if (tokens)
        result.push_back("--tokens=" + std::to_string(tokens));
    if (threads != 4)
        result.push_back("--threads=" + std::to_string(threads));
    if (modelMiB)
        result.push_back("--model-mib=" + std::to_string(modelMiB));
    if (cudaKey)
        result.push_back("--cuda-key=" + std::to_string(cudaKey));
    if (gpuLayers)
        result.push_back("--gpu-layers=" + std::to_string(gpuLayers));
    return result;
}
ModelPolicy options(const std::string &backend, const std::vector<std::string> &args) {
    ModelPolicy p;
    p.qwen = backend == "qwen4";
    const bool fixture = backend == "fixture";
    require(fixture || p.qwen || backend == "granite");
    std::set<std::string> seen;
    for (const auto &arg : args) {
        const auto equal = arg.find('=');
        require(equal != std::string::npos && arg.size() <= 26);
        const auto name = arg.substr(0, equal);
        require(seen.insert(name).second);
        unsigned n = 0;
        auto parsed = std::from_chars(arg.data() + equal + 1, arg.data() + arg.size(), n);
        require(parsed.ec == std::errc{} && parsed.ptr == arg.data() + arg.size() &&
                std::to_string(n) == arg.substr(equal + 1));
        if (name == "--tokens" && n)
            p.tokens = n;
        else if (!fixture && name == "--pool-mib" && n)
            p.poolMiB = n;
        else if (!fixture && name == "--pool-vram-mib" && n)
            p.poolVramMiB = n;
        else if (!fixture && name == "--pool-wait-ms" && n)
            p.poolWaitMs = n;
        else if (!fixture && name == "--lease-ms")
            p.leaseMs = n;
        else if (!fixture && name == "--generation-ms" && n)
            p.generationMs = n;
        else if (!fixture && name == "--context")
            p.context = n;
        else if (!fixture && name == "--rss-mib" && n)
            p.rssMiB = n;
        else if (!fixture && name == "--vram-mib" && n)
            p.vramMiB = n;
        else if (!fixture && name == "--ram-mib" && n)
            p.ramMiB = n;
        else if (!fixture && name == "--load-ms")
            p.loadMs = n;
        else if (!fixture && name == "--cuda-key" && n)
            p.cudaKey = n;
        else if (!fixture && name == "--gpu-layers")
            p.gpuLayers = n;
        else if (!fixture && name == "--threads")
            p.threads = n;
        else if (!fixture && name == "--model-mib" && n)
            p.modelMiB = n;
        else
            require(false);
    }
    p.validate(fixture);
    return p;
}
ResourcePolicy resources(const ModelPolicy &p) {
    p.validate(false);
    ResourcePolicy r;
    r.require_known_memory = true;
    r.approved_gpu_layers = static_cast<int>(p.gpuLayers);
    r.thread_ceiling = p.threads;
    r.max_ram_commit = Id(p.modelMiB) << 20;
    return r;
}
LoadAdmission admitWeights(const ModelPolicy &p, Id bytes, const CapSample &host, Id now) {
    require(bytes > 0);
    // Charge the entire weight file even if the backend maps it. Not a peak RSS
    // prediction.
    ModelFootprint f;
    f.file_bytes = bytes;
    f.weights_memory_mapped = false;
    return admit_model_load(host, resources(p), f, now);
}
bool Pressure::poll(Id now, CapSample (*sample)(Id)) {
    if (!stop && now >= next) {
        const auto host = sample(now);
        stop = !host.ram_available || !sample_fresh(host, policy, now) || memory_pressure(host, policy, now);
        next = now > UINT64_MAX - 250 ? UINT64_MAX : now + 250;
    }
    return stop;
}
namespace {
std::string quote(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '\r')
            out += "\\r";
        else if (c == '\n')
            out += "\\n";
        else {
            if (c == '\\')
                out += '\\';
            out += c;
        }
    }
    return out;
}
GenerationResult interrupted(const TypedTurnOptions &opts, StopReason reason) {
    GenerationResult r;
    r.intent = opts.intent;
    r.stop = reason;
    r.outcome = reason == StopReason::Cancelled ? TurnOutcome::Cancelled : TurnOutcome::Failed;
    return r;
}
} // namespace
GenerationResult boundedStage(const std::vector<PairText> &pairs, const std::string &current,
                              const TypedTurnOptions &opts, const Stage &call) {
    require(pairs.size() <= 4 && literal(current));
    static_assert(maxPrompt + sizeof("Current user: ") - 1 == kMaxStageUserBytes);
    std::string body = "Current user: " + current;
    require(body.size() <= kMaxStageUserBytes);
    std::vector<std::size_t> cuts;
    for (auto i = pairs.rbegin(); i != pairs.rend(); ++i) {
        auto pair = "Prior user: " + quote(i->first) + "\nPrior assistant: " + quote(i->second) + "\n";
        if (pair.size() > kMaxStageUserBytes - body.size())
            break;
        cuts.push_back(pair.size());
        body = pair + body;
    }
    require(literal(body));
    for (;;) {
        if (opts.cancel && opts.cancel->load())
            return interrupted(opts, StopReason::Cancelled);
        if (opts.client_deadline_ms && SteadyMonoClock{}.now_ms() >= opts.client_deadline_ms)
            return interrupted(opts, StopReason::Deadline);
        if (opts.pressure && (*opts.pressure)())
            return interrupted(opts, StopReason::ResourcePressure);
        auto r = call(body, opts);
        r.context_pairs_omitted = static_cast<unsigned>(pairs.size() - cuts.size());
        if (r.outcome != TurnOutcome::Refused || r.failure != InferenceFailureCode::ContextLimit ||
            r.stop != StopReason::AdmissionRefused || !result_invariants_hold(r) || r.history_committed)
            return r;
        if (cuts.empty()) {
            // A refusal with diagnostic zero cannot be serialized under Profile 1.
            if (r.diagnostic == DiagnosticCode::None)
                r.diagnostic = DiagnosticCode::BadInput;
            return r;
        }
        body.erase(0, cuts.back());
        cuts.pop_back();
    }
}
bool citationMatches(const std::string &s) {
    bool cited = false;
    for (std::size_t i = 0; i + 1 < s.size(); ++i) {
        if (s[i] != '[' || s[i + 1] < '0' || s[i + 1] > '9')
            continue;
        if (s.compare(i, 3, "[1]") != 0)
            return false;
        cited = true;
    }
    return cited;
}
void checkOutput(GenerationResult &r, bool research) {
    // Do not promote an ungrounded answer. Evidence remains separate from model
    // text.
    if (r.body.empty())
        return;
    if (!literal(r.body)) {
        r.body.clear();
        r.counters.body_bytes = 0;
        r.outcome = TurnOutcome::Failed;
        r.stop = StopReason::InvalidOutput;
        r.check = StructureCheck::NotRun;
        r.failure = InferenceFailureCode::UnsafeOutput;
        r.diagnostic = DiagnosticCode::UnsafeLiteral;
    } else if (research && r.outcome == TurnOutcome::Completed && !citationMatches(r.body)) {
        r.outcome = TurnOutcome::Partial;
        r.check = StructureCheck::Invalid;
    }
}
} // namespace interop
