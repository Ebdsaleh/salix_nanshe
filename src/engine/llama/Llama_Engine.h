/* src/engine/llama/Llama_Engine.h */
#ifndef SALIX_NANSHE_LLAMA_ENGINE_H
#define SALIX_NANSHE_LLAMA_ENGINE_H

#include <core/IEngine.h>
#include <engine/llama/GpuOffloadPolicy.h>
#include <string>
#include <memory>
#include <vector>
#include <core/ConversationHistory.h>


namespace nanshe::engine::llama {
    class Llama_Engine : public nanshe::core::IEngine {
    public:
        Llama_Engine();
        ~Llama_Engine() override;

        // Configure before load. A failed or unsupported GPU request does not
        // silently fall back to CPU unless the operator explicitly requested it.
        bool set_gpu_offload_policy(const GpuOffloadPolicy& selected) noexcept;
        std::string backend_diagnostics() const;
        std::string last_generation_metrics() const;
        // IEngine Contract
        bool load_model_asset(const std::string& asset_path) override;
        void unload_model_asset() override;
        std::string predict_next_sequence(const std::string& input_text) override;
        // A separate, fail-closed Granite 3.3 text-only instruction probe.
        // No tools, conversation persistence, or arbitrary Jinja evaluation.
        std::string predict_granite_single_turn(const std::string& user_text);
        std::string predict_granite_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns);
        // Only the selected Qwen4 profile may use the GGUF's native chat
        // template. No user-supplied template/script is evaluated by Nanshe.
        std::string predict_qwen4_history(
            const std::vector<nanshe::core::ConversationHistory::Message>& turns);
        size_t get_memory_footprint() const override;
        void clear_compute_state() override;
    
    private:
        std::string predict_impl(const std::string& input_text, bool parse_special);
        struct Pimpl;
        std::unique_ptr<Pimpl> pimpl;

    };


}  // namespace nanshe::engine::llama 


#endif
