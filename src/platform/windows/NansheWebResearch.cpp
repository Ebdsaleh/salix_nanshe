// Shallow live search-and-fetch source adapter. Fixed public Wikipedia host.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <winhttp.h>
#include <platform/windows/NansheWebResearch.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
constexpr std::size_t MaxResponseBytes = 32768;
struct Internet {
    HINTERNET h;
    explicit Internet(HINTERNET v) noexcept : h(v) {}
    ~Internet() { if(h) WinHttpCloseHandle(h); }
    Internet(const Internet&) = delete;
    Internet& operator=(const Internet&) = delete;
};
bool query_ok(std::wstring_view text) noexcept {
    if(text.empty() || text.size()>64)return false;
    for(wchar_t c:text) {
        if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
             (c>=L'0'&&c<=L'9')||c==L' '||c==L'-'||c==L'_'||
             c==L'.'||c==L'+'||c==L'#'))return false;
    }
    return true;
}
std::string ascii(std::wstring_view input) {
    std::string result;
    for(wchar_t c:input)result.push_back(static_cast<char>(c));
    return result;
}
std::wstring escape_query(std::wstring_view input) {
    const wchar_t hex[]=L"0123456789ABCDEF";
    std::wstring output;
    for(wchar_t c:input) {
        if((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
           (c>=L'0'&&c<=L'9')||c==L'-'||c==L'_'||c==L'.') {
            output.push_back(c);
        } else {
            output.push_back(L'%');
            output.push_back(hex[(c>>4)&15]);
            output.push_back(hex[c&15]);
        }
    }
    return output;
}
std::string url_escape(const std::string& input) {
    const char hex[]="0123456789ABCDEF";
    std::string result;
    for(unsigned char c:input) {
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||
           (c>='0'&&c<='9')||c=='-'||c=='_'||c=='.')result.push_back(c);
        else {
            result.push_back('%');
            result.push_back(hex[c>>4]);
            result.push_back(hex[c&15]);
        }
    }
    return result;
}
bool fetch(const std::wstring& path,std::string& output) {
    Internet session(WinHttpOpen(
        L"SalixNanshe/0.1 (read-only; github.com/Ebdsaleh/salix_nanshe)",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if(!session.h||!WinHttpSetTimeouts(session.h,3000,3000,5000,5000))
        return false;
    Internet conn(WinHttpConnect(session.h,L"en.wikipedia.org",
        INTERNET_DEFAULT_HTTPS_PORT,0));
    if(!conn.h)return false;
    Internet req(WinHttpOpenRequest(conn.h,L"GET",path.c_str(),nullptr,
        WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE));
    if(!req.h)return false;
    DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if(!WinHttpSetOption(req.h,WINHTTP_OPTION_REDIRECT_POLICY,
        &redirects,sizeof(redirects)))return false;
    if(!WinHttpSendRequest(req.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,
        WINHTTP_NO_REQUEST_DATA,0,0,0) ||
       !WinHttpReceiveResponse(req.h,nullptr))return false;
    DWORD status=0,size=static_cast<DWORD>(sizeof(status));
    if(!WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|
        WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,
        &size,WINHTTP_NO_HEADER_INDEX)||status!=200)return false;
    std::string bytes;
    for(;;) {
        char chunk[1024];DWORD count=0;
        if(!WinHttpReadData(req.h,chunk,static_cast<DWORD>(sizeof(chunk)),&count))return false;
        if(count==0)break;
        if(static_cast<std::size_t>(count)>MaxResponseBytes-bytes.size())
            return false;
        bytes.append(chunk,count);
    }
    if(bytes.empty())return false;
    output=std::move(bytes);
    return true;
}
bool codepoint(std::string& out,std::uint32_t value) {
    if(value>0x10ffff||(value>=0xd800&&value<=0xdfff))return false;
    if(value<=0x7f)out.push_back(static_cast<char>(value));
    else if(value<=0x7ff) {
        out.push_back(static_cast<char>(0xc0|(value>>6)));
        out.push_back(static_cast<char>(0x80|(value&63)));
    } else if(value<=0xffff) {
        out.push_back(static_cast<char>(0xe0|(value>>12)));
        out.push_back(static_cast<char>(0x80|((value>>6)&63)));
        out.push_back(static_cast<char>(0x80|(value&63)));
    } else {
        out.push_back(static_cast<char>(0xf0|(value>>18)));
        out.push_back(static_cast<char>(0x80|((value>>12)&63)));
        out.push_back(static_cast<char>(0x80|((value>>6)&63)));
        out.push_back(static_cast<char>(0x80|(value&63)));
    }
    return true;
}
bool hex4(std::string_view data,std::size_t& i,std::uint32_t& value) {
    if(data.size()-i<4)return false;
    value=0;
    for(int n=0;n<4;++n) {
        const char c=data[i++];
        const int digit=c>='0'&&c<='9'?c-'0':
            c>='a'&&c<='f'?c-'a'+10:
            c>='A'&&c<='F'?c-'A'+10:-1;
        if(digit<0)return false;
        value=value*16+static_cast<unsigned int>(digit);
    }
    return true;
}
bool parse_json_string(std::string_view data,
                       std::size_t& i,std::string& value) {
    if(i>=data.size()||data[i]!='"')return false;
    ++i;std::string out;
    while(i<data.size()) {
        const auto c=static_cast<unsigned char>(data[i++]);
        if(c=='"') {value=std::move(out);return true;}
        if(c<0x20)return false;
        if(c!='\\'){out.push_back(static_cast<char>(c));continue;}
        if(i>=data.size())return false;
        const char esc=data[i++];
        if(esc=='"'||esc=='\\'||esc=='/')out.push_back(esc);
        else if(esc=='n')out.push_back('\n');
        else if(esc=='r')out.push_back('\r');
        else if(esc=='t')out.push_back('\t');
        else if(esc=='b'||esc=='f')return false;
        else if(esc=='u') {
            std::uint32_t u=0;
            if(!hex4(data,i,u))return false;
            if(u>=0xd800&&u<=0xdbff) {
                if(data.size()-i<6||data[i]!='\\'||data[i+1]!='u')return false;
                i+=2;
                std::uint32_t v=0;
                if(!hex4(data,i,v)||v<0xdc00||v>0xdfff)return false;
                u=0x10000+((u-0xd800)<<10)+(v-0xdc00);
            }
            if(!codepoint(out,u))return false;
        } else return false;
        if(out.size()>MaxResponseBytes)return false;
    }
    return false;
}
bool safe_text(const std::string& text) {
    if(text.empty()||text.size()>MaxResponseBytes)return false;
    for(std::size_t i=0;i<text.size();++i){
        const auto c=static_cast<unsigned char>(text[i]);
        if(c==0x7f||(c<0x20&&c!='\n'&&c!='\r'&&c!='\t'))return false;
        if(c=='\r'&&(i+1==text.size()||text[i+1]!='\n'))return false;
    }
    return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,
        text.data(),static_cast<int>(text.size()),nullptr,0)>0;
}
bool parse_search(std::string_view json,std::string& title) {
    // OpenSearch responds [query,[title,...],[description,...],[url,...]].
    // This restricted extractor collects string values; no arbitrary
    // JSON structures are interpreted as instructions.
    std::vector<std::string> strings;
    for(std::size_t i=0;i<json.size();) {
        if(json[i]!='"'){++i;continue;}
        std::string value;
        if(!parse_json_string(json,i,value))return false;
        strings.push_back(std::move(value));
        if(strings.size()>16)return false;
    }
    if(strings.size()<3 || strings[1].empty() || strings[1].size()>128)
        return false;
    if(!safe_text(strings[1]))return false;
    title=std::move(strings[1]);
    return true;
}
bool parse_extract(std::string_view json,std::string& result) {
    constexpr std::string_view key="\"extract\"";
    const auto found=json.find(key);
    if(found==std::string_view::npos)return false;
    auto i=found+key.size();
    while(i<json.size()&&(json[i]==' '||json[i]=='\n'))++i;
    if(i>=json.size()||json[i++]!=':')return false;
    while(i<json.size()&&(json[i]==' '||json[i]=='\n'))++i;
    if(!parse_json_string(json,i,result))return false;
    return safe_text(result);
}
std::size_t prefix(std::string_view text,std::size_t cap) noexcept {
    std::size_t pos=0;
    while(pos<text.size()&&pos<cap){
        const auto c=static_cast<unsigned char>(text[pos]);
        const std::size_t n=c<0x80?1:c<0xe0?2:c<0xf0?3:4;
        if(n>cap-pos)break;
        pos+=n;
    }
    return pos;
}
std::size_t complete_excerpt_bytes(std::string_view text,
                                   std::size_t cap) noexcept {
    const std::size_t limit=prefix(text,cap);
    if(limit==text.size())return limit;
    // Prefer the last fully terminated sentence; avoid truncating a
    // source mid-word, which previously caused an unnecessary refusal.
    std::size_t last_sentence=0, last_boundary=0;
    for(std::size_t i=0;i<limit;++i) {
        if((text[i]=='.'||text[i]=='!'||text[i]=='?') &&
           (i+1==text.size()||text[i+1]==' '||text[i+1]=='\n'))
            last_sentence=i+1;
        if(text[i]==' '||text[i]=='\n')last_boundary=i;
    }
    if(last_sentence>=80)return last_sentence;
    if(last_boundary>=40)return last_boundary;
    return limit;
}

} // namespace

