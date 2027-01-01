#ifndef SALIX_NANSHE_WINDOWS_LOCAL_READ_CORE_H
#define SALIX_NANSHE_WINDOWS_LOCAL_READ_CORE_H

#include <ostream>
#include <string>
namespace nanshe::platform::windows {
// Explicit user-selected root and relative file; never invoked by untrusted
// content as a tool command. Status 0 means a validated bounded text read.
struct LocalEvidence {
    int status = 2;
    std::string source_lines;
};
int print_local_excerpt(const std::wstring& root, const std::wstring& rel,
                        const std::wstring* literal, std::ostream& output);
LocalEvidence collect_local_evidence(const std::wstring& root,
                                     const std::wstring& rel,
                                     const std::wstring& literal);
} // namespace nanshe::platform::windows
#endif
