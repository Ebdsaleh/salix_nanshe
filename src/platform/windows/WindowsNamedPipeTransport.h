// Windows-local, current-user-only named pipe transport prototype.
// Does not run as a Windows service or load a GGUF model.
#ifndef SALIX_NANSHE_WINDOWS_NAMED_PIPE_TRANSPORT_H
#define SALIX_NANSHE_WINDOWS_NAMED_PIPE_TRANSPORT_H

#ifndef _WIN32
#error WindowsNamedPipeTransport is Windows-only.
#endif

#include <cstdint>
#include <string>
#include <core/IEngine.h>
#include <transport/FrameProtocol.h>

namespace nanshe::platform::windows {

inline constexpr const wchar_t* DefaultPipeName = LR"(\\.\pipe\salix-nanshe-v1)";

struct PipeResponse {
    nanshe::transport::FrameType type = nanshe::transport::FrameType::Error;
    std::string text;
};

// One bounded request/response per connection; read and write operations time out.
// A future service may own a loop of these one-shot connections.
class NamedPipeServer {
public:
    explicit NamedPipeServer(nanshe::core::IEngine& engine) : engine_(engine) {}
    bool serve_once(const std::wstring& name = DefaultPipeName) const;

private:
    nanshe::core::IEngine& engine_;
};

// Response header wait may be extended for local CPU inference (maximum 120s).
// Writes, payload reads and server operations retain their existing short limits.
bool query_named_pipe(const std::wstring& name, const std::string& prompt,
                      PipeResponse& response,
                      std::uint32_t response_timeout_ms = 5000);

} // namespace nanshe::platform::windows
#endif
