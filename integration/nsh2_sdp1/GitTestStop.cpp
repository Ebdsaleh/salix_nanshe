// Standalone adapter fixture only. The service uses Routing.cpp's per-turn Stop.
#include <cstdlib>
namespace interop {
bool gitStop() { return std::getenv("R04_FIXTURE_STOP")!=nullptr; }
}
