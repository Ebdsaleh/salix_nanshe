// nanshe-ext-online-research: one invocation, one JSON result, for hosts that call a process.
#include <extensions/online_research/Registration.h>

int main(int argc, char** argv) {
    namespace ext = nanshe::online_research_extension;
    return ext::run_process(argc, argv, ext::live_runner());
}
