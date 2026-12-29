#pragma once
#include "platform/windows/widget_ui/layered_surface.h"
#include <dwmapi.h>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::video_shelf {
// Windows can change focus during a three-finger Show Desktop gesture.
// Track downward motion independently from the focus-bound app picker.
struct DownSwipe {
    bool tracking=false,blocked=false;
    float x=0,y=0;
    ULONGLONG last=0;
    bool Frame(unsigned count,float px,float py,ULONGLONG now){
        if(now-last>600 || count<3)*this={};
        last=now;
        if(count>3)blocked=true;
        if(count!=3 || blocked)return false;
        if(!tracking){tracking=true;x=px;y=py;return false;}
        const float dx=std::abs(px-x),dy=py-y;
        if(dy<-.065f || dx>.09f)blocked=true;
        if(blocked || dy<.09f || dy<1.8f*dx)return false;
        blocked=true;return true;
    }
};

struct Swipe {
    // X and Y are fractions of touchpad width and height. Sample the final
    // position before a finger lifts, never the centroid of the two left over.
    static constexpr ULONGLONG previewDelay=260, timeout=1800;
    bool tracking=false,blocked=false,preview=false;
    float firstX=0,firstY=0,x=0,y=0;
    ULONGLONG last=0,start=0,rearm=0;
    static constexpr float threshold=.020f;
    int steps=0;
    bool Frame(unsigned fingers,float px,float py,ULONGLONG now){
        if(now-last>timeout)*this={};
        last=now;
        if(fingers>=4){blocked=true;tracking=false;rearm=now+170;return false;}
        if(fingers<3){
            const bool commit=tracking && steps!=0 && !blocked;
            // Some touchpads only send a one- or two-contact lift report.
            // Debounce the lift without waiting for a zero-contact packet.
            if(tracking){blocked=true;rearm=now+(commit?65:32);}
            if(!fingers){blocked=false;rearm=0;}
            tracking=false;return commit;
        }
        if(blocked && now<rearm)return false;
        blocked=false;
        if(!tracking){
            start=now;firstX=px;firstY=py;tracking=true;
            preview=false;steps=0;
        }
        x=px;y=py;
        if(std::abs(y-firstY)>.11f && std::abs(y-firstY)>2.1f*std::abs(x-firstX)){
            blocked=true;tracking=false;rearm=now+170;steps=0;return false;
        }
        Update(now);
        return false;
    }
    void PreviewRendered(ULONGLONG began,ULONGLONG ended){
        // A cold picker can block the input thread while the lift report
        // waits in its queue. Exclude only the time spent drawing that picker.
        if(tracking && preview && last<=began && ended>began)last+=ended-began;
    }
    void Update(ULONGLONG now){
        if(!tracking)return;
        const float delta=x-firstX, dx=std::abs(delta),dy=std::abs(y-firstY);
        // The pad is wider than tall. Ignore jitter after crossing the
        // threshold while allowing a deliberate return to the start to cancel.
        const bool continuing=steps!=0 && (delta<0)==(steps>0);
        const float required=continuing?.012f:threshold;
        if(dx<required || dx<=dy*(continuing?.62f:.76f)){steps=0;return;}
        if(now-start>=previewDelay)preview=true;
        const int sign=delta<0?1:-1;
        if(!preview){steps=sign;return;}
        // Keep the same selection across small reversals near a boundary.
        const int amount=1+static_cast<int>(std::max(0.f,dx-.041f)/.092f);
        if(sign*steps>0 && amount<sign*steps && dx>.041f+.092f*amount-.012f)return;
        steps=sign*amount;
    }
};

