// Bounded public-only, commit-pinned GitHub file fetch (no GGUF required).
#include <platform/windows/NansheGithubRead.h>
#include <iostream>
#include <string_view>
int wmain(int argc, wchar_t** argv) {
    if (argc==2 && std::wstring_view(argv[1])==L"--self-test") {
        const bool pass=nanshe::platform::windows::github_read_contract_self_test();
        if(pass)std::cout<<"PASS: GitHub path and offline excerpt contract\n";
        return pass?0:1;
    }
    if(argc!=6){
        std::cerr<<"Usage: nanshe-github-read OWNER REPO EXACT_40HEX_SHA FILE LITERAL\n"
                    "Public GitHub only, read-only, pinned SHA, HTTPS, no redirects.\n";
        return 2;
    }
    const int result=nanshe::platform::windows::print_github_file(
        argv[1],argv[2],argv[3],argv[4],argv[5],std::cout);
    if(result!=0)std::cerr<<"[Nanshe GitHub READ] Rejected/unavailable (code="
        <<result<<"). No retrieved content returned.\n";
    return result;
}
