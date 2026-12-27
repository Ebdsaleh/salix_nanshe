#include "GitProvider.h"
namespace interop::git_provider {
bool available() noexcept { return false; }
std::unique_ptr<Session> openSession() { return {}; }
}
