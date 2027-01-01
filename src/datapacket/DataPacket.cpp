#include <datapacket/DataPacket.h>
#include <algorithm>
#include <limits>
namespace salix::datapacket {
namespace {
void u16(std::vector<std::uint8_t>& v,std::size_t p,std::uint16_t n) {
    for(unsigned i=0;i<2;++i)v[p+i]=static_cast<std::uint8_t>(n>>(8*i));
}
void u32(std::vector<std::uint8_t>& v,std::size_t p,std::uint32_t n) {
    for(unsigned i=0;i<4;++i)v[p+i]=static_cast<std::uint8_t>(n>>(8*i));
}
void u64(std::vector<std::uint8_t>& v,std::size_t p,std::uint64_t n) {
    for(unsigned i=0;i<8;++i)v[p+i]=static_cast<std::uint8_t>(n>>(8*i));
}
std::uint64_t get(const std::vector<std::uint8_t>& v,std::size_t p,unsigned count) {
    std::uint64_t n=0;
    for(unsigned i=0;i<count;++i)n|=static_cast<std::uint64_t>(v[p+i])<<(i*8);
    return n;
}
bool known(PacketKind k) noexcept {
    return k==PacketKind::PassiveText||k==PacketKind::PassiveBinary||
           k==PacketKind::Manifest||k==PacketKind::ConsignmentReport;
}
}
bool canonical_mime(const std::string& mime) noexcept {
    if(mime.size()<3||mime.size()>MaxMimeLength)return false;
    const auto slash=mime.find('/');
    if(slash==std::string::npos||slash==0||slash+1==mime.size()||
       mime.find('/',slash+1)!=std::string::npos)return false;
    for(unsigned char c:mime) {
        if(c=='/')continue;
        if((c>='a'&&c<='z')||(c>='0'&&c<='9')||
           c=='-'||c=='_'||c=='.'||c=='+')continue;
        return false;
    }
    return true;
}
bool encode_packet(const Packet& packet,std::vector<std::uint8_t>& output) {
    if(!known(packet.kind)||!packet.correlation_id||
       !canonical_mime(packet.mime)||packet.payload.size()>MaxPacketPayload)
        return false;
    const Digest digest=sha256(packet.payload);
    // Supplied integrity metadata must match the payload, no silent correction.
    if(!equal_digest(digest,packet.content_sha256))return false;
    const auto size=PacketHeaderBytes+packet.mime.size()+packet.payload.size();
    std::vector<std::uint8_t> wire(size,0);
    wire[0]='S';wire[1]='D';wire[2]='P';wire[3]='1';
    u16(wire,4,WireVersion);
    u16(wire,6,static_cast<std::uint16_t>(packet.kind));
    u64(wire,12,packet.correlation_id);
    u32(wire,20,static_cast<std::uint32_t>(packet.payload.size()));
    u32(wire,24,static_cast<std::uint32_t>(packet.mime.size()));
    std::copy(digest.begin(),digest.end(),wire.begin()+28);
    std::copy(packet.mime.begin(),packet.mime.end(),wire.begin()+PacketHeaderBytes);
    std::copy(packet.payload.begin(),packet.payload.end(),
              wire.begin()+PacketHeaderBytes+packet.mime.size());
    output=std::move(wire);
    return true;
}
bool decode_packet(const std::vector<std::uint8_t>& input,Packet& output) {
    if(input.size()<PacketHeaderBytes||input[0]!='S'||input[1]!='D'||
       input[2]!='P'||input[3]!='1'||get(input,4,2)!=WireVersion||
       get(input,8,2)!=0||get(input,10,2)!=0||get(input,60,4)!=0)
        return false;
    const auto kind=static_cast<PacketKind>(get(input,6,2));
    const auto correlation=get(input,12,8);
    const auto length=get(input,20,4),desc=get(input,24,4);
    if(!known(kind)||!correlation||length>MaxPacketPayload||
       desc==0||desc>MaxMimeLength||desc>input.size()-PacketHeaderBytes||
       length!=input.size()-PacketHeaderBytes-desc)return false;
    Packet packet;
    packet.kind=kind;
    packet.correlation_id=correlation;
    packet.mime.assign(input.begin()+PacketHeaderBytes,
                       input.begin()+PacketHeaderBytes+static_cast<std::size_t>(desc));
    if(!canonical_mime(packet.mime))return false;
    packet.payload.assign(input.begin()+PacketHeaderBytes+static_cast<std::size_t>(desc),
                          input.end());
    std::copy_n(input.begin()+28,packet.content_sha256.size(),
                packet.content_sha256.begin());
    if(!equal_digest(packet.content_sha256,sha256(packet.payload)))return false;
    output=std::move(packet);
    return true;
}
}