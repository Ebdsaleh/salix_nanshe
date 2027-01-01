#include <core/ConversationCheckpoint.h>
#include <iostream>
#include <stdexcept>
#include <string>
using History=nanshe::core::ConversationHistory;
void require(bool condition,const char* message) {
    if(!condition)throw std::runtime_error(message);
}
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    try {
        const std::string name(argv[1]);
        History original({4,1024,4096});
        require(original.append_user("Remember cedar") &&
                original.append_assistant("I noted cedar"),"setup");
        std::string encoded;
        require(nanshe::core::encode_conversation_checkpoint(original,encoded),
                "serialize");
        if(name=="roundtrip") {
            History recovered({4,1024,4096});
            require(nanshe::core::decode_conversation_checkpoint(encoded,recovered),
                    "deserialize");
            const auto messages=recovered.snapshot();
            require(messages.size()==2 &&
                    messages[0].text=="Remember cedar" &&
                    messages[1].text=="I noted cedar","values");
        } else if(name=="tampered") {
            encoded[10]^=1;
            History recovered;
            require(!nanshe::core::decode_conversation_checkpoint(encoded,recovered),
                    "tampered accepted");
        } else if(name=="truncated") {
            encoded.pop_back();
            History recovered;
            require(!nanshe::core::decode_conversation_checkpoint(encoded,recovered),
                    "truncated accepted");
        } else if(name=="wrong_magic") {
            encoded[0]='X';
            History recovered;
            require(!nanshe::core::decode_conversation_checkpoint(encoded,recovered),
                    "bad magic accepted");
        } else if(name=="limits") {
            History large({5,1024,8192});
            for(unsigned i=0;i<5;++i) {
                require(large.append_user("question") &&
                        large.append_assistant("answer"),"setup five pairs");
            }
            require(!nanshe::core::encode_conversation_checkpoint(large,encoded),
                    "too many pairs encoded");
        } else if(name=="atomic") {
            History retained;
            require(retained.append_user("keep") &&
                    retained.append_assistant("private"),"retained");
            encoded[0]='X';
            require(!nanshe::core::decode_conversation_checkpoint(encoded,retained),
                    "invalid accepted");
            require(retained.snapshot().size()==2 &&
                    retained.snapshot()[0].text=="keep","mutation on failed load");
        } else if(name=="empty") {
            History empty({4,1024,4096});
            require(nanshe::core::encode_conversation_checkpoint(empty,encoded),
                    "empty encode");
            History recovered;
            require(nanshe::core::decode_conversation_checkpoint(encoded,recovered) &&
                    recovered.snapshot().empty(),"empty decode");
        } else return 2;
        std::cout<<"PASS: nanshe checkpoint "<<name<<"\n";
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;
    }
}
