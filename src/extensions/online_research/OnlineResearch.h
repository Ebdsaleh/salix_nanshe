#pragma once
// "online_research" extension: the automatic research controller as a bounded, typed call
// for nanshe.extensions/1 (see Registration.h). Payload: one line of JSON. It owns no
// inference and no routing authority. Online access is per invocation and OFF unless the
// caller passes online=1 (--allow-online). Retrieved text is untrusted data.
#include <research/ResearchAgent.h>
#include <atomic>
#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>
namespace nanshe::online_research_extension {
inline constexpr const char* kId = "online_research";
inline constexpr const char* kName = "Online research";
inline constexpr const char* kDescription =
    "Search and read the web for one question and return cited, untrusted evidence.";
inline constexpr const char* kPayloadContract = "nanshe.online-research/1";
inline constexpr std::size_t kMaxQuestionBytes = 1024;
inline constexpr std::uint32_t kDefaultDeadlineMs = 60000, kMaxDeadlineMs = 120000;
// Ceiling of the plain-text result (Nanshe Core accepts at most this from an extension).
inline constexpr std::size_t kMaxTextBytes = 768;

enum class Operation { Describe, Route, Research, Check };
struct Request {
    Operation op = Operation::Describe;
    std::string question;                    // the USER's message, never model-written text
    bool allow_online = false;
    std::string provider = "wikipedia", lang = "en";
    std::size_t prompt_bytes = 1024;         // ceiling for synthesis.prompt, 512..4096
    std::uint32_t deadline_ms = kDefaultDeadlineMs;
    std::string answer;                      // check: the text Core generated
    std::vector<unsigned> allowed;           // check: synthesis.allowed_citations
};
// Arguments as the extension host forwards them (an optional leading "--"). Text for
// --query-stdin / --answer-stdin is read from `in`, bounded.
bool parse_request(const std::vector<std::string>& args, std::istream& in, Request& out, std::string& why);

struct Response {
    int exit_code = 1;
    std::string json{};                      // one line, no trailing newline
    std::string text{};                      // ok research only: excerpts + URLs, <= kMaxTextBytes
};
// `session` supplies the DataPacket lane; `online` must reflect whether its gate is open.
Response handle(const Request& request, research::ResearchSession& session,
                const std::atomic<bool>& cancelled, const research::ProgressFn& progress,
                bool synthetic);
Response invalid_request(const std::string& why);
// A result produced by the registry itself (disabled, unavailable) in the same JSON shape.
Response registry_result(int exit_code, const std::string& status, const std::string& detail);
// Bounded prompt Core can submit to its own inference, with the numbers it may cite.
std::string synthesis_prompt(const std::string& question, const std::vector<research::Citation>& sources,
                             std::size_t max_bytes, std::vector<unsigned>& allowed);
std::string json_string(const std::string& text);
// Compact untrusted evidence "[n] excerpt" lines followed by their URLs; empty if none fits.
std::string compact_text(const std::string& question, const std::vector<research::Citation>& sources,
                         std::size_t max_bytes = kMaxTextBytes);
} // namespace nanshe::online_research_extension
