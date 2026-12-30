#pragma once
#include <windows.h>
#include <hidsdi.h>
#include <shldisp.h>
#include "platform/windows/gesture_switcher.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <string>
#include <thread>
#include <future>
#include <vector>
#pragma comment(lib,"hid.lib")

namespace lume::platform::windows::video_shelf {
using namespace winrt::Windows::Media::Control;
using Session=GlobalSystemMediaTransportControlsSession;
using Manager=GlobalSystemMediaTransportControlsSessionManager;
using Playing=GlobalSystemMediaTransportControlsSessionPlaybackStatus;
inline std::wstring Lower(std::wstring s){
    for(auto& c:s)c=static_cast<wchar_t>(std::towlower(c));
    return s;
}
inline std::wstring Title(HWND w){
    wchar_t title[1024]{};
    GetWindowTextW(w,title,1024);
    return Lower(title);
}
inline bool Contains(const std::wstring& text,std::initializer_list<const wchar_t*> tags){
    for(auto tag:tags)if(text.find(tag)!=text.npos)return true;
    return false;
}
inline std::wstring Compact(const std::wstring& text){
    std::wstring result;
    for(auto c:text)if(std::iswalnum(c) || c>=0x3040)result+=c;
    return result;
}
// Chromium usually reports Music even for a movie. Require the foreground
// tab title and media title to agree, as well as independent video evidence.
inline bool Match(const std::wstring& tab,const std::wstring& media,bool full,bool video){
    const auto a=Compact(tab), b=Compact(media);
    if(b.empty() || a.find(b)==a.npos || (b.size()<3 && a.find(b)!=0))return false;
    if(Contains(tab,{L"youtube music",L"music.youtube",L"网易云音乐",L"酷狗音乐",L"qq音乐",
                     L"spotify",L"apple music",L"soundcloud",L"播客",L"podcast",L"豆瓣音乐"}))return false;
    return video || full || Contains(tab,{L"youtube",L"bilibili",L"哔哩哔哩",L"视频",L"电影",L"影视",
        L"番剧",L"影院",L"电视剧",L"在线播放",L"正在播放",L"爱奇艺",L"优酷",L"腾讯视频",L"芒果tv",
        L"抖音",L"快手",L"虎牙",L"斗鱼",L"直播",L"netflix",L"disney+",L"twitch",L"vimeo",
        L"iqiyi",L"youku",L"video",L".mp4",L".mkv",L".webm",L".m3u8",L"追剧",L"动漫",L"短剧"});
}
inline bool FullScreen(HWND w){
    MONITORINFO m{};m.cbSize=sizeof(m);RECT r{};
    if(IsZoomed(w) && (GetWindowLongPtrW(w,GWL_STYLE)&WS_CAPTION))return false;
    return GetWindowRect(w,&r) && GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&m)
        && r.left<=m.rcMonitor.left && r.top<=m.rcMonitor.top && r.right>=m.rcMonitor.right && r.bottom>=m.rcMonitor.bottom;
}
struct Browser {
    HWND window=nullptr;
    DWORD pid=0;
    bool edge=false,full=false;
    bool Valid()const{
        DWORD current=0;
        return window && GetWindowThreadProcessId(window,&current) && current==pid && IsWindowVisible(window);
    }
    static Browser Capture(HWND w){
        Browser b;
        wchar_t cls[64]{};
        if(!w || !GetClassNameW(w,cls,64) || wcscmp(cls,L"Chrome_WidgetWin_1") || IsIconic(w))return {};
        GetWindowThreadProcessId(w,&b.pid);
        if(!Switcher::BrowserProcess(b.pid,b.edge))return {};
        b.window=w;b.full=FullScreen(w);
        return b;
    }
    static std::vector<Browser> Pictures(){
        std::vector<Browser> result;
        EnumWindows([](HWND w,LPARAM data)->BOOL{
            if(!IsWindowVisible(w) || IsIconic(w) || !Switcher::PictureWindow(w) ||
               !Switcher::OnDisplay(w))return TRUE;
            DWORD cloaked=0;
            if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)return TRUE;
            auto target=Capture(w);
            if(target.Valid())reinterpret_cast<std::vector<Browser>*>(data)->push_back(target);
            return TRUE;
        },reinterpret_cast<LPARAM>(&result));
        return result;
    }
    DWORD FoldOnSwitch(HWND visible)const{
        // Sample the mode before focus moves. Chromium may change its
        // fullscreen bounds on deactivation, before media information arrives.
        return !edge && window==visible && Valid() && !IsIconic(window) &&
               (full || IsZoomed(window) || FullScreen(window)) ? pid : 0;
    }
    bool Switched()const{
        const auto fg=GetForegroundWindow();
        if(!Valid() || !fg || fg==window || GetAncestor(fg,GA_ROOTOWNER)==window || !IsWindowVisible(fg))return false;
        wchar_t cls[128]{};GetClassNameW(fg,cls,128);
        for(auto skip:{L"MultitaskingViewFrame",L"XamlExplorerHostIslandWindow",L"Windows.UI.Core.CoreWindow",
            L"TaskSwitcherWnd",L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",L"Progman",L"WorkerW",L"#32768"})
            if(!wcscmp(cls,skip))return false;
        return (GetWindowLongPtrW(fg,GWL_EXSTYLE)&WS_EX_TOOLWINDOW)==0;
    }
};
template<class T> auto Await(T op){
    if(op.wait_for(std::chrono::milliseconds(450))!=winrt::Windows::Foundation::AsyncStatus::Completed){
        op.Cancel();throw winrt::hresult_error(E_ABORT);
    }
    return op.GetResults();
}
// Native PiP uses a localized caption instead of the media title.
// Only pause a unique playing session in this browser. Never toggle.
inline bool PausePicture(const Browser& picture){
    try{
        auto manager=Await(Manager::RequestAsync());
        Session candidate{nullptr};
        for(const auto& session:manager.GetSessions()){
            auto id=Lower(session.SourceAppUserModelId().c_str());
            if(id.find(picture.edge?L"msedge":L"chrome")!=0)continue;
            auto info=session.GetPlaybackInfo();
            if(!info || info.PlaybackStatus()!=Playing::Playing)continue;
            if(candidate)return false;
            candidate=session;
        }
        return candidate && picture.Valid() && IsIconic(picture.window) &&
            Switcher::PictureWindow(picture.window) && Await(candidate.TryPauseAsync());
    }catch(...){return false;}
}
inline bool Pause(const Browser& from){
    try{
        if(!from.Switched())return false;
        const auto tab=Title(from.window);
        auto manager=Await(Manager::RequestAsync());
        Session candidate{nullptr};
        for(const auto& s:manager.GetSessions()){
            const auto id=Lower(s.SourceAppUserModelId().c_str());
            if(id.find(from.edge?L"msedge":L"chrome")!=0)continue;
            auto info=s.GetPlaybackInfo();
            if(!info || info.PlaybackStatus()!=Playing::Playing)continue;
            const auto props=Await(s.TryGetMediaPropertiesAsync());
            if(!props)continue;
            auto type=info.PlaybackType();
            const bool video=type && type.Value()==winrt::Windows::Media::MediaPlaybackType::Video;
            if(!Match(tab,Lower(props.Title().c_str()),from.full,video))continue;
            if(candidate)return false; // Multiple matching tabs: don't guess.
            candidate=s;
        }
        if(!candidate || !from.Switched() || Title(from.window)!=tab)return false;
        return Await(candidate.TryPauseAsync());
    }catch(...){return false;}
}

struct Touchpad {
    HANDLE device=nullptr;
    std::vector<BYTE> data;
    struct Contact{USHORT link;float maxX,maxY;};
    std::vector<Contact> contacts;
    PHIDP_PREPARSED_DATA Descriptor(){return reinterpret_cast<PHIDP_PREPARSED_DATA>(data.data());}
    bool Load(HANDLE dev){
        if(dev && device==dev)return true;
        device=nullptr;contacts.clear();
        UINT n=0;
        if(GetRawInputDeviceInfoW(dev,RIDI_PREPARSEDDATA,nullptr,&n)==UINT(-1) || !n || n>1048576)return false;
        data.resize(n);
        if(GetRawInputDeviceInfoW(dev,RIDI_PREPARSEDDATA,data.data(),&n)==UINT(-1))return false;
        HIDP_CAPS cap{};auto p=Descriptor();
        if(HidP_GetCaps(p,&cap)!=HIDP_STATUS_SUCCESS || cap.UsagePage!=13 || cap.Usage!=5)return false;
        USHORT count=cap.NumberInputValueCaps;
        std::vector<HIDP_VALUE_CAPS> values(count);
        if(HidP_GetValueCaps(HidP_Input,values.data(),&count,p)!=HIDP_STATUS_SUCCESS)return false;
        for(const auto& v:values)if(v.UsagePage==1 && v.NotRange.Usage==0x30 && v.LogicalMax>0){
            for(const auto& u:values)if(u.LinkCollection==v.LinkCollection && u.UsagePage==1 &&
                u.NotRange.Usage==0x31 && u.LogicalMax>0){
                contacts.push_back({v.LinkCollection,float(v.LogicalMax),float(u.LogicalMax)});break;
            }
        }
        if(contacts.size()<3)return false;
        device=dev;return true;
    }
    bool Read(char* report,ULONG size,unsigned& fingers,float& x,float& y){
        auto p=Descriptor();ULONG count=0;
        if(HidP_GetUsageValue(HidP_Input,13,0,0x54,&count,p,report,size)!=HIDP_STATUS_SUCCESS)return false;
        fingers=0;x=y=0;
        for(const auto& c:contacts){
            USAGE usages[16];ULONG n=16;
            if(HidP_GetUsages(HidP_Input,13,c.link,usages,&n,p,report,size)!=HIDP_STATUS_SUCCESS ||
               std::find(usages,usages+n,0x42)==usages+n)continue;
            ULONG a=0,b=0;
            if(HidP_GetUsageValue(HidP_Input,1,c.link,0x30,&a,p,report,size)!=HIDP_STATUS_SUCCESS ||
               HidP_GetUsageValue(HidP_Input,1,c.link,0x31,&b,p,report,size)!=HIDP_STATUS_SUCCESS)return false;
            ++fingers;x+=a/c.maxX;y+=b/c.maxY;
        }
        if(fingers){x/=fingers;y/=fingers;}
        return true;
    }
};
// The corner is independent of the hidden taskbar and of touchpad input.
struct DesktopCorner {
    bool armed=false;
    POINT previous{};
    bool Enter(POINT point,const RECT& screen,bool dragging){
        const LONG x=screen.right-1-point.x,y=screen.bottom-1-point.y;
        if(x<0 || y<0 || point.x<screen.left || point.y<screen.top)return false;
        if(x>=12 || y>=12)armed=true;
        if(x>=2 || y>=2)return false;
        const bool fire=armed && !dragging;
        armed=false;
        return fire;
    }
    void Poll(){
        POINT point{};
        if(!GetCursorPos(&point) || (point.x==previous.x && point.y==previous.y))return;
        previous=point;
        MONITORINFO display{};display.cbSize=sizeof(display);
        if(!GetMonitorInfoW(MonitorFromPoint(point,MONITOR_DEFAULTTONULL),&display))return;
        const auto held=GetAsyncKeyState(VK_LBUTTON)|GetAsyncKeyState(VK_RBUTTON)|GetAsyncKeyState(VK_MBUTTON);
        if(!Enter(point,display.rcMonitor,(held&0x8000)!=0))return;
        // MinimizeAll is one-way. A second visit must never bring apps back.
        CLSID id{};
        winrt::com_ptr<IShellDispatch> shell;
        if(SUCCEEDED(CLSIDFromProgID(L"Shell.Application",&id)) &&
           SUCCEEDED(CoCreateInstance(id,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,
                                      __uuidof(IShellDispatch),shell.put_void())) && shell)
            shell->MinimizeAll();
    }
};
// Windows 11 hosts Alt+Tab in a single Explorer surface. The secondary
// window is non-interactive: selection and focus stay with Explorer.
struct TaskSwitchMirror {
    HWND host=nullptr,source=nullptr;
    HTHUMBNAIL thumbnail=nullptr;
    static HWND TaskWindow(){
        const auto w=GetForegroundWindow();
        if(!w || !IsWindowVisible(w) || IsIconic(w))return nullptr;
        wchar_t name[96]{};
        if(!GetClassNameW(w,name,96))return nullptr;
        if(!wcscmp(name,L"XamlExplorerHostIslandWindow")){
            DWORD pid=0,shell=0;
            GetWindowThreadProcessId(w,&pid);GetWindowThreadProcessId(GetShellWindow(),&shell);
            if(!shell || shell!=pid)return nullptr;
            wchar_t title[96]{};
            GetWindowTextW(w,title,96);
            if(wcscmp(title,L"任务切换") && wcscmp(title,L"工作切換") &&
               _wcsicmp(title,L"Task Switching") && _wcsicmp(title,L"Task Switcher"))return nullptr;
        }else if(wcscmp(name,L"MultitaskingViewFrame") && wcscmp(name,L"TaskSwitcherWnd"))return nullptr;
        DWORD cloaked=0;
        if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked)return nullptr;
        return w;
    }
    static LRESULT CALLBACK Proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
        if(msg==WM_NCHITTEST)return HTTRANSPARENT;
        if(msg==WM_ERASEBKGND)return 1;
        if(msg==WM_CLOSE)return 0;
        return DefWindowProcW(w,msg,wp,lp);
    }
    void Hide(){
        if(host && IsWindowVisible(host))ShowWindow(host,SW_HIDE);
        if(thumbnail)DwmUnregisterThumbnail(thumbnail);
        source=nullptr;thumbnail=nullptr;
    }
    ~TaskSwitchMirror(){Hide();if(host)DestroyWindow(host);}
    static RECT Fit(RECT area,SIZE src){
        if(src.cx<=0 || src.cy<=0)return {};
        const double scale=std::min(double(area.right-area.left)/src.cx,double(area.bottom-area.top)/src.cy);
        LONG w=static_cast<LONG>(src.cx*scale+.5),h=static_cast<LONG>(src.cy*scale+.5);
        const LONG x=area.left+(area.right-area.left-w)/2,y=area.top+(area.bottom-area.top-h)/2;
        return {x,y,x+w,y+h};
    }
    bool Show(HWND w,RECT area){
        if(!host){
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);
            cls.lpszClassName=L"LumeAltTabMirror";cls.lpfnWndProc=Proc;
            if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
            host=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT|WS_EX_TOPMOST,
                cls.lpszClassName,L"Lume",WS_POPUP,area.left,area.top,1,1,nullptr,nullptr,cls.hInstance,nullptr);
            if(!host)return false;
            MARGINS glass{-1,-1,-1,-1};DwmExtendFrameIntoClientArea(host,&glass);
            BOOL disable=TRUE;DwmSetWindowAttribute(host,DWMWA_TRANSITIONS_FORCEDISABLED,&disable,sizeof(disable));
        }
        if(FAILED(DwmRegisterThumbnail(host,w,&thumbnail)))return false;
        SIZE size{};
        if(FAILED(DwmQueryThumbnailSourceSize(thumbnail,&size)) || size.cx<1 || size.cy<1)return false;
        const auto pos=Fit(area,size);
        const LONG width=pos.right-pos.left,height=pos.bottom-pos.top;
        if(!SetWindowPos(host,HWND_TOPMOST,pos.left,pos.top,width,height,SWP_NOACTIVATE))return false;
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags=DWM_TNP_VISIBLE|DWM_TNP_RECTDESTINATION|DWM_TNP_SOURCECLIENTAREAONLY;
        p.fVisible=TRUE;p.fSourceClientAreaOnly=TRUE;p.rcDestination={0,0,width,height};
        if(FAILED(DwmUpdateThumbnailProperties(thumbnail,&p)))return false;
        source=w;
        ShowWindow(host,SW_SHOWNOACTIVATE);
        return true;
    }
    void Poll(){
        const HWND w=TaskWindow();
        if(w==source)return;
        Hide();
        if(!w)return;
        struct Target{HMONITOR from;RECT area;};
        Target target{MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),{}};
        EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR m,HDC,LPRECT r,LPARAM data)->BOOL{
            auto& t=*reinterpret_cast<Target*>(data);
            if(m!=t.from && (r->right-r->left)>(t.area.right-t.area.left))t.area=*r;
            return TRUE;
        },reinterpret_cast<LPARAM>(&target));
        if(!IsRectEmpty(&target.area) && !Show(w,target.area))Hide();
    }
};

