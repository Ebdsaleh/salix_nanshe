#include "AttachmentStage.h"
#include <llama.h>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif
namespace interop {
ap1::D digestModel(const std::filesystem::path &path, Id size, const Startup &startup) {
    // Use the platform streaming API. Never map or duplicate the full weight file.
    std::ifstream in(path, std::ios::binary);
    demand(in.good(), Start::FileRead);
    Bytes buffer(256 * 1024);
    ap1::D d{};
#ifdef _WIN32
    struct Hasher {
        BCRYPT_ALG_HANDLE alg{};
        BCRYPT_HASH_HANDLE h{};
        ~Hasher() {
            if (h)
                BCryptDestroyHash(h);
            if (alg)
                BCryptCloseAlgorithmProvider(alg, 0);
        }
    } state;
    demand(BCryptOpenAlgorithmProvider(&state.alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
               BCryptCreateHash(state.alg, &state.h, nullptr, 0, nullptr, 0, 0) >= 0,
           Start::FileRead);
#else
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> state(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    demand(state && EVP_DigestInit_ex(state.get(), EVP_sha256(), nullptr) == 1, Start::FileRead);
#endif
    while (size) {
        startup.check();
        auto n = static_cast<unsigned>(std::min<Id>(buffer.size(), size));
        demand(bool(in.read(reinterpret_cast<char *>(buffer.data()), n)), Start::FileRead);
#ifdef _WIN32
        demand(BCryptHashData(state.h, buffer.data(), n, 0) >= 0, Start::FileRead);
#else
        demand(EVP_DigestUpdate(state.get(), buffer.data(), n) == 1, Start::FileRead);
#endif
        size -= n;
    }
    demand(in.peek() == std::char_traits<char>::eof() && in.eof(), Start::Changed);
#ifdef _WIN32
    demand(BCryptFinishHash(state.h, d.data(), static_cast<ULONG>(d.size()), 0) >= 0, Start::FileRead);
#else
    unsigned n = 0;
    demand(EVP_DigestFinal_ex(state.get(), d.data(), &n) == 1 && n == d.size(), Start::FileRead);
#endif
    return d;
}

void verifyFormatting(const ap1::Stage &stage, const std::string &chatTemplate) {
    if (chatTemplate.empty() || chatTemplate.find('\0') != std::string::npos)
        throw ap1::Error("TEMPLATE");
    const llama_chat_message messages[] = {{"system", stage.system.c_str()}, {"user", stage.text.c_str()}};
    const int n = llama_chat_apply_template(chatTemplate.c_str(), messages, 2, true, nullptr, 0);
    if (n <= 0 || n > 16384)
        throw ap1::Error("TEMPLATE");
    std::string bytes(static_cast<std::size_t>(n), '\0');
    if (llama_chat_apply_template(chatTemplate.c_str(), messages, 2, true, bytes.data(), n) != n)
        throw ap1::Error("TEMPLATE");
    ap1::checkTemplate(stage, bytes);
}

void recordEvaluation(Turn &t, const core::GenerationResult &r, const core::ResidentBudget &budget) {
    auto &exchange = *t.attachments;
    const auto &stage = exchange.stage();
    const auto &c = r.counters;
    if (!budget.effective || !c.prompt_tokens || r.plan.empty()) {
        exchange.failedCall("BUDGET");
        return;
    }
    if (c.prompt_tokens != c.evaluated_input || c.uncertain_batch ||
        r.backend != (t.policy.cudaKey ? core::BackendKind::VerifiedCuda : core::BackendKind::Cpu)) {
        exchange.failedCall("EVALUATION");
        return;
    }
    // Only the endpoint thread can finish binding the worker ticket, after
    // settlement. No provisional call reference is ever serialized.
    ap1::Proof proof;
    proof.modelDigest = t.apModel;
    proof.stageDigest = ap1::stageDigest(stage);
    proof.coverageMapDigest = stage.coverage;
    proof.formattedTokens = c.prompt_tokens;
    proof.evaluatedTokens = c.evaluated_input;
    proof.effectiveOutput = budget.effective;
    proof.backend = t.policy.cudaKey ? 1 : 0;
    exchange.evaluated(
        proof,
        {t.apModel, budget.context, budget.output ? budget.output : budget.context, t.policy.cudaKey != 0},
        c.uncertain_batch);
}
} // namespace interop
