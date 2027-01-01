// Supervised, single-parent model-backed NSH1 stdin/stdout transport.
// No listener, service, persistent session file, shell, external tools.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <core/GenerationOutcome.h>
#include <transport/FrameProtocolV2.h>
#include <core/InferenceWorker.h>
#include <engine/llama/GraniteConversationEngine.h>
#include <transport/FrameProtocol.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace {
using FrameType=nanshe::transport::FrameType;
using FrameBytes=nanshe::transport::FrameBytes;

bool to_utf8(const std::wstring& wide,std::string& result) {
    if(wide.empty()||wide.size()>
        static_cast<std::size_t>(std::numeric_limits<int>::max()))return false;
    const int n=static_cast<int>(wide.size());
    const int size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,
        wide.data(),n,nullptr,0,nullptr,nullptr);
    if(size<=0)return false;
    std::string output(static_cast<std::size_t>(size),'\0');
    if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide.data(),n,
        output.data(),size,nullptr,nullptr)!=size)return false;
    result=std::move(output);
    return true;
}
bool emit(FrameType type,const std::string& data) {
    if(data.size()>nanshe::transport::MaxResponseBytes)return false;
    FrameBytes header{};
    if(!nanshe::transport::encode_header(type,
        static_cast<std::uint32_t>(data.size()),header))return false;
    std::cout.write(reinterpret_cast<const char*>(header.data()),
                    static_cast<std::streamsize>(header.size()));
    std::cout.write(data.data(),static_cast<std::streamsize>(data.size()));
    std::cout.flush();
    return std::cout.good();
}
int offline_frame_self_test() {
    FrameBytes request{};
    if(!nanshe::transport::encode_header(FrameType::Prompt,5,request))
        return 1;
    nanshe::transport::FrameHeader parsed{};
    if(nanshe::transport::decode_header(request,FrameType::Prompt,parsed)!=
           nanshe::transport::FrameStatus::Ok||parsed.length!=5)return 2;
    if(nanshe::transport::decode_header(request,FrameType::Response,parsed)==
           nanshe::transport::FrameStatus::Ok)return 3;
    if(!nanshe::transport::encode_header(FrameType::Prompt,0,request))
        return 4;
    if(nanshe::transport::decode_header(request,FrameType::Prompt,parsed)!=
           nanshe::transport::FrameStatus::Ok||parsed.length!=0)return 5;
    std::cout<<"PASS: NSH1 bounded framed stdio model protocol fixture\n";
    return 0;
}
} // namespace

int wmain(int argc,wchar_t** argv) {
    if(argc==2&&std::wstring(argv[1])==L"--self-test")
        return offline_frame_self_test();
    if(argc!=2) {
        std::cerr<<"Usage: nanshe-model-stdio TRUSTED_LOCAL_MODEL.gguf\n"
                    "Binary NSH1 over inherited stdin/stdout only.\n";
        return 2;
    }
    std::string path;
    if(!to_utf8(argv[1],path))return 2;
    if(_setmode(_fileno(stdin),_O_BINARY)==-1 ||
       _setmode(_fileno(stdout),_O_BINARY)==-1) {
        std::cerr<<"[Nanshe] Binary stdio unavailable.\n";
        return 2;
    }
    auto engine=std::make_unique<nanshe::engine::llama::GraniteConversationEngine>();
    if(!engine->load_model_asset(path)) {
        std::cerr<<"[Nanshe] Model unavailable.\n";
        return 3;
    }
    nanshe::core::InferenceWorker worker(std::move(engine),1,1024);
    int final_status=0;
    for(;;) {
        FrameBytes bytes{};
        std::cin.read(reinterpret_cast<char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        if(std::cin.gcount()==0 && std::cin.eof())break;
        if(std::cin.gcount()!=static_cast<std::streamsize>(bytes.size())) {
            std::cerr<<"[Nanshe] Truncated request header.\n";
            final_status=4;break;
        }
        nanshe::transport::FrameHeader header{};
        if(nanshe::transport::decode_header(bytes,FrameType::Prompt,header)!=
           nanshe::transport::FrameStatus::Ok) {
            std::cerr<<"[Nanshe] Rejected NSH1 frame header.\n";
            final_status=4;break;
        }
        // Zero-length prompt is an explicit clean end-of-session frame.
        if(header.length==0)break;
        std::string prompt(static_cast<std::size_t>(header.length),'\0');
        std::cin.read(prompt.data(),static_cast<std::streamsize>(prompt.size()));
        if(std::cin.gcount()!=static_cast<std::streamsize>(prompt.size())) {
            std::cerr<<"[Nanshe] Truncated request body.\n";
            final_status=4;break;
        }
        const auto ticket=worker.submit(prompt);
        if(ticket.status!=
            nanshe::core::InferenceDispatchQueue::SubmitStatus::Accepted) {
            if(!emit(FrameType::Error,"admission-rejected")){final_status=5;break;}
            continue;
        }
        const auto outcome=ticket.result.get();
        if(outcome.has_typed)
            std::cerr<<"[Nanshe] NSH1 turn "<<nanshe::core::describe_result(outcome.typed)<<"\n";
        if(outcome.code==nanshe::core::InferenceWorker::ResultCode::Completed) {
            // Truthful v1 delivery: a partial (e.g. token-budget) answer is visibly marked,
            // never presented as a silently complete reply. Budget stays legacy here.
            const std::string reply = outcome.has_typed
                ? nanshe::transport::v2::compose_v1_reply(outcome.typed, {},
                      nanshe::transport::MaxResponseBytes).payload
                : outcome.text;
            if(!emit(FrameType::Response,reply)){final_status=5;break;}
        } else {
            if(!emit(FrameType::Error,"generation-failed")){final_status=5;break;}
        }
    }
    worker.stop_and_join(
        nanshe::core::InferenceDispatchQueue::StopMode::DiscardPending);
    return final_status;
}
