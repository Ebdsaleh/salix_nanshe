#ifndef SALIX_NANSHE_GITHUB_READ_H
#define SALIX_NANSHE_GITHUB_READ_H
#include <ostream>
#include <string>
namespace nanshe::platform::windows {
// Public-only, HTTPS-only, commit-pinned, no implicit Git credential access.
// No redirect or arbitrary host supplied by a model or fetched document.
struct GithubEvidence { int status = 2; std::string lines; };
int print_github_file(const std::wstring& owner, const std::wstring& repo,
                      const std::wstring& commit, const std::wstring& path,
                      const std::wstring& literal, std::ostream& output);
GithubEvidence collect_github_evidence(const std::wstring& owner,
                      const std::wstring& repo, const std::wstring& commit,
                      const std::wstring& path, const std::wstring& literal);
bool github_read_contract_self_test();
}
#endif
