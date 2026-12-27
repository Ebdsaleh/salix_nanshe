#pragma once
// nanshe.extensions/1 Core-facing adapter. This is the callable bridge over the
// M01 registry. It is not a second framework, wire protocol or plugin loader.
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace nanshe::extensions {

inline constexpr const char* kContract = "nanshe.extensions/1";
inline constexpr const char* kPdfWorkspace = "pdf_workspace";
inline constexpr const char* kLocalNotes = "local_notes";
inline constexpr const char* kOnlineResearch = "online_research";
inline constexpr const char* kLocalFiles = "local_files";
inline constexpr const char* kProjectContext = "project_context";
inline constexpr const char* kGitWorkspace = "git_workspace";
inline constexpr const char* kBuildEvidence = "build_evidence";
inline constexpr const char* kEvidenceIntegrity = "evidence_integrity";

struct ExtensionRecord {
    std::string id;
    std::string name;
    std::string description;
    bool available = false;
    bool enabled = false;
    std::string availability;
};

struct ExtensionRequest {
    std::string contract = kContract;
    std::string id;
    std::string op;
    std::string state_dir;
    std::map<std::string, std::string> args;
};

struct ExtensionResponse {
    std::string contract = kContract;
    bool ok = false;
    std::string status;
    std::string id;
    std::string detail;
    std::string payload;
    int exit_code = 1;
};

using AvailabilityFn = std::function<bool()>;
using InvokeFn = std::function<ExtensionResponse(const ExtensionRequest&)>;

bool register_extension(const ExtensionRecord& descriptor, AvailabilityFn available, InvokeFn invoke);
std::vector<ExtensionRecord> list_extensions(const std::string& state_dir);
bool inspect_extension(const std::string& state_dir, const std::string& id, ExtensionRecord& out);
ExtensionResponse set_extension_enabled(const std::string& state_dir, const std::string& id, bool enabled);
ExtensionResponse invoke_extension(const ExtensionRequest& request);
std::string status_text(const std::string& state_dir);
std::string render_response(const ExtensionResponse& response);
int run_extension_adapter(int argc, char** argv);

} // namespace nanshe::extensions
