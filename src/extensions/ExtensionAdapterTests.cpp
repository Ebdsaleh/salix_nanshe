#include "ExtensionApi.h"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace nanshe::extensions;
namespace fs = std::filesystem;

namespace {

std::string make_root() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = fs::temp_directory_path() /
                      ("nanshe-ext-adapter-" + std::to_string(stamp) + "-" + std::to_string(std::rand()));
    fs::create_directories(root);
    return root.string();
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const std::string name = argv[1];
    if (name == "adapter_help") {
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("help")};
        return run_extension_adapter(2, args) == 0 ? 0 : 1;
    }
    if (name == "adapter_notes") {
        const auto state = make_root();
        const auto notes = (fs::path(state) / "notes").string();
        fs::create_directories(notes);
        ExtensionRequest add;
        add.id = kLocalNotes;
        add.op = "add";
        add.state_dir = state;
        add.args["workspace"] = notes;
        add.args["text"] = "Willow research note";
        const auto added = invoke_extension(add);
        ExtensionRequest list;
        list.id = kLocalNotes;
        list.op = "list";
        list.state_dir = state;
        list.args["workspace"] = notes;
        const auto listed = invoke_extension(list);
        fs::remove_all(state);
        return added.ok && listed.ok && listed.payload.find("Willow research note") != std::string::npos
                   ? 0
                   : 1;
    }
    if (name == "adapter_disable_refuse") {
        const auto state = make_root();
        const auto notes = (fs::path(state) / "notes").string();
        fs::create_directories(notes);
        const auto disabled = set_extension_enabled(state, kLocalNotes, false);
        ExtensionRequest list;
        list.id = kLocalNotes;
        list.op = "list";
        list.state_dir = state;
        list.args["workspace"] = notes;
        const auto refused = invoke_extension(list);
        const auto enabled = set_extension_enabled(state, kLocalNotes, true);
        const auto again = invoke_extension(list);
        fs::remove_all(state);
        return disabled.ok && refused.status == "refused" && enabled.ok && again.ok ? 0 : 1;
    }
    if (name == "adapter_status") {
        const auto state = make_root();
        const std::string text = status_text(state);
        fs::remove_all(state);
        return text.find("nanshe.extensions/1") == 0 &&
                       text.find("id=local_notes") != std::string::npos &&
                       text.find("id=online_research") != std::string::npos &&
                       text.find("id=local_files") != std::string::npos &&
                       text.find("id=project_context") != std::string::npos &&
                       text.find("id=git_workspace") != std::string::npos &&
                       text.find("id=build_evidence") != std::string::npos &&
                       text.find("id=evidence_integrity") != std::string::npos
                   ? 0
                   : 1;
    }
    if (name == "adapter_research_unregistered") {
        const auto state = make_root();
        ExtensionRequest request;
        request.id = kOnlineResearch;
        request.op = "ask";
        request.state_dir = state;
        set_extension_enabled(state, kOnlineResearch, true);
        const auto held = invoke_extension(request);
        fs::remove_all(state);
        return held.status == "held" ? 0 : 1;
    }
    if (name == "adapter_research_register") {
        const auto state = make_root();
        ExtensionRecord descriptor;
        descriptor.id = kOnlineResearch;
        descriptor.name = "Online research";
        descriptor.description = "Test registration seam.";
        const bool registered = register_extension(
            descriptor, [] { return true; },
            [](const ExtensionRequest& request) {
                ExtensionResponse response;
                response.id = request.id;
                response.ok = true;
                response.status = "ok";
                response.detail = "registered handler";
                response.payload = "CITED fixture answer\n";
                response.exit_code = 0;
                return response;
            });
        set_extension_enabled(state, kOnlineResearch, true);
        ExtensionRequest request;
        request.id = kOnlineResearch;
        request.op = "ask";
        request.state_dir = state;
        const auto invoked = invoke_extension(request);
        fs::remove_all(state);
        return registered && invoked.ok && invoked.payload.find("CITED") != std::string::npos ? 0 : 1;
    }
    if (name == "adapter_files_list" || name == "adapter_files_read" || name == "adapter_files_search" ||
        name == "adapter_files_escape" || name == "adapter_files_disable") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(fs::path(workspace) / "src");
        fs::create_directories(fs::path(workspace) / "docs");
        {
            std::ofstream widget(fs::path(workspace) / "src" / "widget.cpp");
            widget << "int WillowInspect() { return 1; }\n";
            std::ofstream util(fs::path(workspace) / "src" / "util.cpp");
            util << "int UseWidget() { return WillowInspect(); }\n";
            std::ofstream docs(fs::path(workspace) / "docs" / "README.md");
            docs << "WillowInspect is documented here.\n";
        }
        ExtensionRequest request;
        request.id = kLocalFiles;
        request.state_dir = state;
        request.args["root"] = workspace;
        int rc = 1;
        if (name == "adapter_files_list") {
            request.op = "list";
            const auto listed = invoke_extension(request);
            rc = listed.ok && listed.payload.find("src/widget.cpp") != std::string::npos &&
                         listed.payload.find("docs/README.md") != std::string::npos
                     ? 0
                     : 1;
        } else if (name == "adapter_files_read") {
            request.op = "read";
            request.args["path"] = "src/widget.cpp";
            request.args["start"] = "1";
            request.args["end"] = "1";
            const auto opened = invoke_extension(request);
            ExtensionRequest inspect = request;
            inspect.op = "inspect";
            inspect.args.erase("start");
            inspect.args.erase("end");
            const auto meta = invoke_extension(inspect);
            rc = opened.ok && opened.payload.find("LINE 1") != std::string::npos && meta.ok &&
                         meta.payload.find("type=file") != std::string::npos &&
                         meta.payload.find("size=") != std::string::npos
                     ? 0
                     : 1;
        } else if (name == "adapter_files_search") {
            request.op = "search";
            request.args["query"] = "WillowInspect";
            const auto found = invoke_extension(request);
            rc = found.ok && found.payload.find("src/widget.cpp") != std::string::npos &&
                         found.payload.find("src/util.cpp") != std::string::npos &&
                         found.payload.find("line=") != std::string::npos
                     ? 0
                     : 1;
        } else if (name == "adapter_files_escape") {
            request.op = "read";
            request.args["path"] = "../outside.txt";
            const auto rejected = invoke_extension(request);
            rc = !rejected.ok && rejected.detail.find("outside") != std::string::npos ? 0 : 1;
        } else {
            request.op = "list";
            const auto disabled = set_extension_enabled(state, kLocalFiles, false);
            const auto refused = invoke_extension(request);
            const auto enabled = set_extension_enabled(state, kLocalFiles, true);
            const auto again = invoke_extension(request);
            rc = disabled.ok && refused.status == "refused" && enabled.ok && again.ok ? 0 : 1;
        }
        fs::remove_all(state);
        return rc;
    }
    if (name == "adapter_files_demo") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("files-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_context_overview" || name == "adapter_context_lookup" || name == "adapter_context_unknown" ||
        name == "adapter_context_escape" || name == "adapter_context_disable") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(fs::path(workspace) / "src");
        fs::create_directories(fs::path(workspace) / "docs");
        {
            std::ofstream cmake(fs::path(workspace) / "CMakeLists.txt");
            cmake << "project(WillowFixture)\n";
            std::ofstream readme(fs::path(workspace) / "README.md");
            readme << "WillowInspect is documented here.\n";
            std::ofstream widget(fs::path(workspace) / "src" / "widget.cpp");
            widget << "int WillowInspect() { return 1; }\n";
            std::ofstream util(fs::path(workspace) / "src" / "util.cpp");
            util << "int UseWidget() { return WillowInspect(); }\n";
            std::ofstream docs(fs::path(workspace) / "docs" / "README.md");
            docs << "WillowInspect appears in documentation.\n";
        }
        ExtensionRequest request;
        request.id = kProjectContext;
        request.state_dir = state;
        request.args["root"] = workspace;
        int rc = 1;
        if (name == "adapter_context_overview") {
            request.op = "overview";
            const auto viewed = invoke_extension(request);
            rc = viewed.ok && viewed.payload.find("MANIFEST path=CMakeLists.txt") != std::string::npos &&
                         viewed.payload.find("SOURCE path=src/widget.cpp") != std::string::npos
                     ? 0
                     : 1;
        } else if (name == "adapter_context_lookup") {
            request.op = "lookup";
            request.args["query"] = "WillowInspect";
            const auto found = invoke_extension(request);
            rc = found.ok && found.payload.find("EXCERPT path=src/widget.cpp") != std::string::npos &&
                         found.payload.find("EXCERPT path=src/util.cpp") != std::string::npos &&
                         found.payload.find("LINE ") != std::string::npos
                     ? 0
                     : 1;
        } else if (name == "adapter_context_unknown") {
            request.op = "lookup";
            request.args["query"] = "NoSuchSymbolXYZ";
            const auto missing = invoke_extension(request);
            rc = !missing.ok && missing.status == "held" ? 0 : 1;
        } else if (name == "adapter_context_escape") {
            request.op = "overview";
            request.args["path"] = "../outside";
            const auto rejected = invoke_extension(request);
            rc = !rejected.ok && rejected.detail.find("outside") != std::string::npos ? 0 : 1;
        } else {
            request.op = "overview";
            const auto disabled = set_extension_enabled(state, kProjectContext, false);
            const auto refused = invoke_extension(request);
            const auto enabled = set_extension_enabled(state, kProjectContext, true);
            const auto again = invoke_extension(request);
            rc = disabled.ok && refused.status == "refused" && enabled.ok && again.ok ? 0 : 1;
        }
        fs::remove_all(state);
        return rc;
    }
    if (name == "adapter_evidence_demo") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("evidence-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_evidence_disable") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        ExtensionRequest request;
        request.id = kBuildEvidence;
        request.op = "discover";
        request.state_dir = state;
        request.args["root"] = workspace;
        const auto disabled = set_extension_enabled(state, kBuildEvidence, false);
        const auto refused = invoke_extension(request);
        const auto enabled = set_extension_enabled(state, kBuildEvidence, true);
        fs::remove_all(state);
        return disabled.ok && refused.status == "refused" && enabled.ok ? 0 : 1;
    }
    if (name == "adapter_integrity_demo") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("integrity-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_integrity_disable") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        ExtensionRequest request;
        request.id = kEvidenceIntegrity;
        request.op = "discover";
        request.state_dir = state;
        request.args["root"] = workspace;
        const auto disabled = set_extension_enabled(state, kEvidenceIntegrity, false);
        const auto refused = invoke_extension(request);
        const auto enabled = set_extension_enabled(state, kEvidenceIntegrity, true);
        fs::remove_all(state);
        return disabled.ok && refused.status == "refused" && enabled.ok ? 0 : 1;
    }
    if (name == "adapter_git_security") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("git-security-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_integrity_security") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("integrity-security-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_git_demo") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("git-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_git_status" || name == "adapter_git_disable") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* demo_args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("git-demo"),
                             const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                             const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        if (name == "adapter_git_status") {
            const int demo_rc = run_extension_adapter(6, demo_args);
            fs::remove_all(state);
            return demo_rc == 0 ? 0 : 1;
        }
        ExtensionRequest request;
        request.id = kGitWorkspace;
        request.op = "status";
        request.state_dir = state;
        request.args["root"] = workspace;
        const auto disabled = set_extension_enabled(state, kGitWorkspace, false);
        const auto refused = invoke_extension(request);
        const auto enabled = set_extension_enabled(state, kGitWorkspace, true);
        fs::remove_all(state);
        return disabled.ok && refused.status == "refused" && enabled.ok ? 0 : 1;
    }
    if (name == "adapter_context_demo") {
        const auto state = make_root();
        const auto workspace = (fs::path(state) / "work").string();
        fs::create_directories(workspace);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("context-demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(workspace.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    if (name == "adapter_demo") {
        const auto state = make_root();
        const auto notes = (fs::path(state) / "notes").string();
        fs::create_directories(notes);
        char* args[] = {const_cast<char*>("nanshe_extension_adapter"), const_cast<char*>("demo"),
                        const_cast<char*>("--state"), const_cast<char*>(state.c_str()),
                        const_cast<char*>("--workspace"), const_cast<char*>(notes.c_str())};
        const int rc = run_extension_adapter(6, args);
        fs::remove_all(state);
        return rc == 0 ? 0 : 1;
    }
    return 2;
}
