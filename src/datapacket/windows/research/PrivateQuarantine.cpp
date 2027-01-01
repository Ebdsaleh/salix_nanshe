#ifdef _WIN32
#include "PrivateQuarantine.h"
#include <datapacket/Manifest.h>
#include <aclapi.h>
#include <bcrypt.h>
#include <array>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")

namespace nanshe::win_research {
namespace {

class Handle {
public:
    explicit Handle(HANDLE h = INVALID_HANDLE_VALUE) : h_(h) {}
    ~Handle() { reset(); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    bool valid() const noexcept { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }
    HANDLE get() const noexcept { return h_; }
    HANDLE release() noexcept {
        HANDLE h = h_;
        h_ = INVALID_HANDLE_VALUE;
        return h;
    }
    void reset(HANDLE h = INVALID_HANDLE_VALUE) noexcept {
        if (valid()) CloseHandle(h_);
        h_ = h;
    }

private:
    HANDLE h_;
};

bool current_user_sid(std::vector<std::uint8_t>& sid) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return false;
    Handle token(raw);
    DWORD needed = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &needed);
    if (needed == 0) return false;
    std::vector<std::uint8_t> buf(needed);
    if (!GetTokenInformation(token.get(), TokenUser, buf.data(), needed, &needed)) return false;
    const auto* user = reinterpret_cast<TOKEN_USER*>(buf.data());
    const DWORD len = GetLengthSid(user->User.Sid);
    sid.resize(len);
    return CopySid(len, sid.data(), user->User.Sid) != FALSE;
}

bool owner_is_current_user(HANDLE dir) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD err = GetSecurityInfo(dir, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                                      &owner, nullptr, nullptr, nullptr, &sd);
    if (err != ERROR_SUCCESS || !owner || !sd) {
        if (sd) LocalFree(sd);
        return false;
    }
    std::vector<std::uint8_t> self;
    const bool ok = current_user_sid(self) && EqualSid(owner, self.data()) != FALSE;
    LocalFree(sd);
    return ok;
}

bool no_world_write(HANDLE dir) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD err = GetSecurityInfo(dir, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                      nullptr, nullptr, &dacl, nullptr, &sd);
    if (err != ERROR_SUCCESS || !sd) {
        if (sd) LocalFree(sd);
        return false;
    }
    bool ok = dacl != nullptr;
    if (ok) {
        SID_IDENTIFIER_AUTHORITY world_auth = SECURITY_WORLD_SID_AUTHORITY;
        PSID world = nullptr;
        if (!AllocateAndInitializeSid(&world_auth, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &world)) {
            ok = false;
        } else {
            for (DWORD i = 0; i < dacl->AceCount; ++i) {
                ACE_HEADER* hdr = nullptr;
                if (!GetAce(dacl, i, reinterpret_cast<void**>(&hdr)) || !hdr) { ok = false; break; }
                if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
                auto* ace = reinterpret_cast<ACCESS_ALLOWED_ACE*>(hdr);
                if (EqualSid(&ace->SidStart, world) &&
                    (ace->Mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
                                  FILE_WRITE_ATTRIBUTES | DELETE | WRITE_DAC | WRITE_OWNER))) {
                    ok = false;
                    break;
                }
            }
            FreeSid(world);
        }
    }
    LocalFree(sd);
    return ok;
}

bool fill_identity(HANDLE file, FileIdentity& id, const std::vector<std::uint8_t>& bytes) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info)) return false;
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
    if (info.nNumberOfLinks != 1) return false;
    id.volume_serial = info.dwVolumeSerialNumber;
    id.index_high = info.nFileIndexHigh;
    id.index_low = info.nFileIndexLow;
    id.size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (id.size != bytes.size()) return false;
    id.digest = salix::datapacket::sha256(bytes);
    return true;
}

std::wstring file_for(const std::wstring& root, const std::string& token) {
    return root + L"\\" + std::wstring(token.begin(), token.end()) + L".quarantine";
}

bool random_token(std::string& token) {
    const char* hex = "0123456789abcdef";
    std::array<unsigned char, 16> random{};
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        return false;
    }
    token.clear();
    token.reserve(32);
    for (auto b : random) {
        token.push_back(hex[b >> 4]);
        token.push_back(hex[b & 15]);
    }
    return true;
}

} // namespace