struct SwitchItem {
    HWND window=nullptr;
    DWORD pid=0;
    std::wstring name;
    std::shared_ptr<const WidgetBitmap> icon;
    bool loaded=false;
    bool Valid()const{
        DWORD id=0;
        return window && GetWindowThreadProcessId(window,&id) && pid==id && IsWindowVisible(window);
    }
    void Load(){
        if(loaded)return;
        loaded=true;
        wchar_t path[2048]{};DWORD len=2048;
        const auto process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(process){
            if(QueryFullProcessImageNameW(process,0,path,&len)){
                const wchar_t* slash=wcsrchr(path,L'\\');
                name=slash?slash+1:path;
                const auto dot=name.rfind(L'.');if(dot!=name.npos)name.resize(dot);
                if(!_wcsicmp(name.c_str(),L"explorer"))name=L"文件资源管理器";
                else if(!_wcsicmp(name.c_str(),L"chrome"))name=L"Chrome";
                else if(!_wcsicmp(name.c_str(),L"msedge"))name=L"Edge";
                else if(!_wcsicmp(name.c_str(),L"weixin") || !_wcsicmp(name.c_str(),L"wechat"))name=L"微信";
                else if(!_wcsicmp(name.c_str(),L"lvzhou3.0"))name=L"绿舟";
                else if(!_wcsicmp(name.c_str(),L"chatgpt") && wcsstr(path,L"OpenAI.Codex_"))name=L"Codex";
                else if(!_wcsicmp(name.c_str(),L"systemsettings") || !_wcsicmp(name.c_str(),L"applicationframehost"))name=L"设置";
                else if(!_wcsicmp(name.c_str(),L"lumeshell"))name=L"Lume";
            }
            CloseHandle(process);
        }
        if(name.empty())name=L"应用";
        DWORD_PTR result=0;
        SendMessageTimeoutW(window,WM_GETICON,ICON_BIG,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,12,&result);
        auto h=reinterpret_cast<HICON>(result?result:GetClassLongPtrW(window,GCLP_HICON));
        if(!h)h=reinterpret_cast<HICON>(GetClassLongPtrW(window,GCLP_HICONSM));
        if(!h)return;
        constexpr int size=48;
        BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=size;info.bmiHeader.biHeight=-size;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        void* bits=nullptr;
        auto image=std::make_shared<WidgetBitmap>();
        image->width=image->height=size;image->pixels.resize(size*size);
        HDC dc=CreateCompatibleDC(nullptr);if(!dc)return;
        auto dib=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        if(dib && bits){
            auto prev=SelectObject(dc,dib);
            std::memset(bits,0,size*size*4);
            if(DrawIconEx(dc,0,0,h,size,size,0,nullptr,DI_NORMAL)){
                GdiFlush();std::memcpy(image->pixels.data(),bits,size*size*4);
                if(std::any_of(image->pixels.begin(),image->pixels.end(),[](auto p){return p>>24;}))icon=image;
            }
            SelectObject(dc,prev);
        }
        if(dib)DeleteObject(dib);
        DeleteDC(dc);
    }
};

