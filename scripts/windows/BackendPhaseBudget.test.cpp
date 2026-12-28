#include <engine/llama/QuickChatBudget.h>
#include <iostream>
#include <stdexcept>

static void check(bool ok) { if (!ok) throw std::runtime_error("phase budget regression"); }
using namespace nanshe::core;
using namespace nanshe::engine::llama::detail;
int main() {
    PlanInput in;
    in.now_ms = 1000;
    in.runtime_context = 2048;
    in.input_tokens = 541;
    in.client_deadline_ms = 241000;
    PlannerPolicy policy;
    auto plan = [&] { return stage_plan(in, policy, BackendKind::Cpu, true); };
    const auto old = plan_turn(in,policy);
    const auto cur = plan();
    check(old.deadline_ms == 61000 && cur.deadline_ms == 158380);
    check(cur.intent == old.intent && cur.total_tokens == old.total_tokens && cur.first_tokens == old.first_tokens);
    check(decode_limits(cur, 77822).deadline_ms == 137822);
    check(decode_limits(cur, 1001).deadline_ms == 61001);
    check(decode_limits(cur, 150000).deadline_ms == 158380);
    check(stage_plan(in, policy, BackendKind::Cpu, false).deadline_ms == old.deadline_ms);
    check(stage_plan(in, policy, BackendKind::Unverified, true).deadline_ms == old.deadline_ms);
    check(stage_plan(in, policy, BackendKind::VerifiedCuda, true).deadline_ms == old.deadline_ms);
    for (auto intent : {TaskIntent::Code, TaskIntent::Research, TaskIntent::Explain, TaskIntent::Analysis}) {
        in.intent = intent;
        check(plan().deadline_ms == plan_turn(in, policy).deadline_ms);
    }
    in.intent = TaskIntent::QuickChat;
    in.input_tokens = 2040;
    check(!plan().admitted);
    in.input_tokens = 1700;
    check(plan().deadline_ms == in.client_deadline_ms);
    in.resource_token_ceiling = 64;
    check(plan().total_tokens == 64);
    policy.hard_deadline_ms = 65000;
    check(plan().deadline_ms == 66000);
    in.client_deadline_ms = 900;
    check(plan().deadline_ms == 900);
    in.client_deadline_ms = 0;
    check(plan().deadline_ms == old.deadline_ms);
    check(after_ms(UINT64_MAX - 2, 3) == UINT64_MAX);
    std::cout << "PASS phase budget, client/service caps, other intents, device, context and token controls\n";
}