struct Shelf {
    TaskSwitchMirror taskSwitch;
    DesktopCorner corner;
    static constexpr UINT_PTR CornerTimer=6;
    HWND handle=nullptr;
    Touchpad pad;
    Swipe gesture;
    DownSwipe down;
    std::vector<Browser> pictures,folded;
    std::vector<std::future<void>> pictureWork;
    Switcher switcher;
    HWND startWindow=nullptr,requested=nullptr;
    bool prepared=false,custom=false;
    static constexpr UINT_PTR PreviewTimer=3,FocusTimer=4,VideoTimer=5;
    std::future<Browser> pauseWork;
    void CollectVideo(){
        pictureWork.erase(std::remove_if(pictureWork.begin(),pictureWork.end(),[](auto& job){
            return job.wait_for(std::chrono::milliseconds(0))==std::future_status::ready;
        }),pictureWork.end());
        if(!pauseWork.valid()){if(pictureWork.empty())KillTimer(handle,VideoTimer);return;}
        if(pauseWork.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready)return;
        if(pictureWork.empty())KillTimer(handle,VideoTimer);
        try{
            const auto target=pauseWork.get();
            if(target.Valid() && target.Switched())Park(target);
        }catch(...){}
    }
    void Cancel(){
        KillTimer(handle,PreviewTimer);switcher.Hide();prepared=false;
        gesture={};source={};startWindow=nullptr;
    }
    void Prepare(ULONGLONG now){
        if(prepared)return;
        switcher.Begin(startWindow,parked.Valid() && IsIconic(parked.window)?parked.window:nullptr,now);
        prepared=true;
    }
    void TickGesture(){
        const auto now=GetTickCount64();
        if(!gesture.tracking || !startWindow || GetForegroundWindow()!=startWindow ||
            now-gesture.last>Swipe::timeout){Cancel();return;}
        gesture.Update(now);
        if(custom && gesture.preview){
            Prepare(now);
            if(switcher.Destination(gesture.steps)!=switcher.index){
                switcher.Preview(gesture.steps);
                gesture.PreviewRendered(now,GetTickCount64());
            }
        }
    }
    Browser source,pending,parked;
    ULONGLONG deadline=0,settled=0;
    POINT start{};
    RECT area{};
    LONG offset=0,width=0,height=0;
    bool moved=false;
    double fraction=.84;

