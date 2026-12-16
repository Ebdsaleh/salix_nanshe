// Live, explicitly requested public Wikipedia search/extract: no model.
#include <platform/windows/NansheWebResearch.h>
#include <iostream>
#include <string_view>
int wmain(int argc,wchar_t** argv){
    if(argc==2&&std::wstring_view(argv[1])==L"--self-test"){
        bool pass=nanshe::platform::windows::web_research_contract_self_test();
        if(pass)std::cout<<"PASS: offline restricted web search/JSON contract\n";
        return pass?0:1;
    }
    if(argc!=2){
        std::cerr<<"Usage: nanshe-web-research \"SEARCH TOPIC\"\n"
                    "Live fixed-host HTTPS Wikipedia search and plain-text fetch.\n";
        return 2;
    }
    auto result=nanshe::platform::windows::lookup_wikipedia(argv[1]);
    if(result.status!=0){
        std::cerr<<"[Nanshe WEB] Search unavailable or rejected (code="
                 <<result.status<<"). No verified source.\n";
        return result.status;
    }
    std::cout<<result.source_text;
    return 0;
}
