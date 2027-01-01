#ifndef SALIX_NANSHE_REPO_SEARCH_H
#define SALIX_NANSHE_REPO_SEARCH_H
#include <string>
namespace nanshe::platform::windows {
struct RepositoryEvidence {
    int status = 2; // 0=one source found, 6=no match, 7=scan cap
    std::string lines;
};
// Operator-rooted deterministic discovery; validated HANDLE-backed file
// content, no model-directed paths, shell, writes or arbitrary network.
RepositoryEvidence search_local_repository(const std::wstring& allowed_root,
                                           const std::wstring& literal);
}
#endif
