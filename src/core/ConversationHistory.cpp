#include <core/ConversationHistory.h>

#include <cstdint>
#include <stdexcept>
#include <utility>

namespace nanshe::core {
namespace {

bool continuation(unsigned char byte) noexcept {
    return byte >= 0x80 && byte <= 0xbf;
}

// Keep invalid UTF-8 and terminal escape/control data out of shared history.
bool valid_text(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (std::size_t i = 0; i < text.size();) {
        const auto a = static_cast<unsigned char>(text[i]);
        if (a < 0x80) {
            if ((a < 0x20 && a != '\n' && a != '\t' && a != '\r') || a == 0x7f) {
                return false;
            }
            ++i;
            continue;
        }
        if (a >= 0xc2 && a <= 0xdf) {
            if (text.size() - i < 2 ||
                !continuation(static_cast<unsigned char>(text[i + 1]))) return false;
            i += 2;
        } else if (a >= 0xe0 && a <= 0xef) {
            if (text.size() - i < 3) return false;
            const auto b = static_cast<unsigned char>(text[i + 1]);
            const auto c = static_cast<unsigned char>(text[i + 2]);
            if (!continuation(b) || !continuation(c) ||
                (a == 0xe0 && b < 0xa0) || (a == 0xed && b > 0x9f)) return false;
            i += 3;
        } else if (a >= 0xf0 && a <= 0xf4) {
            if (text.size() - i < 4) return false;
            const auto b = static_cast<unsigned char>(text[i + 1]);
            const auto c = static_cast<unsigned char>(text[i + 2]);
            const auto d = static_cast<unsigned char>(text[i + 3]);
            if (!continuation(b) || !continuation(c) || !continuation(d) ||
                (a == 0xf0 && b < 0x90) || (a == 0xf4 && b > 0x8f)) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

ConversationHistory::ConversationHistory() : ConversationHistory(Limits{}) {}

ConversationHistory::ConversationHistory(Limits limits) : limits_(limits) {
    if (limits_.max_pairs == 0 || limits_.max_pairs > 16 ||
        limits_.max_message_bytes == 0 || limits_.max_message_bytes > 4096 ||
        limits_.max_total_bytes == 0 || limits_.max_total_bytes > 65536) {
        throw std::invalid_argument("invalid conversation history limits");
    }
}

bool ConversationHistory::append_user(std::string_view utf8) {
    if (has_pending_user()) return false;
    return append(Role::User, utf8);
}

bool ConversationHistory::append_assistant(std::string_view utf8) {
    if (!has_pending_user()) return false;
    return append(Role::Assistant, utf8);
}

bool ConversationHistory::append(Role role, std::string_view utf8) {
    if (utf8.size() > limits_.max_message_bytes ||
        utf8.size() > limits_.max_total_bytes || !valid_text(utf8)) return false;

    // Transactional: failed writes cannot evict any previously accepted turn.
    std::deque<Message> next(messages_);
    std::size_t used = bytes_;
    next.push_back({role, std::string(utf8)});
    used += utf8.size();

    // Only evict complete oldest pairs, never half a conversation or a
    // pending user turn. The new turn is always preserved if it fits.
    while ((used > limits_.max_total_bytes || next.size() > limits_.max_pairs * 2) &&
           next.size() >= 3 && next[0].role == Role::User &&
           next[1].role == Role::Assistant) {
        used -= next[0].text.size() + next[1].text.size();
        next.pop_front();
        next.pop_front();
    }
    if (used > limits_.max_total_bytes || next.size() > limits_.max_pairs * 2) {
        return false;
    }
    bytes_ = used;
    messages_.swap(next);
    return true;
}

bool ConversationHistory::has_pending_user() const noexcept {
    return !messages_.empty() && messages_.back().role == Role::User;
}

bool ConversationHistory::discard_pending() {
    if (!has_pending_user()) return false;
    bytes_ -= messages_.back().text.size();
    messages_.pop_back();
    return true;
}

void ConversationHistory::clear() noexcept {
    messages_.clear();
    bytes_ = 0;
}

std::size_t ConversationHistory::complete_pairs() const noexcept {
    return messages_.size() / 2;
}

std::size_t ConversationHistory::bytes_in_use() const noexcept {
    return bytes_;
}

std::vector<ConversationHistory::Message> ConversationHistory::snapshot() const {
    return {messages_.begin(), messages_.end()};
}

} // namespace nanshe::core
