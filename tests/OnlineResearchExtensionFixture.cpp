// SYNTHETIC "online_research" extension process for integrators and tests. No sockets.
#include "OnlineResearchFixtureRunner.h"

int main(int argc, char** argv) {
    return nanshe::online_research_extension::run_process(argc, argv, nanshe::research_test::fixture_run);
}