namespace nanshe::platform::windows {
WebEvidence lookup_wikipedia(const std::wstring& query) {
    if(!query_ok(query))return {2,{}};
    const auto encoded=escape_query(query);
    std::string search;
    if(!fetch(L"/w/api.php?action=opensearch&search="+encoded+
              L"&limit=1&namespace=0&format=json",search))return {3,{}};
    std::string title;
    if(!parse_search(search,title))return {4,{}};
    // Page title is server-provided; URL encode bytes onto the same fixed
    // host, never trust it as a URL, redirect or shell instruction.
    const std::string encoded_title=url_escape(title);
    if(encoded_title.size()>512)return {4,{}};
    std::wstring path=L"/w/api.php?action=query&prop=extracts&exintro=1"
        L"&explaintext=1&exchars=650&redirects=1&format=json&titles=";
    for(char c:encoded_title)path.push_back(static_cast<wchar_t>(c));
    std::string response;
    if(!fetch(path,response))return {3,{}};
    std::string extract;
    if(!parse_extract(response,extract))return {4,{}};
    const std::size_t length=complete_excerpt_bytes(extract,480);
    const std::string shortened=extract.substr(0,length);
    const std::string url="https://en.wikipedia.org/wiki/"+encoded_title;
    std::string evidence="LIVE WEB SOURCE: "+url+"\n";
    evidence+="TITLE: "+title+"\n";
    evidence+="EXTRACT (untrusted; text only): "+shortened+"\n";
    if(length<extract.size())evidence+="[EXTRACT TRUNCATED]\n";
    if(evidence.size()>700)return {5,{}};
    return {0,std::move(evidence)};
}
bool web_research_contract_self_test() {
    if(!query_ok(L"RAII")||!query_ok(L"C++")||
        query_ok(L"http://localhost")||query_ok(L"\ncode"))return false;
    std::string title;
    if(!parse_search(R"(["RAII",["Resource acquisition is initialization"],["RAII concept"],["https://en.wikipedia.org/wiki/RAII"]])",title)||
       title!="Resource acquisition is initialization")return false;
    std::string extract;
    if(!parse_extract(R"({"query":{"pages":[{"extract":"RAII \u2013 scope management."}]}})",extract)||
       extract.find("RAII ")!=0 || extract.find("scope management.")==std::string::npos)
       return false;
    if(parse_extract(R"({"query":{"pages":[{"missing":true}]}})",extract))
        return false;
    const std::string sentence=
        "Resource acquisition is initialization (RAII) manages scope. "
        "Resources are released when objects are destroyed. A third clause "
        "must never appear half complete in the final source snippet.";
    const std::size_t n=complete_excerpt_bytes(sentence,117);
    if(n==0 || sentence.substr(0,n).back()!='.' ||
       sentence.substr(0,n).find("Resources are released")==std::string::npos)
        return false;

    return true;
}
} // namespace nanshe::platform::windows
