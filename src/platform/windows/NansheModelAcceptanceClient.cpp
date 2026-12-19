// Bounded real NSH1 model acceptance client. No GPU dependency or service.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <platform/windows/WindowsNamedPipeTransport.h>
#include <transport/FrameProtocol.h>
#include <iostream>
#include <string>
#include <utility>

namespace {
bool encode_utf8(const std::wstring& wide, std::string& out) {
    if(wide.empty() || wide.size()>1024) return false;
    const int needed=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,
        wide.c_str(),static_cast<int>(wide.size()),nullptr,0,nullptr,nullptr);
    if(needed<=0 || needed>static_cast<int>(nanshe::transport::MaxPromptBytes))
        return false;
    std::string candidate(static_cast<std::size_t>(needed),'\0');
    const int converted=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,
        wide.c_str(),static_cast<int>(wide.size()),candidate.data(),needed,
        nullptr,nullptr);
    if(converted!=needed)return false;
    out=std::move(candidate);
    return true;
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=5 || std::wstring(argv[1])!=L"--pipe" ||
       std::wstring(argv[3])!=L"--prompt") {
        std::cerr<<"Usage: nanshe-model-acceptance-client --pipe PIPE --prompt TEXT\n";
        return 2;
    }
    std::string prompt;
    if(!encode_utf8(argv[4],prompt))return 2;
    nanshe::platform::windows::PipeResponse response{};
    const bool ok=nanshe::platform::windows::query_named_pipe(
        argv[2],prompt,response,120000);
    if(!ok) {std::cerr<<"RED: model NSH1 timed out or frame failed\n";return 3;}
    if(response.type!=nanshe::transport::FrameType::Response ||
       response.text.empty() || response.text.find("Error: ")==0) {
        std::cerr<<"RED: server failed or rejected inference\n";return 4;
    }
    std::cout<<response.text<<"\n";
    return 0;
}
