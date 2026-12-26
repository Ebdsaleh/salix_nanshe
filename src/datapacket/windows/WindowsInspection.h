#pragma once
#ifdef _WIN32
#include <datapacket/RetrievalPipeline.h>
#include <string>
#include <windows.h>
#include <amsi.h>
namespace salix::datapacket::windows {
// Interpret AMSI's documented result categories without treating an
// intermediate provider-specific risk score as a clean admission.
ScanResult classify_amsi_result(AMSI_RESULT value) noexcept;
class WindowsQuarantine final : public IQuarantineStore {
public:
    explicit WindowsQuarantine(std::wstring trusted_root);
    bool valid() const noexcept {return valid_;}
    bool stage(const std::vector<std::uint8_t>& bytes,std::string& token) override;
    bool read_immutable(const std::string& token,
                        std::vector<std::uint8_t>& bytes) override;
private:
    std::wstring root_;
    bool valid_=false;
};
class AmsiScanner final : public IContentScanner {
public:
    AmsiScanner();
    ~AmsiScanner() override;
    AmsiScanner(const AmsiScanner&)=delete;
    AmsiScanner& operator=(const AmsiScanner&)=delete;
    ScanEvidence scan(const std::vector<std::uint8_t>& bytes) override;
private:
    HAMSICONTEXT context_=nullptr;
};
} // namespace
#endif
