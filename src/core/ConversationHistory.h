#ifndef SALIX_NANSHE_CONVERSATION_HISTORY_H
#define SALIX_NANSHE_CONVERSATION_HISTORY_H

#include <cstddef>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace nanshe::core {

// A pure, bounded conversation record. Never owns a model, socket or KV cache.
// One owner/thread at a time; synchronization belongs to a future coordinator.
class ConversationHistory final {
public:
    enum class Role { User, Assistant };
    struct Message {
        Role role;
        std::string text;
    };
    struct Limits {
        std::size_t max_pairs = 4;
        std::size_t max_message_bytes = 1024;
        std::size_t max_total_bytes = 2048;
    };

    ConversationHistory();
    explicit ConversationHistory(Limits limits);

    bool append_user(std::string_view utf8);
    bool append_assistant(std::string_view utf8);
    bool discard_pending();
    void clear() noexcept;

    bool has_pending_user() const noexcept;
    std::size_t complete_pairs() const noexcept;
    std::size_t bytes_in_use() const noexcept;
    std::vector<Message> snapshot() const;

private:
    bool append(Role role, std::string_view utf8);
    Limits limits_;
    std::deque<Message> messages_;
    std::size_t bytes_ = 0;
};

} // namespace nanshe::core
#endif
