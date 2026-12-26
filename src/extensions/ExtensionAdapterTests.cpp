#include "ExtensionApi.h"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

using namespace nanshe::extensions;
namespace fs = std::filesystem;

namespace {

std::string make_root() {
    const auto root = fs::temp_directory_path() /
                      ("nanshe-ext-adapter-" + std::to_string(std::rand()));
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
                       text.find("id=online_research") != std::string::npos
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
