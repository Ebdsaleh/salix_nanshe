#include <datapacket/NetworkPolicy.h>
#include <array>
#include <cstdint>
#include <utility>
namespace salix::datapacket {
namespace {
bool host_label(const std::string& host,std::size_t start,std::size_t end) {
    if(end<=start||end-start>63||host[start]=='-'||host[end-1]=='-')return false;
    for(std::size_t i=start;i<end;++i){const char c=host[i];
        if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'))return false;}
    return true;
}
bool dotted_ipv4(const std::string& ip,std::array<unsigned,4>& o) {
    std::size_t start=0;
    for(unsigned part=0;part<4;++part) {
        const auto end=ip.find('.',start);
        if((part<3 && end==std::string::npos)||
           (part==3 && end!=std::string::npos))return false;
        const auto last=part==3?ip.size():end;
        if(last<=start||last-start>3||
           (last-start>1&&ip[start]=='0'))return false;
        unsigned n=0;
        for(auto i=start;i<last;++i){if(ip[i]<'0'||ip[i]>'9')return false;
            n=n*10+static_cast<unsigned>(ip[i]-'0');}
        if(n>255)return false;
        o[part]=n;start=last+1;
    }
    return true;
}
}
bool parse_https_url(const std::string& url,std::string& host) noexcept {
    if(url.size()<12||url.size()>1024||
       url.compare(0,8,"https://")!=0)return false;
    const auto end=url.find_first_of("/?",8);
    const auto limit=end==std::string::npos?url.size():end;
    if(limit<=8||limit-8>253)return false;
    auto candidate=url.substr(8,limit-8);
    if(candidate.find_first_of("@:%[]\\#")!=std::string::npos ||
       candidate.front()=='.'||candidate.back()=='.')return false;
    if(candidate.find('.')==std::string::npos)return false;
    std::size_t start=0;
    for(;;){const auto dot=candidate.find('.',start);
        const auto last=dot==std::string::npos?candidate.size():dot;
        if(!host_label(candidate,start,last))return false;
        if(dot==std::string::npos)break;
        start=dot+1;
    }
    const auto last=candidate.rfind('.');
    const auto tld=candidate.substr(last+1);
    if(tld=="local"||tld=="localhost"||tld=="internal"||tld=="test"||
       tld=="invalid"||tld=="example"||tld=="onion")return false;
    // Disallow numeric/literal-IP authority (including all-numeric TLD).
    bool numeric=true;
    for(char c:tld)if(c<'0'||c>'9')numeric=false;
    if(numeric)return false;
    for(std::size_t i=limit;i<url.size();++i){
        const unsigned char c=static_cast<unsigned char>(url[i]);
        if(c<=0x20||c>=0x7f||c=='\\'||c=='#'||c=='@')return false;
        if(c=='%') {
            if(i+2>=url.size())return false;
            for(int k=1;k<=2;++k){const char h=url[i+k];
                if(!((h>='0'&&h<='9')||(h>='A'&&h<='F')))return false;}
            i+=2;
        }
    }
    host=std::move(candidate);return true;
}
bool public_ip(const std::string& ip) noexcept {
    std::array<unsigned,4> a{};
    if(!dotted_ipv4(ip,a))return false;
    const unsigned x=a[0],y=a[1],z=a[2];
    if(x==0||x==10||x==127||x>=224||
       (x==169&&y==254)||(x==100&&y>=64&&y<=127)||
       (x==172&&y>=16&&y<=31)||
       // Intentionally fail closed on the entire 192.0.0.0/24 special-use block,
       // including globally reachable exceptions, pending explicit review.
       (x==192&&(y==168||y==0||(y==88&&z==99)))||
       (x==198&&(y==18||y==19||(y==51&&z==100)))||
       (x==203&&y==0&&z==113))return false;
    return true;
}
bool approved_endpoint(const std::vector<std::string>& resolved,
                       const std::string& connected) noexcept {
    if(resolved.empty()||resolved.size()>8||!public_ip(connected))return false;
    bool found=false;
    for(const auto& ip:resolved){if(!public_ip(ip))return false;
        if(ip==connected)found=true;}
    return found;
}
}