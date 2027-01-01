#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <datapacket/windows/WindowsInspection.h>
#include <windows.h>
#include <iostream>
#include <string>
#include <vector>
int wmain() {
    using salix::datapacket::ScanResult;
    using salix::datapacket::windows::classify_amsi_result;
    // The native Win32 SDK is required: these tests guard the exact macro
    // name and the malware, administrator block and risk-score semantics.
    if(classify_amsi_result(AMSI_RESULT_DETECTED)!=ScanResult::Malicious||
       classify_amsi_result(AMSI_RESULT_BLOCKED_BY_ADMIN_START)!=ScanResult::Malicious||
       classify_amsi_result(AMSI_RESULT_CLEAN)!=ScanResult::Clean||
       classify_amsi_result(AMSI_RESULT_NOT_DETECTED)!=ScanResult::Clean||
       classify_amsi_result(static_cast<AMSI_RESULT>(1234))!=ScanResult::Error)
        return 8;
    wchar_t buffer[1024]{};
    const DWORD count=GetTempPathW(1024,buffer);
    if(count==0||count>=1024)return 2;
    const std::wstring root=std::wstring(buffer)+L"NansheDPTest_"+
        std::to_wstring(GetCurrentProcessId());
    if(!CreateDirectoryW(root.c_str(),nullptr))return 3;
    int rc=0;
    std::string token;
    {
        salix::datapacket::windows::WindowsQuarantine quarantine(root);
        const std::vector<std::uint8_t> input={'T','E','S','T'};
        std::vector<std::uint8_t> observed;
        if(!quarantine.valid()||!quarantine.stage(input,token)||
           !quarantine.read_immutable(token,observed)||observed!=input||
           quarantine.read_immutable("../escape",observed))rc=4;
        salix::datapacket::windows::AmsiScanner scanner;
        const auto verdict=scanner.scan(input);
        // Scanner availability is environmental. Even CLEAN cannot
        // auto-admit; a separately approved hash is always required.
        if(verdict.provider!="Windows.AMSI"||
           verdict.result==salix::datapacket::ScanResult::NotRun)rc=5;
    }
    if(!token.empty()){
        const std::wstring leaf(token.begin(),token.end());
        const std::wstring full=root+L"\\"+leaf+L".quarantine";
        if(!DeleteFileW(full.c_str()))rc=6;
    }
    if(!RemoveDirectoryW(root.c_str()))rc=7;
    if(rc){std::cerr<<"RED: Win32 quarantine and AMSI smoke "<<rc<<"\n";return rc;}
    std::cout<<"PASS: Win32 quarantine file token/readback and AMSI adapter status; no admission granted\n";
    return 0;
}
#endif
