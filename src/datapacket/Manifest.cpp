#include <datapacket/Manifest.h>
#include <datapacket/DataPacket.h>
#include <datapacket/NetworkPolicy.h>
#include <algorithm>
#include <set>
namespace salix::datapacket {
namespace {
bool tag(const std::string& s) noexcept {
    if(s.empty()||s.size()>64)return false;
    for(char c:s)if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||
                        c=='-'||c=='_'||c=='.'))return false;
    return true;
}
void add(std::vector<std::uint8_t>& out,std::uint64_t value,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));
}
bool take(const std::vector<std::uint8_t>& in,std::size_t& at,unsigned size,
          std::uint64_t& out) noexcept {
    if(size>8||at>in.size()||size>in.size()-at)return false;
    out=0;for(unsigned i=0;i<size;++i)out|=std::uint64_t(in[at+i])<<(8*i);
    at+=size;return true;
}
bool text(const std::vector<std::uint8_t>& in,std::size_t& at,
          std::size_t len,std::string& out) {
    if(at>in.size()||len>in.size()-at)return false;
    out.assign(in.begin()+static_cast<std::ptrdiff_t>(at),
               in.begin()+static_cast<std::ptrdiff_t>(at+len));
    at+=len;return true;
}
}
bool validate_manifest(const DataPacketManifest& m) noexcept {
    if(!m.id||!m.correlation_id||m.items.empty()||
       m.items.size()>MaxManifestItems)return false;
    std::uint64_t total=0;
    for(std::size_t i=0;i<m.items.size();++i) {
        const auto& item=m.items[i];
        if(!item.id||!item.max_bytes||item.max_bytes>MaxItemBytes||
           item.requested_url.size()>1024||item.expected_mime.size()>MaxMimeLength||
           !canonical_mime(item.expected_mime)||!tag(item.purpose))return false;
        std::string host;
        if(!parse_https_url(item.requested_url,host))return false;
        if(total>MaxConsignmentBytes-item.max_bytes)return false;
        total+=item.max_bytes;
        for(std::size_t j=0;j<i;++j)
            if(m.items[j].id==item.id||
               m.items[j].requested_url==item.requested_url)return false;
    }
    return true;
}
bool encode_manifest(const DataPacketManifest& m,
                     std::vector<std::uint8_t>& output) {
    if(!validate_manifest(m))return false;
    std::vector<std::uint8_t> result;
    result.reserve(24+m.items.size()*128);
    result.insert(result.end(),{'D','P','M','1'});
    add(result,1,2);add(result,m.items.size(),2);
    add(result,m.id,8);add(result,m.correlation_id,8);
    for(const auto& item:m.items){
        add(result,item.id,8);
        add(result,item.max_bytes,4);
        add(result,item.requested_url.size(),2);
        add(result,item.expected_mime.size(),2);
        add(result,item.purpose.size(),2);
        add(result,0,2);add(result,0,4);
        result.insert(result.end(),item.requested_url.begin(),item.requested_url.end());
        result.insert(result.end(),item.expected_mime.begin(),item.expected_mime.end());
        result.insert(result.end(),item.purpose.begin(),item.purpose.end());
    }
    output=std::move(result);
    return true;
}
bool decode_manifest(const std::vector<std::uint8_t>& in,
                     DataPacketManifest& output) {
    if(in.size()<24||in.size()>24+MaxManifestItems*(24+1024+MaxMimeLength+64)||
       in[0]!='D'||in[1]!='P'||in[2]!='M'||in[3]!='1')return false;
    std::size_t at=4;std::uint64_t ver=0,count=0,id=0,correlation=0;
    if(!take(in,at,2,ver)||ver!=1||!take(in,at,2,count)||
       count==0||count>MaxManifestItems||!take(in,at,8,id)||
       !take(in,at,8,correlation))return false;
    DataPacketManifest m;m.id=id;m.correlation_id=correlation;
    for(std::size_t i=0;i<count;++i) {
        std::uint64_t iid=0,max=0,ul=0,ml=0,pl=0,flags=0,reserved=0;
        if(!take(in,at,8,iid)||!take(in,at,4,max)||
           !take(in,at,2,ul)||!take(in,at,2,ml)||!take(in,at,2,pl)||
           !take(in,at,2,flags)||!take(in,at,4,reserved)||
           flags||reserved||ul==0||ul>1024||ml==0||ml>MaxMimeLength||
           pl==0||pl>64||at>in.size()||
           ul+ml+pl>in.size()-at)return false;
        ManifestItem item;item.id=iid;item.max_bytes=static_cast<std::uint32_t>(max);
        if(!text(in,at,static_cast<std::size_t>(ul),item.requested_url)||
           !text(in,at,static_cast<std::size_t>(ml),item.expected_mime)||
           !text(in,at,static_cast<std::size_t>(pl),item.purpose))return false;
        m.items.push_back(std::move(item));
    }
    if(at!=in.size()||!validate_manifest(m))return false;
    output=std::move(m);return true;
}
}