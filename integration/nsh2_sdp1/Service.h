#pragma once
#include "Wire.h"
#include <core/ResourceGovernor.h>
#include <functional>

namespace interop {
// Local controller settings only. Never deserialize these from the NSH2
// connection.
struct ModelPolicy {
    bool qwen = false;
    unsigned threads = 4, gpuLayers = 0, tokens = 0, modelMiB = 0;
    unsigned ramMiB = 0, loadMs = 120000;
    unsigned context = 2048, rssMiB = 0, vramMiB = 0;
    unsigned poolMiB = 0, poolVramMiB = 0, leaseMs = 30000, poolWaitMs = 0;
    // Nonzero physical PCI bucket required for supervised resident CUDA.
    unsigned cudaKey = 0;
    // Nonzero only for trusted, supervised resident long-form launches.
    unsigned generationMs = 0;
    void validate(bool fixture) const;
    void promptComplete(p1::TurnDeadlines &, Id connected, Id prompted) const;
    void validateResident(bool supervised, bool report, bool offlineChat) const;
    std::vector<std::string> arguments(bool fixture) const;
};
ModelPolicy options(const std::string &backend, const std::vector<std::string> &args);
core::ResourcePolicy resources(const ModelPolicy &policy);
core::LoadAdmission admitWeights(const ModelPolicy &, Id bytes, const core::CapSample &, Id now);
class Pressure {
    core::ResourcePolicy policy;
    Id next = 0;
    bool stop = false;

  public:
    explicit Pressure(const ModelPolicy &p) : policy(resources(p)) {}
    bool poll(Id now, core::CapSample (*sample)(Id) = core::sample_host);
};
using Stage = std::function<core::GenerationResult(const std::string &, const core::TypedTurnOptions &)>;
using PairText = std::pair<std::string, std::string>;
// Calls the model again only for a proven pre-decode context refusal.
core::GenerationResult boundedStage(const std::vector<PairText> &, const std::string &current,
                                    const core::TypedTurnOptions &, const Stage &);
bool citationMatches(const std::string &answer);
void checkOutput(core::GenerationResult &, bool research);
} // namespace interop
