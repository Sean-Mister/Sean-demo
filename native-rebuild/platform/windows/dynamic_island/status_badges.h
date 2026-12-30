#pragma once
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
namespace lume::platform::windows {
inline constexpr std::string_view StatusKeys="wdlqgex";
using StatusNumbers=std::array<unsigned,StatusKeys.size()>;
inline constexpr std::array<std::string_view,StatusKeys.size()> StatusSources{
    "wechat","codex","lvzhou","qq","figma","feishu","wecom"};
// Use a monotonic signal count as well as the published number: a new
// attention event can arrive even when the displayed badge is already 99+.
struct StatusArrivals {
    StatusNumbers previous{},signals{};
    std::array<unsigned long long,StatusKeys.size()> last{};
    bool ready=false;
    std::string Take(std::string_view configured,const StatusNumbers& counts,const StatusNumbers& events,
                     bool fullscreen,unsigned long long now){
        std::string result;
        for(std::size_t i=0;i<counts.size();++i){
            const bool signal=events[i]!=signals[i];
            const bool increased=counts[i]>previous[i];
            if(!counts[i])last[i]=0;
            if(ready && counts[i] && (signal || increased)){
                const bool repeat=!signal && last[i] && now-last[i]<4000;
                if(fullscreen && !repeat && configured.find(StatusKeys[i])!=configured.npos)result+=StatusKeys[i];
                last[i]=now;
            }
        }
        previous=counts;signals=events;ready=true;
        return result;
    }
};
inline std::wstring StatusLabel(char key,bool english){
    switch(key){
    case 'w':return english?L"WeChat":L"微信";
    case 'd':return L"Codex";
    case 'l':return english?L"Lvzhou":L"绿舟";
    case 'q':return L"QQ";
    case 'g':return L"Figma";
    case 'e':return english?L"Feishu":L"飞书";
    case 'x':return english?L"WeCom":L"企业微信";
    default:return {};
    }
}
inline std::wstring BadgeText(unsigned n){
    return !n ? L"" : n>=100 ? L"99+" : std::to_wstring(n);
}
// Only parse explicit unread metadata or a bounded, bracketed badge.
// A version (e.g. 绿舟3.0), date or the number of open windows is not a badge.
inline int PublishedBadge(std::wstring_view text) {
    for(std::size_t i=0;i<text.size();++i){
        if(text[i]<L'0' || text[i]>L'9')continue;
        std::size_t j=i;int count=0;
        while(j<text.size() && text[j]>=L'0' && text[j]<=L'9'){
            count=std::min(100,count*10+text[j]-L'0');++j;
        }
        if(j<text.size() && text[j]==L'+'){count=100;++j;}
        const auto before=text.substr(0,i);
        auto after=text.substr(j);
        const bool bracket=i && !after.empty() && ((text[i-1]==L'(' && after[0]==L')') ||
            (text[i-1]==L'[' && after[0]==L']') || (text[i-1]==L'（' && after[0]==L'）'));
        if(bracket && (i==1 || after.size()==1))return count;
        while(!after.empty() && after.front()==L' ')after.remove_prefix(1);
        for(auto label:{L"条未读",L"条新消息",L"条消息",L"个通知",L"未读",L"unread",L"new message",L"notification"})
            if(after.find(label)==0)return count;
        if(before.size()>=3 && (before.substr(before.size()-3)==L"未读：" || before.substr(before.size()-3)==L"未读:"))return count;
        i=j-1;
    }
    return -1;
}
struct StatusCounter {
    int reported=-1;
    unsigned events=0;
    bool acknowledged=false;
    void Signal(){
        acknowledged=false;
        if(reported<=0)events=std::min(100u,events+1);
    }
    void Update(int number){
        if(number==reported)return;
        if(number>=0 || reported>0)events=0;
        acknowledged=false;
        reported=number;
    }
    void Clear(){events=0;acknowledged=true;}
    unsigned Value()const{return acknowledged?0:reported>0?static_cast<unsigned>(reported):events;}
};
}
