#ifndef SALIX_NANSHE_BICP_WORKER_STAGE_RUNNER_H
#define SALIX_NANSHE_BICP_WORKER_STAGE_RUNNER_H
// Runs BICP stages on the EXISTING InferenceWorker (same FIFO, same single decode thread):
// one submit_stage() at a time, waits for its typed result, and turns the parent task's
// cancellation into worker cancellation (pending job removed, active job stopped at the next
// token boundary). Not a scheduler: it never has more than one stage outstanding.
#include <bicp/Bicp.h>
#include <core/InferenceWorker.h>
#include <functional>

namespace nanshe::bicp {
class WorkerStageRunner final : public StageRunner {
public:
    WorkerStageRunner(core::InferenceWorker& worker, const std::function<bool()>* pressure = nullptr)
        : worker_(worker), pressure_(pressure) {}
    core::GenerationResult run(const StageRequest& request, const std::atomic<bool>& cancel) override;
private:
    core::InferenceWorker& worker_;
    const std::function<bool()>* pressure_;
};
} // namespace nanshe::bicp
#endif