struct Switcher {
    HWND panel=nullptr,from=nullptr,visibleFrom=nullptr,lastTarget=nullptr;
    ULONGLONG switchedAt=0;
    std::vector<SwitchItem> items;
    int home=0,index=-1;
    LayeredSurface surface;
    WidgetCanvas canvas;
    WidgetBitmap bitmap;
    // Only own horizontal gestures when their Windows actions are both
    // explicitly unassigned. Restoring the system preset takes effect live.
    static bool Enabled(){
        constexpr auto path=L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad";
        const auto read=[&](LPCWSTR key){
            DWORD value=0,size=sizeof(value);
            return RegGetValueW(HKEY_CURRENT_USER,path,key,RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS
                ?value:MAXDWORD;
        };
        return read(L"ThreeFingerSlideEnabled")==65535 && !read(L"ThreeFingerLeft") && !read(L"ThreeFingerRight");
    }
    static bool OnDisplay(HWND w){
        RECT r{};
        if(!GetWindowRect(w,&r) || IsRectEmpty(&r))return false;
        MONITORINFO m{};m.cbSize=sizeof(m);RECT visible{};
        const auto mon=MonitorFromRect(&r,MONITOR_DEFAULTTONULL);
        return mon && GetMonitorInfoW(mon,&m) && IntersectRect(&visible,&r,&m.rcMonitor) &&
            visible.right-visible.left>=48 && visible.bottom-visible.top>=32;
    }
    static bool BrowserProcess(DWORD pid,bool& edge){
        HANDLE p=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if(!p)return false;
        wchar_t path[2048];DWORD len=2048;
        const bool ok=QueryFullProcessImageNameW(p,0,path,&len)!=0;
        CloseHandle(p);
        if(!ok)return false;
        const auto slash=wcsrchr(path,L'\\');
        if(!slash)return false;
        edge=!_wcsicmp(slash+1,L"msedge.exe");
        if(!edge && _wcsicmp(slash+1,L"chrome.exe"))return false;
        return true;
    }
    static bool PictureWindow(HWND w){
        // Native Chromium PiP is a topmost frameless app window. Never
        // select it as the next app or treat a regular pinned tab as PiP.
        if(!(GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_TOPMOST) ||
            (GetWindowLongPtrW(w,GWL_STYLE)&(WS_MINIMIZEBOX|WS_MAXIMIZEBOX)))return false;
        wchar_t cls[64]{},title[96]{};
        if(!GetClassNameW(w,cls,64) || wcscmp(cls,L"Chrome_WidgetWin_1") ||
           !GetWindowTextW(w,title,96))return false;
        for(auto name:{L"画中画",L"畫中畫",L"子母畫面",L"Picture-in-Picture",L"Picture in Picture"})
            if(!_wcsicmp(title,name))return true;
        // Document PiP uses the page title. Require the browser's specific
        // resizable, unowned, topmost frame without normal window controls.
        constexpr LONG_PTR frame=WS_CAPTION|WS_THICKFRAME|WS_SYSMENU;
        constexpr LONG_PTR edges=WS_EX_WINDOWEDGE|WS_EX_NOREDIRECTIONBITMAP;
        const auto style=GetWindowLongPtrW(w,GWL_STYLE);
        const auto ex=GetWindowLongPtrW(w,GWL_EXSTYLE);
        if((style&frame)!=frame || (style&(WS_POPUP|WS_CHILD)) || (ex&edges)!=edges ||
           (ex&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_DLGMODALFRAME)) || GetWindow(w,GW_OWNER))return false;
        DWORD pid=0;bool edge=false;
        return GetWindowThreadProcessId(w,&pid) && BrowserProcess(pid,edge);
    }
    static bool Eligible(HWND w){
        if(!IsWindowVisible(w) || !GetWindowTextLengthW(w) || PictureWindow(w))return false;
        // Chromium also exposes non-iconic helper windows at (-32000,-32000).
        // An actual minimized window is still a valid restore target.
        if(!IsIconic(w) && !OnDisplay(w))return false;
        const LONG_PTR style=GetWindowLongPtrW(w,GWL_EXSTYLE);
        if((style&(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW)) || (GetWindow(w,GW_OWNER) && !(style&WS_EX_APPWINDOW)))return false;
        DWORD hidden=0;
        if(SUCCEEDED(DwmGetWindowAttribute(w,DWMWA_CLOAKED,&hidden,sizeof(hidden))) && hidden)return false;
        wchar_t cls[96]{};GetClassNameW(w,cls,96);
        if(!wcsncmp(cls,L"Lume",4) && wcscmp(cls,L"LumeOriginalPageWindow") && wcscmp(cls,L"LumeNotesWindow"))return false;
        for(auto name:{L"WorkerW",L"Progman",L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd",
                       L"MultitaskingViewFrame",L"XamlExplorerHostIslandWindow",L"Windows.UI.Core.CoreWindow",
                       L"TaskSwitcherWnd",L"#32768",L"tooltips_class32",L"ApplicationManager_DesktopShellWindow"})
            if(!wcscmp(cls,name))return false;
        return true;
    }
    int Find(HWND w)const{
        for(int i=0;i<static_cast<int>(items.size());++i)if(items[i].window==w && items[i].Valid())return i;
        return -1;
    }
    // Preserve ordering during a series of swipes so another left swipe
    // advances instead of immediately bringing the previous window back.
    void Begin(HWND current,HWND parked,ULONGLONG now){
        from=current;visibleFrom=VisibleSource(current);index=-1;
        if(current==visibleFrom && current==lastTarget && now-switchedAt<4500){
            items.erase(std::remove_if(items.begin(),items.end(),[&](const auto& item){
                return item.window==parked || !item.Valid() || !Eligible(item.window);
            }),items.end());
            home=Find(current);
            if(home>=0 && items.size()>1)return;
        }
        items.clear();
        struct Collector {std::vector<SwitchItem>* list;HWND parked;};
        Collector state{&items,parked};
        EnumWindows([](HWND w,LPARAM param)->BOOL{
            auto& c=*reinterpret_cast<Collector*>(param);
            if(w==c.parked || !Eligible(w))return TRUE;
            DWORD pid=0;GetWindowThreadProcessId(w,&pid);
            if(pid)c.list->push_back({w,pid,{},{},false});
            return c.list->size()<64;
        },reinterpret_cast<LPARAM>(&state));
        home=Find(GetAncestor(visibleFrom,GA_ROOTOWNER));
        if(home<0)home=Find(visibleFrom);
    }
    int Destination(int steps)const{
        const int n=static_cast<int>(items.size());
        if(!steps || n<1 || (n==1 && home>=0))return home;
        const int offset=std::clamp(steps,-n+(home>=0),n-(home>=0));
        const int base=home>=0?home:(steps>0?-1:0);
        return (base+offset+n)%n;
    }
    static LRESULT CALLBACK Proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        if(msg==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
        if(msg==WM_NCHITTEST)return HTTRANSPARENT;
        if(msg==WM_CLOSE)return 0;
        return DefWindowProcW(w,msg,wp,lp);
    }
    void Hide(){if(panel && IsWindowVisible(panel))ShowWindow(panel,SW_HIDE);index=-1;}
    ~Switcher(){if(panel)DestroyWindow(panel);}
    void Preview(int steps){
        const int selected=Destination(steps);
        const int n=static_cast<int>(items.size());
        if(n<=1 || selected<0){Hide();return;}
        if(selected==index)return;
        MONITORINFO info{};info.cbSize=sizeof(info);
        if(!GetMonitorInfoW(MonitorFromWindow(from,MONITOR_DEFAULTTOPRIMARY),&info))return;
        const RECT area=info.rcWork;
        if(!panel){
            WNDCLASSW cls{};cls.hInstance=GetModuleHandleW(nullptr);
            cls.lpszClassName=L"LumeGestureChoices";cls.lpfnWndProc=Proc;
            if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return;
            panel=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_TOPMOST,
                cls.lpszClassName,L"Lume",WS_POPUP,area.left+1,area.top+1,1,1,nullptr,nullptr,cls.hInstance,nullptr);
            if(!panel)return;
        }
        const UINT dpi=std::max(96u,GetDpiForWindow(panel));
        const int count=std::min(n,std::clamp(MulDiv(area.right-area.left,96,dpi)/114,2,5));
        const int width=24+104*count,height=145;
        if(!canvas.Begin(float(width),float(height),dpi))return;
        canvas.Rounded({0,0,float(width),height},23,0xb8c5df,.48f);
        canvas.Rounded({1,1,float(width-2),height-2},22,0x171a22,.98f);
        const int left=std::clamp(n-1-selected-count/2,0,n-count);
        for(int slot=0;slot<count;++slot){
            const int j=n-1-left-slot;
            auto& app=items[j];app.Load();
            const float x=64.f+104*slot;
            if(j==selected){
                canvas.Rounded({x-49,11,98,94},15,0xb9d4ff,.94f);
                canvas.Rounded({x-47.5f,12.5f,95,91},14,0x374e75);
            }
            const float r=j==selected?23.f:19.f;
            if(!app.icon || !canvas.ImageBitmap(app.icon,{x-r,46-r,2*r,2*r})){
                canvas.Rounded({x-r,46-r,2*r,2*r},10,0x798ba9);
                canvas.Text(app.name.substr(0,1),{x-r,46-r,2*r,2*r},19,0xffffff,1,true,WidgetTextAlign::Center);
            }
            auto label=app.name;
            int num=0,total=0;
            for(int k=0;k<n;++k)if(items[k].pid==app.pid){++total;if(k<=j)++num;}
            if(total>1)label+=L" "+std::to_wstring(num);
            if(canvas.MeasureText(label,12,true)>90){
                while(label.size()>1 && canvas.MeasureText(label,12,true)>75)label.pop_back();
                label+=L"…";
            }
            canvas.Text(label,{x-46,73,92,22},12,0xffffff,j==selected?1.f:.82f,true,WidgetTextAlign::Center);
        }
        canvas.Text(selected==home?L"松手取消切换":L"左右滑动选择 · 松手切换",
            {10,111,float(width-20),24},12,0xe2eafa,.86f,false,WidgetTextAlign::Center);
        if(!canvas.Finish(bitmap))return;
        POINT p{(area.left+area.right-LONG(bitmap.width))/2,(area.top+area.bottom-LONG(bitmap.height))/2};
        if(!surface.Present(panel,bitmap,&p))return;
        SetWindowPos(panel,HWND_TOPMOST,p.x,p.y,0,0,SWP_NOACTIVATE|SWP_NOSIZE|SWP_SHOWWINDOW);
        index=selected;
    }
    HWND requestedWindow=nullptr;
    DWORD requestedPid=0;
    DWORD chromeToMinimize=0;
    ULONGLONG requestedAt=0;
    int attempts=0;
    static bool Front(HWND w){
        const HWND active=GetForegroundWindow();
        return w && active && !IsIconic(w) && OnDisplay(w) &&
            (active==w || GetAncestor(active,GA_ROOTOWNER)==w);
    }
    // A fullscreen always-on-top source can retain the whole display even
    // when the target really has keyboard focus. Minimize only that source,
    // leaving its pin setting, other monitors and floating utilities alone.
    static bool CoversTarget(HWND previous,HWND target){
        if(!previous || !target || previous==target || IsIconic(previous) ||
           !IsWindowVisible(previous) || !Eligible(previous) ||
           !(GetWindowLongPtrW(previous,GWL_EXSTYLE)&WS_EX_TOPMOST) ||
           GetAncestor(target,GA_ROOTOWNER)==previous)return false;
        MONITORINFO m{};m.cbSize=sizeof(m);RECT r{};
        const auto display=MonitorFromWindow(target,MONITOR_DEFAULTTONULL);
        if(!display || display!=MonitorFromWindow(previous,MONITOR_DEFAULTTONULL) ||
           !GetMonitorInfoW(display,&m) || !GetWindowRect(previous,&r))return false;
        InflateRect(&r,2,2);
        if(r.left>m.rcWork.left || r.right<m.rcWork.right || r.top>m.rcWork.top || r.bottom<m.rcWork.bottom)return false;
        HWND above=target;
        for(int i=0;i<256 && (above=GetWindow(above,GW_HWNDPREV))!=nullptr;++i)
            if(above==previous)return true;
        return false;
    }
    static HWND VisibleSource(HWND current){
        // Keyboard focus can already be behind a pinned fullscreen app.
        // Only consider the topmost fully covering app on this monitor.
        if(!current || !IsWindowVisible(current))return current;
        for(HWND w=GetTopWindow(nullptr);w && w!=current;w=GetWindow(w,GW_HWNDNEXT)){
            if(!(GetWindowLongPtrW(w,GWL_EXSTYLE)&WS_EX_TOPMOST))break;
            if(CoversTarget(w,current))return w;
        }
        return current;
    }
    // Chrome normally drops behind the new app without minimizing, so a
    // smaller destination still exposes the page. Follow the same native
    // transition as the pinned source and preserve the restore placement.
    static bool ShouldFoldChrome(HWND source,HWND target,DWORD chromePid){
        DWORD pid=0;
        if(!chromePid || !source || !target || source==target || IsIconic(source) ||
           !GetWindowThreadProcessId(source,&pid) || pid!=chromePid || !IsWindowVisible(source) ||
           GetAncestor(target,GA_ROOTOWNER)==GetAncestor(source,GA_ROOTOWNER))return false;
        const auto mon=MonitorFromWindow(source,MONITOR_DEFAULTTONULL);
        return mon && mon==MonitorFromWindow(target,MONITOR_DEFAULTTONULL);
    }
    void Reveal(){
        if(!Front(lastTarget))return;
        if((ShouldFoldChrome(visibleFrom,lastTarget,chromeToMinimize) ||
            CoversTarget(visibleFrom,lastTarget)) && Front(lastTarget)){
            if(ShowWindowAsync(visibleFrom,SW_SHOWMINNOACTIVE))chromeToMinimize=0;
        }
    }
    void Confirm(){
        lastTarget=requestedWindow;switchedAt=GetTickCount64();
        Reveal();
        requestedWindow=nullptr;
    }
    bool Verify(){
        const HWND w=requestedWindow;
        DWORD pid=0;
        if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=requestedPid || !IsWindowVisible(w)){
            requestedWindow=nullptr;return false;
        }
        if(Front(w)){Confirm();return false;}
        const auto elapsed=GetTickCount64()-requestedAt;
        HWND current=GetForegroundWindow();
        if(elapsed>275 || (current && current!=from && current!=w)){
            requestedWindow=nullptr;return false;
        }
        if(!current || attempts>=3 || elapsed<static_cast<ULONGLONG>(22+attempts*62))return true;
        ++attempts;
        if(IsHungAppWindow(w) || IsHungAppWindow(current))return true;
        if(IsIconic(w)){ShowWindowAsync(w,SW_RESTORE);return true;}
        // A background gesture thread can lose the foreground handoff
        // between two other processes. Share both input queues only for
        // this explicit switch, then release them before pumping messages.
        const DWORD self=GetCurrentThreadId();
        const DWORD fg=GetWindowThreadProcessId(current,nullptr),target=GetWindowThreadProcessId(w,nullptr);
        const bool a=fg && fg!=self && AttachThreadInput(self,fg,TRUE);
        const bool b=target && target!=fg && target!=self && AttachThreadInput(self,target,TRUE);
        if(GetForegroundWindow()==current){
            BringWindowToTop(w);
            SetForegroundWindow(w);
            if(GetForegroundWindow()==w)SetActiveWindow(w);
        }
        if(b)AttachThreadInput(self,target,FALSE);
        if(a)AttachThreadInput(self,fg,FALSE);
        if(Front(w)){Confirm();return false;}
        return true;
    }
    HWND Commit(int steps,DWORD chromePid=0){
        Hide();
        const int selected=Destination(steps);
        if(!steps || selected<0 || selected==home || from!=GetForegroundWindow())return nullptr;
        auto& app=items[selected];
        if(!app.Valid() || !Eligible(app.window))return nullptr;
        HWND w=app.window;
        auto popup=GetLastActivePopup(w);
        if(popup && popup!=w && IsWindowVisible(popup) && IsWindowEnabled(popup) &&
           !IsIconic(popup) && OnDisplay(popup) && !IsWindowEnabled(w))w=popup;
        chromeToMinimize=chromePid;
        requestedWindow=w;requestedAt=GetTickCount64();attempts=0;
        GetWindowThreadProcessId(w,&requestedPid);
        if(IsIconic(app.window))ShowWindowAsync(app.window,SW_RESTORE);
        SetForegroundWindow(w);
        if(Front(w))Confirm();
        return w;
    }
};
}