bool token_well_formed(const std::string& token) noexcept {
    if (token.size() != 32) return false;
    for (char c : token) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool root_path_permitted(const std::wstring& path) noexcept {
    if (path.size() < 4 || path.size() > 500) return false;
    if (path[1] != L':' || path[2] != L'\\') return false;
    if (!((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z'))) return false;
    if (path.find(L"..") != std::wstring::npos) return false;
    if (path.find(L':', 2) != std::wstring::npos) return false;
    if (path.find(L'/') != std::wstring::npos) return false;
    if (path.rfind(L"\\\\", 0) == 0) return false;
    return true;
}

PrivateQuarantine::PrivateQuarantine(std::wstring trusted_root) : root_(std::move(trusted_root)) {
    if (!root_path_permitted(root_)) {
        refuse_reason_ = "root path refused";
        return;
    }
    const std::wstring drive = root_.substr(0, 3);
    if (GetDriveTypeW(drive.c_str()) != DRIVE_FIXED) {
        refuse_reason_ = "root is not a local fixed volume";
        return;
    }
    std::wstring segment = root_.substr(0, 3);
    for (std::size_t i = 3; i <= root_.size(); ++i) {
        if (i != root_.size() && root_[i] != L'\\') continue;
        if (i > 3) segment = root_.substr(0, i);
        const DWORD attrs = GetFileAttributesW(segment.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            refuse_reason_ = "root ancestor missing, non-directory or reparse";
            return;
        }
    }
    Handle dir(CreateFileW(root_.c_str(), GENERIC_READ | READ_CONTROL,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!dir.valid()) {
        refuse_reason_ = "root could not be opened without following reparse";
        return;
    }
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (!GetFileInformationByHandleEx(dir.get(), FileAttributeTagInfo, &tag, sizeof(tag)) ||
        (tag.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (tag.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        refuse_reason_ = "root identity is not a regular directory";
        return;
    }
    if (!owner_is_current_user(dir.get()) || !no_world_write(dir.get())) {
        refuse_reason_ = "root owner or DACL is not acceptable";
        return;
    }
    root_handle_ = dir.release();
    valid_ = true;
}

PrivateQuarantine::~PrivateQuarantine() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : held_) close_held(kv.second);
    held_.clear();
    if (root_handle_ != INVALID_HANDLE_VALUE) CloseHandle(root_handle_);
}

void PrivateQuarantine::close_held(Held& held) noexcept {
    if (held.file != INVALID_HANDLE_VALUE) {
        CloseHandle(held.file);
        held.file = INVALID_HANDLE_VALUE;
    }
}

bool PrivateQuarantine::force_next_token_for_test(const std::string& token) {
    if (!token_well_formed(token)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    forced_token_ = token;
    return true;
}

bool PrivateQuarantine::replace_backing_for_test(const std::string& token,
                                                 const std::vector<std::uint8_t>& bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = held_.find(token);
    if (it == held_.end()) return false;
    close_held(it->second);
    const std::wstring path = it->second.path;
    DeleteFileW(path.c_str());
    Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.valid()) return false;
    DWORD written = 0;
    return WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
           written == bytes.size();
}

bool PrivateQuarantine::stage(const std::vector<std::uint8_t>& bytes, std::string& token) {
    std::lock_guard<std::mutex> lock(mutex_);
    return stage_locked(bytes, token);
}

bool PrivateQuarantine::stage_locked(const std::vector<std::uint8_t>& bytes, std::string& token) {
    token.clear();
    if (!valid_ || bytes.empty() || bytes.size() > salix::datapacket::MaxItemBytes) return false;
    if (held_.size() >= kMaxPendingArtifacts) return false;
    if (bytes_held_ + bytes.size() > kMaxQuarantineBytes) return false;

    for (int attempt = 0; attempt < 4; ++attempt) {
        const bool forced = !forced_token_.empty();
        std::string name = forced_token_;
        forced_token_.clear();
        if (name.empty() && !random_token(name)) return false;
        if (!token_well_formed(name)) return false;
        const std::wstring path = file_for(root_, name);
        Handle file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                CREATE_NEW,
                                FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED |
                                    FILE_FLAG_OPEN_REPARSE_POINT,
                                nullptr));
        if (!file.valid()) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) {
                if (forced) return false;
                continue;
            }
            return false;
        }
        DWORD written = 0;
        const bool wrote = WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()),
                                     &written, nullptr) != FALSE &&
                           written == bytes.size() && FlushFileBuffers(file.get()) != FALSE;
        if (!wrote) return false;
        FileIdentity id;
        if (!fill_identity(file.get(), id, bytes)) return false;
        Held held;
        held.path = path;
        held.id = id;
        held.file = file.release();
        held_.emplace(name, held);
        bytes_held_ += bytes.size();
        token = std::move(name);
        return true;
    }
    return false;
}

bool PrivateQuarantine::read_immutable(const std::string& token, std::vector<std::uint8_t>& bytes) {
    bytes.clear();
    if (!valid_ || !token_well_formed(token)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = held_.find(token);
    if (it == held_.end() || it->second.file == INVALID_HANDLE_VALUE) return false;
    HANDLE file = it->second.file;
    FileIdentity now;
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(file, zero, nullptr, FILE_BEGIN)) return false;
    std::vector<std::uint8_t> candidate(static_cast<std::size_t>(it->second.id.size));
    DWORD read = 0;
    if (candidate.empty() ||
        !ReadFile(file, candidate.data(), static_cast<DWORD>(candidate.size()), &read, nullptr) ||
        read != candidate.size()) {
        return false;
    }
    if (!fill_identity(file, now, candidate)) return false;
    if (now.volume_serial != it->second.id.volume_serial || now.index_high != it->second.id.index_high ||
        now.index_low != it->second.id.index_low || now.size != it->second.id.size ||
        !salix::datapacket::equal_digest(now.digest, it->second.id.digest)) {
        return false;
    }
    bytes = std::move(candidate);
    return true;
}

bool PrivateQuarantine::identity(const std::string& token, FileIdentity& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = held_.find(token);
    if (it == held_.end()) return false;
    out = it->second.id;
    return true;
}

std::size_t PrivateQuarantine::pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return held_.size();
}

std::uint64_t PrivateQuarantine::bytes_held() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bytes_held_;
}

} // namespace nanshe::win_research
#endif
