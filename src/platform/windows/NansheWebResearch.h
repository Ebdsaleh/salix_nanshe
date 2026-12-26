#ifndef SALIX_NANSHE_WINDOWS_WEB_RESEARCH_H
#define SALIX_NANSHE_WINDOWS_WEB_RESEARCH_H
#include <ostream>
#include <string>
namespace nanshe::platform::windows {
struct WebEvidence {
    int status = 2;
    std::string source_text;
};
// Explicit user-query Wikipedia search + current article extract. No arbitrary
// hosts, no redirects, no credentials, no code/tool execution.
WebEvidence lookup_wikipedia(const std::wstring& query);
bool web_research_contract_self_test();
}
#endif
