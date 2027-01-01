#include <core/ConversationCheckpoint.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace nanshe::core {
namespace {
constexpr std::size_t MaxBytes=8192;
constexpr std::size_t MaxPairs=4;
constexpr std::size_t MaxTextBytes=4096;
constexpr char Magic[6]={'N','S','H','C','1','\0'};
std::uint32_t crc32(std::string_view bytes) noexcept {
    std::uint32_t value=0xffffffffU;
    for(unsigned char c:bytes) {
        value^=c;
        for(unsigned i=0;i<8;++i)
            value=(value>>1) ^ ((value&1U)?0xedb88320U:0U);
    }
    return value^0xffffffffU;
}
void put16(std::string& out,std::uint16_t v) {
    out.push_back(static_cast<char>(v&0xffU));
    out.push_back(static_cast<char>((v>>8)&0xffU));
}
void put32(std::string& out,std::uint32_t v) {
    for(unsigned i=0;i<4;++i)
        out.push_back(static_cast<char>((v>>(i*8))&0xffU));
}
bool get16(std::string_view src,std::size_t& cursor,std::size_t end,
           std::uint16_t& out) noexcept {
    if(cursor>end || end-cursor<2)return false;
    const auto a=static_cast<unsigned char>(src[cursor++]);
    const auto b=static_cast<unsigned char>(src[cursor++]);
    out=static_cast<std::uint16_t>(a | (static_cast<unsigned>(b)<<8));
    return true;
}
std::uint32_t get32(std::string_view src,std::size_t cursor) noexcept {
    std::uint32_t value=0;
    for(unsigned i=0;i<4;++i)
        value|=static_cast<std::uint32_t>(
            static_cast<unsigned char>(src[cursor+i]))<<(8*i);
    return value;
}
bool append_text(std::string& into,std::string_view text) {
    if(text.empty() || text.size()>1024)return false;
    put16(into,static_cast<std::uint16_t>(text.size()));
    into.append(text.data(),text.size());
    return true;
}
} // namespace

bool encode_conversation_checkpoint(const ConversationHistory& history,
                                    std::string& output) {
    if(history.has_pending_user())return false;
    const auto messages=history.snapshot();
    if(messages.size()%2!=0 || messages.size()>MaxPairs*2 ||
       history.bytes_in_use()>MaxTextBytes)return false;
    ConversationHistory checked({MaxPairs,1024,MaxTextBytes});
    for(std::size_t i=0;i<messages.size();i+=2) {
        if(messages[i].role!=ConversationHistory::Role::User ||
           messages[i+1].role!=ConversationHistory::Role::Assistant ||
           !checked.append_user(messages[i].text) ||
           !checked.append_assistant(messages[i+1].text))
            return false;
    }
    if(checked.complete_pairs()!=messages.size()/2)return false;
    std::string bytes(Magic,sizeof(Magic));
    bytes.push_back(static_cast<char>(messages.size()/2));
    for(const auto& message:messages) {
        if(!append_text(bytes,message.text))return false;
    }
    if(bytes.size()+4>MaxBytes)return false;
    put32(bytes,crc32(bytes));
    output=std::move(bytes);
    return true;
}

bool decode_conversation_checkpoint(std::string_view bytes,
                                    ConversationHistory& output) {
    if(bytes.size()<sizeof(Magic)+1+4 || bytes.size()>MaxBytes)return false;
    for(std::size_t i=0;i<sizeof(Magic);++i)
        if(bytes[i]!=Magic[i])return false;
    const auto count=static_cast<unsigned char>(bytes[sizeof(Magic)]);
    if(count>MaxPairs)return false;
    const std::size_t end=bytes.size()-4;
    if(get32(bytes,end)!=crc32(bytes.substr(0,end)))return false;
    std::size_t cursor=sizeof(Magic)+1;
    ConversationHistory checked({MaxPairs,1024,MaxTextBytes});
    for(std::size_t i=0;i<count;++i) {
        for(unsigned role=0;role<2;++role) {
            std::uint16_t length=0;
            if(!get16(bytes,cursor,end,length) || length==0 ||
               length>1024 || cursor>end ||
               static_cast<std::size_t>(length)>end-cursor)
                return false;
            const std::string_view text=bytes.substr(cursor,length);
            cursor+=length;
            const bool accepted=role==0 ?
                checked.append_user(text):checked.append_assistant(text);
            if(!accepted)return false;
        }
    }
    if(cursor!=end || checked.complete_pairs()!=count)return false;
    output=std::move(checked);
    return true;
}
} // namespace nanshe::core
