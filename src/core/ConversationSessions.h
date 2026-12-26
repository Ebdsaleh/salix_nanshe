#ifndef SALIX_NANSHE_CONVERSATION_SESSIONS_H
#define SALIX_NANSHE_CONVERSATION_SESSIONS_H

#include <core/ConversationHistory.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace nanshe::core {

// Model-free session registry: one coordinator owns and serializes access.
// Session IDs are monotonic handles, NOT authentication or permissions.
class ConversationSessions final {
public:
    using SessionId = std::uint64_t;
    using Message = ConversationHistory::Message;

    explicit ConversationSessions(
        std::size_t max_sessions = 8,
        ConversationHistory::Limits limits = {})
        : max_sessions_(max_sessions), limits_(limits) {
        if (max_sessions == 0 || max_sessions > 32)
            throw std::invalid_argument("invalid session capacity");
        ConversationHistory validate(limits_);
        (void)validate;
    }

    std::optional<SessionId> open() {
        if (sessions_.size() == max_sessions_ || next_id_ == 0)
            return std::nullopt;
        const auto id = next_id_;
        sessions_.emplace(std::piecewise_construct,
                          std::forward_as_tuple(id),
                          std::forward_as_tuple(limits_));
        ++next_id_;  // unsigned wrap to zero permanently exhausts IDs
        return id;
    }

    bool close(SessionId id) { return sessions_.erase(id) == 1; }

    bool append_user(SessionId id, std::string_view text) {
        auto it = sessions_.find(id);
        return it != sessions_.end() && it->second.append_user(text);
    }

    bool append_assistant(SessionId id, std::string_view text) {
        auto it = sessions_.find(id);
        return it != sessions_.end() && it->second.append_assistant(text);
    }

    bool discard_pending(SessionId id) {
        auto it = sessions_.find(id);
        return it != sessions_.end() && it->second.discard_pending();
    }

    bool reset(SessionId id) {
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return false;
        it->second.clear();
        return true;
    }

    // Unknown IDs leave caller-owned output unchanged.
    bool snapshot(SessionId id, std::vector<Message>& out) const {
        auto it = sessions_.find(id);
        if (it == sessions_.end()) return false;
        auto copy = it->second.snapshot();
        out.swap(copy);
        return true;
    }

    bool contains(SessionId id) const {
        return sessions_.find(id) != sessions_.end();
    }

    std::size_t size() const noexcept { return sessions_.size(); }
    std::size_t capacity() const noexcept { return max_sessions_; }

private:
    const std::size_t max_sessions_;
    const ConversationHistory::Limits limits_;
    SessionId next_id_ = 1;
    std::map<SessionId, ConversationHistory> sessions_;
};

} // namespace nanshe::core
#endif
