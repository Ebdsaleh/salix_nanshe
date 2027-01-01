// Explicit bounded repository-wide literal discovery: one cited file.
#include <platform/windows/NansheRepoSearch.h>
#include <iostream>
int wmain(int argc,wchar_t** argv) {
    if(argc!=3) {
        std::cerr<<"Usage: nanshe-repo-search ALLOWED_ROOT ASCII_LITERAL\n";
        return 2;
    }
    auto result=nanshe::platform::windows::search_local_repository(
        argv[1],argv[2]);
    if(result.status!=0) {
        std::cerr<<"[Nanshe REPO] No usable excerpt (code="
                 <<result.status<<"). No source text returned.\n";
        return result.status;
    }
    std::cout<<"REPOSITORY SEARCH: bounded recursive discovery, first hit\n"
             <<result.lines;
    return 0;
}
