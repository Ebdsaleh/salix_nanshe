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
        // Pipe instance creation aliases FILE_APPEND_DATA. Deny it explicitly
        // on both ends, without changing the exact client data rights.
        const auto deny = pipe ? L"(D;;0x00000004;;;" + sid + L")" : std::wstring{};
        const auto sddl = L"O:" + sid + L"D:P" + deny + L"(A;;" +
                          (pipe ? L"0x00100083" : L"FA") + L";;;" + sid + L")";
        NSH_LOCAL_CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                            sddl.c_str(), SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr) != 0);
        descriptor.reset(sa.lpSecurityDescriptor);
    }
    SECURITY_ATTRIBUTES *attributes() { return &sa; }
    void verifyPipeAccess(HANDLE h) const {
        NSH_LOCAL_CHECK(expected == accessMask);
        PSECURITY_DESCRIPTOR sd = nullptr;
        const auto status = GetSecurityInfo(h, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            nullptr, nullptr, nullptr, nullptr, &sd);
        if (status != ERROR_SUCCESS)
            fail(__FILE__, __LINE__, status);
        Local release(sd);
        HANDLE primary = nullptr, impersonation = nullptr;
        NSH_LOCAL_CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY, &primary));
        Handle token(primary);
        NSH_LOCAL_CHECK(DuplicateToken(primary, SecurityIdentification, &impersonation));
        Handle identity(impersonation);
        GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        auto permits = [&](DWORD requested) {
            alignas(PRIVILEGE_SET) BYTE storage[1024]{};
            DWORD size = sizeof storage, granted = 0;
            BOOL allowed = FALSE;
            NSH_LOCAL_CHECK(AccessCheck(sd, identity.get(), requested, &mapping,
                                        reinterpret_cast<PRIVILEGE_SET *>(storage), &size, &granted, &allowed));
            if (allowed)
                NSH_LOCAL_CHECK((granted & requested) == requested);
            return allowed != FALSE;
        };
        NSH_LOCAL_CHECK(permits(accessMask));
        NSH_LOCAL_CHECK(!permits(FILE_CREATE_PIPE_INSTANCE));
        NSH_LOCAL_CHECK(!permits(accessMask | FILE_CREATE_PIPE_INSTANCE));
    }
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
              IsValidAcl(acl) && acl->AceCount == (expected == accessMask ? 2 : 1) && GetAce(acl, 0, &ace)))
            fail(__FILE__, __LINE__, ERROR_INVALID_SECURITY_DESCR);
        if (expected == accessMask) {
            auto *denied = static_cast<ACCESS_DENIED_ACE *>(ace);
            if (denied->Header.AceType != ACCESS_DENIED_ACE_TYPE || denied->Header.AceFlags ||
                denied->Header.AceSize != offsetof(ACCESS_DENIED_ACE, SidStart) + GetLengthSid(owner.sid()) ||
                denied->Mask != FILE_CREATE_PIPE_INSTANCE || !IsValidSid(&denied->SidStart) ||
                !EqualSid(&denied->SidStart, owner.sid()) || !GetAce(acl, 1, &ace))
                fail(__FILE__, __LINE__, ERROR_INVALID_ACL);
        }
        auto *allowed = static_cast<ACCESS_ALLOWED_ACE *>(ace);
        if (!(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && !allowed->Header.AceFlags &&
              allowed->Header.AceSize == offsetof(ACCESS_ALLOWED_ACE, SidStart) + GetLengthSid(owner.sid()) &&
              allowed->Mask == expected && IsValidSid(&allowed->SidStart) &&
              EqualSid(&allowed->SidStart, owner.sid())))
            fail(__FILE__, __LINE__, ERROR_INVALID_ACL);
    }
};
} // namespace interop::win
