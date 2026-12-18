#pragma once
#ifdef _WIN32
#include <datapacket/RetrievalPipeline.h>
#include <string>
#include <windows.h>
#include <amsi.h>
namespace salix::datapacket::windows {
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
