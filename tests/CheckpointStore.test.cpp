// Actual Windows private checkpoint IO contract, synthetic data only.
#include <platform/windows/NansheCheckpointStore.h>
#include <core/ConversationHistory.h>
#include <Windows.h>
#include <iostream>
using History=nanshe::core::ConversationHistory;
int wmain(int argc,wchar_t** argv) {
    if(argc!=3)return 2;
    const std::wstring source=argv[1],store=argv[2];
    if(!nanshe::platform::windows::checkpoint_storage_allowed(source,store) ||
       nanshe::platform::windows::checkpoint_storage_allowed(source,source))
       return 1;
    History memory({4,1024,4096});
    if(!memory.append_user("Remember cedar") ||
       !memory.append_assistant("cedar recorded"))return 2;
    if(!nanshe::platform::windows::save_conversation_checkpoint(
            source,store,L"synthetic1",memory))return 3;
    if(nanshe::platform::windows::save_conversation_checkpoint(
            source,store,L"synthetic1",memory))return 4; // no overwrite
    if(nanshe::platform::windows::save_conversation_checkpoint(
            source,store,L"bad/escape",memory))return 5;
    History loaded({4,1024,4096});
    if(!nanshe::platform::windows::load_conversation_checkpoint(
            source,store,L"synthetic1",loaded))return 6;
    auto messages=loaded.snapshot();
    if(messages.size()!=2 || messages[0].text!="Remember cedar" ||
       messages[1].text!="cedar recorded")return 7;
    if(nanshe::platform::windows::load_conversation_checkpoint(
            source,store,L"missing",loaded))return 8;
    const std::wstring path=store+L"\\synthetic1.nshc";
    HANDLE handle=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,
                               OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return 9;
    LARGE_INTEGER offset{};offset.QuadPart=0;
    if(!SetFilePointerEx(handle,offset,nullptr,FILE_BEGIN)) {
        CloseHandle(handle);return 10;
    }
    char corrupt='X';DWORD written=0;
    const bool changed=WriteFile(handle,&corrupt,1,&written,nullptr)!=0 &&
                       written==1;
    CloseHandle(handle);
    if(!changed)return 11;
    if(nanshe::platform::windows::load_conversation_checkpoint(
            source,store,L"synthetic1",loaded))return 12;
    if(loaded.snapshot().size()!=2 ||
       loaded.snapshot()[0].text!="Remember cedar")return 13;
    std::cout<<"PASS: private checkpoint Windows IO, no overwrite, "
                "filename/root isolation and CRC failure atomicity\n";
    return 0;
}
