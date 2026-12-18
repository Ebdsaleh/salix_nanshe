#include <datapacket/JsonSyntax.h>
#include <cstddef>
namespace salix::datapacket {
namespace {
class Parser {
public:
    explicit Parser(const std::vector<std::uint8_t>& b):b_(b){}
    bool complete() {
        spaces();const bool ok=value(0);spaces();
        return ok&&i_==b_.size();
    }
private:
    const std::vector<std::uint8_t>& b_;
    std::size_t i_=0;
    void spaces(){while(i_<b_.size()&&(b_[i_]==' '||b_[i_]=='\n'||
        b_[i_]=='\r'||b_[i_]=='\t'))++i_;}
    bool eat(char c){if(i_<b_.size()&&b_[i_]==static_cast<unsigned char>(c)){++i_;return true;}return false;}
    bool digits(){std::size_t n=i_;while(i_<b_.size()&&b_[i_]>='0'&&b_[i_]<='9')++i_;return i_>n;}
    bool hex4(std::uint32_t& out) {
        if(i_>b_.size()||b_.size()-i_<4)return false;
        out=0;
        for(int n=0;n<4;++n){const auto c=b_[i_++];unsigned k=0;
            if(c>='0'&&c<='9')k=c-'0';
            else if(c>='a'&&c<='f')k=c-'a'+10;
            else if(c>='A'&&c<='F')k=c-'A'+10;
            else return false;
            out=out*16+k;
        }return true;
    }
    bool string() {
        if(!eat('"'))return false;
        while(i_<b_.size()) {
            const auto c=b_[i_++];
            if(c=='"')return true;
            if(c<0x20)return false;
            if(c!='\\')continue;
            if(i_==b_.size())return false;
            const auto esc=b_[i_++];
            if(esc=='"'||esc=='\\'||esc=='/'||esc=='b'||esc=='f'||
               esc=='n'||esc=='r'||esc=='t')continue;
            if(esc!='u')return false;
            std::uint32_t hi=0;
            if(!hex4(hi))return false;
            if(hi>=0xdc00&&hi<=0xdfff)return false;
            if(hi>=0xd800&&hi<=0xdbff) {
                if(!eat('\\')||!eat('u'))return false;
                std::uint32_t lo=0;
                if(!hex4(lo)||lo<0xdc00||lo>0xdfff)return false;
            }
        }
        return false;
    }
    bool number() {
        eat('-');
        if(eat('0')) {
            if(i_<b_.size()&&b_[i_]>='0'&&b_[i_]<='9')return false;
        } else {
            if(i_==b_.size()||b_[i_]<'1'||b_[i_]>'9'||!digits())return false;
        }
        if(eat('.')&&!digits())return false;
        if(eat('e')||eat('E')){if(!eat('+'))eat('-');if(!digits())return false;}
        return true;
    }
    bool literal(const char* word) {
        for(const char* p=word;*p;++p)if(!eat(*p))return false;
        return true;
    }
    bool value(unsigned depth) {
        if(depth>16||i_>=b_.size())return false;
        if(eat('{')) {
            spaces();if(eat('}'))return true;
            for(;;) {
                if(!string())return false;
                spaces();if(!eat(':'))return false;
                spaces();if(!value(depth+1))return false;
                spaces();if(eat('}'))return true;
                if(!eat(','))return false;
                spaces();
            }
        }
        if(eat('[')) {
            spaces();if(eat(']'))return true;
            for(;;) {
                if(!value(depth+1))return false;
                spaces();if(eat(']'))return true;
                if(!eat(','))return false;
                spaces();
            }
        }
        if(b_[i_]=='"')return string();
        if(b_[i_]=='t')return literal("true");
        if(b_[i_]=='f')return literal("false");
        if(b_[i_]=='n')return literal("null");
        return number();
    }
};
}
bool valid_json_syntax(const std::vector<std::uint8_t>& bytes) noexcept {
    if(bytes.empty()||bytes.size()>1024u*1024u)return false;
    return Parser(bytes).complete();
}
}