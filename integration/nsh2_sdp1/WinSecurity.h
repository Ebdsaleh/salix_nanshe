#pragma once
#include "WinLocal.h"
#include <aclapi.h>
#include <sddl.h>

namespace interop::win {
struct LocalFreeDeleter {
    void operator()(void *p) const { LocalFree(p); }
};
using Local = std::unique_ptr<void, LocalFreeDeleter>;
struct Identity {
    Bytes user = Bytes(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE);
    TOKEN_STATISTICS stats{};
    DWORD session = 0;
    PSID sid() const { return reinterpret_cast<const TOKEN_USER *>(user.data())->User.Sid; }
    explicit Identity(HANDLE process) {
        HANDLE t = nullptr;
        NSH_LOCAL_CHECK(OpenProcessToken(process, TOKEN_QUERY, &t) != 0);
        Handle token(t);
        DWORD n = 0;
        NSH_LOCAL_CHECK(GetTokenInformation(t, TokenUser, user.data(), static_cast<DWORD>(user.size()), &n) &&
                        IsValidSid(sid()) &&
                        GetTokenInformation(t, TokenStatistics, &stats, sizeof stats, &n) &&
                        stats.TokenType == TokenPrimary &&
                        GetTokenInformation(t, TokenSessionId, &session, sizeof session, &n));
    }
    Identity(const Identity &) = delete;
};
class Security {
    Local descriptor;
    Identity owner{GetCurrentProcess()};
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
    const DWORD expected;

  public:
    explicit Security(bool pipe) : expected(pipe ? accessMask : FILE_ALL_ACCESS) {
        LPWSTR str = nullptr;
        NSH_LOCAL_CHECK(ConvertSidToStringSidW(owner.sid(), &str) != 0);
        Local freeStr(str);
        const std::wstring sid(str);
        const auto sddl = L"O:" + sid + L"D:P(A;;" + (pipe ? L"0x00100083" : L"FA") + L";;;" + sid + L")";
        NSH_LOCAL_CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                            sddl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr) != 0);
        descriptor.reset(sa.lpSecurityDescriptor);
    }
    SECURITY_ATTRIBUTES *attributes() { return &sa; }
    void verify(HANDLE h) const {
        PACL acl = nullptr;
        PSID who = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        const auto status =
            GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &who,
                            nullptr, &acl, nullptr, &sd);
        if (status != ERROR_SUCCESS)
            fail(__FILE__, __LINE__, status);
        Local release(sd);
        SECURITY_DESCRIPTOR_CONTROL flags{};
        DWORD rev = 0;
        void *ace = nullptr;
        if (!(who && IsValidSid(who) && EqualSid(who, owner.sid()) &&
              GetSecurityDescriptorControl(sd, &flags, &rev) && (flags & SE_DACL_PROTECTED) && acl &&
              IsValidAcl(acl) && acl->AceCount == 1 && GetAce(acl, 0, &ace)))
            fail(__FILE__, __LINE__, ERROR_INVALID_SECURITY_DESCR);
        auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
        if (!(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && !allowed->Header.AceFlags &&
              allowed->Header.AceSize == offsetof(ACCESS_ALLOWED_ACE, SidStart) + GetLengthSid(owner.sid()) &&
              allowed->Mask == expected && IsValidSid(&allowed->SidStart) &&
              EqualSid(&allowed->SidStart, owner.sid())))
            fail(__FILE__, __LINE__, ERROR_INVALID_ACL);
    }
};
} // namespace interop::win