    Browser Top()const{return folded.empty()?parked:folded.back();}
    void FoldPictures(){
        for(const auto& p:pictures){
            if(!p.Valid() || !Switcher::PictureWindow(p.window))continue;
            if(!IsIconic(p.window) && !ShowWindowAsync(p.window,SW_SHOWMINNOACTIVE))continue;
            if(std::none_of(folded.begin(),folded.end(),[&](const Browser& b){return b.window==p.window;}))
                folded.push_back(p);
            Place();SetTimer(handle,2,250,nullptr);
            try{
                pictureWork.push_back(std::async(std::launch::async,[p]{
                    winrt::init_apartment(winrt::apartment_type::multi_threaded);
                    for(int i=0;i<20 && p.Valid() && !IsIconic(p.window);++i)Sleep(15);
                    if(p.Valid() && IsIconic(p.window) && !PausePicture(p)){
                        Sleep(120);
                        if(p.Valid() && IsIconic(p.window))PausePicture(p);
                    }
                    winrt::uninit_apartment();
                }));
                SetTimer(handle,VideoTimer,35,nullptr);
            }catch(...){}
        }
        pictures.clear();
    }
    void Place(){
        const auto target=Top();
        if(!target.Valid())return;
        MONITORINFO m{};m.cbSize=sizeof(m);
        if(!GetMonitorInfoW(MonitorFromWindow(target.window,MONITOR_DEFAULTTONEAREST),&m))return;
        area=m.rcMonitor;
        int dpi=static_cast<int>(GetDpiForWindow(target.window));
        width=MulDiv(108,dpi,96);height=MulDiv(12,dpi,96);
        auto region=CreateRoundRectRgn(0,0,width+1,height*2+1,height,height);
        if(region && !SetWindowRgn(handle,region,FALSE))DeleteObject(region);
        const LONG x=area.left+LONG(fraction*(area.right-area.left-width));
        SetWindowPos(handle,HWND_TOPMOST,x,area.bottom-height,width,height,SWP_SHOWWINDOW|SWP_NOACTIVATE);
        InvalidateRect(handle,nullptr,FALSE);
    }
    void Refresh(){
        const auto previous=Top().window;
        if(!parked.Valid() || !IsIconic(parked.window))parked={};
        folded.erase(std::remove_if(folded.begin(),folded.end(),[](const Browser& b){
            return !b.Valid() || !IsIconic(b.window) || !Switcher::PictureWindow(b.window);
        }),folded.end());
        if(!Top().window){KillTimer(handle,2);ShowWindow(handle,SW_HIDE);}
        else if(Top().window!=previous || !IsWindowVisible(handle) || IsIconic(handle)){
            ShowWindow(handle,SW_SHOWNOACTIVATE);Place();
        }
    }
    void Restore(){
        const auto target=Top();
        if(folded.empty())parked={};else folded.pop_back();
        Refresh();
        if(Top().window)Place();
        if(!target.Valid())return;
        ShowWindowAsync(target.window,SW_RESTORE);
        SetForegroundWindow(target.window);
    }
    void Park(const Browser& target){
        if(!target.Switched())return;
        if(!IsIconic(target.window) && !ShowWindowAsync(target.window,SW_MINIMIZE))return;
        parked=target;Place();SetTimer(handle,2,250,nullptr);
    }
    void Check(){
        const auto now=GetTickCount64();
        if(now>deadline || !pending.Valid()){pending={};KillTimer(handle,1);return;}
        const auto current=GetForegroundWindow();
        if(!pending.Switched() || (requested && current!=requested && GetAncestor(current,GA_ROOTOWNER)!=requested)){
            settled=0;return;
        }
        if(!settled){settled=now;return;}
        if(now-settled<32)return;
        KillTimer(handle,1);
        const auto target=pending;pending={};
        CollectVideo();
        if(pauseWork.valid()){pending=target;SetTimer(handle,1,40,nullptr);return;}
        // Browser media requests can take hundreds of milliseconds. Never
        // stall the touchpad message pump or delay the next swipe for them.
        try{
            pauseWork=std::async(std::launch::async,[target]{
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                const bool paused=Pause(target);
                winrt::uninit_apartment();
                return paused?target:Browser{};
            });
            SetTimer(handle,VideoTimer,16,nullptr);
        }catch(...){}

    }
    void Frame(unsigned count,float x,float y){
        const auto now=GetTickCount64();
        const bool first=count==3 && (!down.tracking || now-down.last>600);
        if(first)pictures=Browser::Pictures();
        if(down.Frame(count,x,y,now) && !pictures.empty()){
            FoldPictures();Cancel();
            gesture.blocked=true;gesture.rearm=now+600;
            return;
        }
        const bool was=gesture.tracking && now-gesture.last<=Swipe::timeout;
        const bool completed=gesture.Frame(count,x,y,now);
        if(!was && gesture.tracking){
            if(switcher.requestedWindow && Switcher::Front(switcher.requestedWindow))switcher.Confirm();
            switcher.requestedWindow=nullptr;
            KillTimer(handle,FocusTimer);
            custom=Switcher::Enabled();
            startWindow=GetForegroundWindow();
            source=Browser::Capture(custom?Switcher::VisibleSource(startWindow):startWindow);
            prepared=false;
            SetTimer(handle,PreviewTimer,30,nullptr);
        }
        if(gesture.tracking){
            if(custom && gesture.preview)TickGesture();
            return;
        }
        if(!was && !prepared)return;
        KillTimer(handle,PreviewTimer);
        switcher.Hide();
        const bool hasPicture=completed && !pictures.empty();
        if(completed && !custom && source.Valid() && !hasPicture){
            requested=nullptr;pending=source;deadline=now+620;settled=0;SetTimer(handle,1,20,nullptr);
        }else if(completed && custom && startWindow && startWindow==GetForegroundWindow()){
            Prepare(now);
            const auto dest=switcher.Commit(gesture.steps,source.FoldOnSwitch(switcher.visibleFrom));
            if(dest)SetTimer(handle,FocusTimer,16,nullptr);
            if(dest && source.Valid() && !hasPicture){
                requested=dest;
                pending=source;deadline=now+850;settled=0;SetTimer(handle,1,20,nullptr);
            }
        }
        if(hasPicture)FoldPictures();
        source={};prepared=false;startWindow=nullptr;
    }
    void Input(HRAWINPUT raw){
        alignas(RAWINPUT) BYTE buffer[8192];UINT size=sizeof(buffer);
        if(GetRawInputData(raw,RID_INPUT,buffer,&size,sizeof(RAWINPUTHEADER))==UINT(-1))return;
        auto& info=*reinterpret_cast<RAWINPUT*>(buffer);
        if(info.header.dwType!=RIM_TYPEHID || !pad.Load(info.header.hDevice))return;
        auto& hid=info.data.hid;
        if(!hid.dwSizeHid || size<offsetof(RAWINPUT,data.hid.bRawData) ||
            hid.dwCount>(size-offsetof(RAWINPUT,data.hid.bRawData))/hid.dwSizeHid)return;
        for(DWORD i=0;i<hid.dwCount;++i){
            unsigned count;float x,y;
            if(pad.Read(reinterpret_cast<char*>(hid.bRawData+i*hid.dwSizeHid),hid.dwSizeHid,count,x,y))Frame(count,x,y);
        }
    }
    void Paint(){
        PAINTSTRUCT ps{};auto dc=BeginPaint(handle,&ps);
        RECT r{};GetClientRect(handle,&r);
        SetDCBrushColor(dc,RGB(40,44,54));FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        RECT dash{width/3,height*2/5,width*2/3,height*3/5+1};
        SetDCBrushColor(dc,RGB(225,229,236));FillRect(dc,&dash,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        EndPaint(handle,&ps);
    }
    static LRESULT CALLBACK Proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_NCCREATE)SetWindowLongPtrW(w,GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto s=reinterpret_cast<Shelf*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(!s)return DefWindowProcW(w,msg,wp,lp);
        switch(msg){
        case WM_INPUT:
            try{s->Input(reinterpret_cast<HRAWINPUT>(lp));}catch(...){s->Cancel();}
            break;
        case WM_INPUT_DEVICE_CHANGE:
            if(wp==GIDC_REMOVAL && reinterpret_cast<HANDLE>(lp)==s->pad.device){
                s->pad.device=nullptr;s->Cancel();
            }
            break;
        case WM_TIMER:
            if(wp==CornerTimer) {s->corner.Poll();s->taskSwitch.Poll();return 0;}
            if(wp==PreviewTimer){try{s->TickGesture();}catch(...){s->Cancel();}}
            if(wp==FocusTimer && !s->switcher.Verify()){
                auto& pick=s->switcher;
                if(GetTickCount64()-pick.switchedAt<=135 && pick.lastTarget && pick.Front(pick.lastTarget))
                    pick.Reveal();
                else KillTimer(w,FocusTimer);
            }
            if(wp==VideoTimer)s->CollectVideo();
            if(wp==1)s->Check();
            if(wp==2)s->Refresh();
            return 0;
        case WM_DISPLAYCHANGE:s->taskSwitch.Hide();s->Place();return 0;
        case WM_PAINT:s->Paint();return 0;
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_LBUTTONDOWN:{
            RECT r{};GetWindowRect(w,&r);GetCursorPos(&s->start);
            s->offset=s->start.x-r.left;s->moved=false;SetCapture(w);return 0;
        }
        case WM_MOUSEMOVE:if(GetCapture()==w){
            POINT pt{};GetCursorPos(&pt);
            if(std::abs(pt.x-s->start.x)>4 || std::abs(pt.y-s->start.y)>4)s->moved=true;
            if(!s->moved)return 0;
            const LONG limit=std::max(s->area.left,s->area.right-s->width);
            const LONG x=std::clamp(pt.x-s->offset,s->area.left,limit);
            s->fraction=double(x-s->area.left)/std::max(1L,limit-s->area.left);
            SetWindowPos(w,HWND_TOPMOST,x,s->area.bottom-s->height,0,0,SWP_NOSIZE|SWP_NOACTIVATE);
            return 0;
        }break;
        case WM_LBUTTONUP:if(GetCapture()==w){
            ReleaseCapture();POINT pt{};GetCursorPos(&pt);
            if(!s->moved || pt.y<s->start.y-2*s->height)s->Restore();
        }return 0;
        case WM_CLOSE:return 0;
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    bool Create(){
        WNDCLASSW cls{};cls.lpfnWndProc=Proc;cls.hInstance=GetModuleHandleW(nullptr);
        cls.hCursor=LoadCursorW(nullptr,IDC_HAND);cls.lpszClassName=L"LumeVideoShelfEdge";
        if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
        handle=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,cls.lpszClassName,
            L"Lume",WS_POPUP,0,0,1,1,nullptr,nullptr,cls.hInstance,this);
        if(!handle)return false;
        RAWINPUTDEVICE digitizer{13,5,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,handle};
        if(RegisterRawInputDevices(&digitizer,1,sizeof(digitizer)))return true;
        DestroyWindow(handle);handle=nullptr;return false;
    }
    ~Shelf(){
        if(!handle)return;
        RAWINPUTDEVICE remove{13,5,RIDEV_REMOVE,nullptr};
        RegisterRawInputDevices(&remove,1,sizeof(remove));
        DestroyWindow(handle);
    }
};
class Service {
    std::atomic<bool> stop{false};
    std::thread worker;
public:
    Service(){
        try{worker=std::thread([this]{
            try{
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                {
                    Shelf shelf;
                    if(shelf.Create()){
                        shelf.corner.Poll();
                        SetTimer(shelf.handle,Shelf::CornerTimer,32,nullptr);
                        MSG msg{};
                        while(!stop && GetMessageW(&msg,nullptr,0,0)>0)DispatchMessageW(&msg);
                    }
                }
                winrt::uninit_apartment();
            }catch(...){}
        });}catch(...){}
    }
    ~Service(){
        stop=true;
        if(worker.joinable()){
            PostThreadMessageW(GetThreadId(worker.native_handle()),WM_QUIT,0,0);
            worker.join();
        }
    }
};
}
