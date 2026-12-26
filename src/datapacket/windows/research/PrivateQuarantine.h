#pragma once
#ifdef _WIN32
// Pilot-only IQuarantineStore. Shared WindowsInspection is not used.
// Create-only staging under a trusted local fixed-volume root. Tokens are
// opaque; callers never supply a filesystem path.
#include <datapacket/RetrievalPipeline.h>
#include <datapacket/Sha256.h>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>

namespace nanshe::win_research {

constexpr std::size_t kMaxPendingArtifacts = 8;
constexpr std::uint64_t kMaxQuarantineBytes = 8ull * 1024ull * 1024ull;

struct FileIdentity {
    DWORD volume_serial = 0;
    DWORD index_high = 0;
    DWORD index_low = 0;
    std::uint64_t size = 0;
    salix::datapacket::Digest digest{};
};

class PrivateQuarantine final : public salix::datapacket::IQuarantineStore {
public:
    explicit PrivateQuarantine(std::wstring trusted_root);
    ~PrivateQuarantine() override;
    PrivateQuarantine(const PrivateQuarantine&) = delete;
    PrivateQuarantine& operator=(const PrivateQuarantine&) = delete;

    bool valid() const noexcept { return valid_; }
    const std::string& refuse_reason() const noexcept { return refuse_reason_; }
    bool stage(const std::vector<std::uint8_t>& bytes, std::string& token) override;
    bool read_immutable(const std::string& token, std::vector<std::uint8_t>& bytes) override;
    bool identity(const std::string& token, FileIdentity& out) const;
    std::size_t pending() const;
    std::uint64_t bytes_held() const;

    // Test adapter only. Not a shipping input.
    bool force_next_token_for_test(const std::string& token);
    bool replace_backing_for_test(const std::string& token, const std::vector<std::uint8_t>& bytes);

private:
    struct Held {
        HANDLE file = INVALID_HANDLE_VALUE;
        FileIdentity id;
        std::wstring path;
    };

    bool stage_locked(const std::vector<std::uint8_t>& bytes, std::string& token);
    void close_held(Held& held) noexcept;

    std::wstring root_;
    HANDLE root_handle_ = INVALID_HANDLE_VALUE;
    bool valid_ = false;
    std::string refuse_reason_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Held> held_;
    std::uint64_t bytes_held_ = 0;
    std::string forced_token_;
};

bool token_well_formed(const std::string& token) noexcept;
bool root_path_permitted(const std::wstring& path) noexcept;

} // namespace nanshe::win_research
#endif
