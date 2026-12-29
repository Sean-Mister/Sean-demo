#pragma once
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <windowsx.h>
#include "platform/windows/dynamic_island/status_badges.h"
#include <functional>
#include <string>
#include <algorithm>
#include <cmath>

namespace lume::platform::windows {
// A fullscreen frame hides the strip immediately. Require two windowed
// samples on exit so a transient activation change does not flash the row.
struct StatusWindowGate {
    bool visible=true;
    unsigned samples=0;
    bool Observe(bool fullscreen){
        if(fullscreen){samples=0;const bool changed=visible;visible=false;return changed;}
        if(visible || ++samples<2)return false;
        samples=0;visible=true;return true;
    }
};
// One nonactivating, per-monitor DPI-aware surface, independent of the
// transient island capsule. Only application attention is represented.
class IslandStatusStrip {
    static constexpr int Height=34, Step=64, Pad=24;
    HWND hwnd=nullptr;
    unsigned dpi=96;
    int hot=-1, pressed=-1;
    StatusNumbers counters{},running{};
    bool english=false, shown=false, preview=false;
    static constexpr UINT_PTR PreviewTimer=1, ScreenTimer=2, MotionTimer=3;
    bool watching=false,rightPress=false;
    StatusWindowGate gate;
    RECT monitorArea{};
    std::vector<float> motion;
    std::vector<int> blur;
    WidgetBitmap input;
    std::string order;
    POINT origin{};
    LONG rightEdge=0;
    LayeredSurface surface;
    WidgetCanvas canvas;
    WidgetBitmap bitmap;
    unsigned Count(char key)const{
        const auto i=StatusKeys.find(key);
        if(i==StatusKeys.npos)return 0;
        if(preview)return StatusNumbers{8,12,100,1,3,7,21}[i];
        return running[i]?counters[i]:0;
    }
    // Allocate the widest badge once so count changes never displace another icon.
    static constexpr int Centre(int i){return Pad+i*Step;}
    int Width()const{
        if(order.empty())return 0;
        const int last=static_cast<int>(order.size())-1;
        return Centre(last)+Pad+BadgeWidth(last);
    }
    int BadgeWidth(int i)const{
        const auto n=Count(order[i]);
        return n>=100?28:n>=10?19:n?11:0;
    }
    RECT Target(int i)const{
        const int x=Centre(i);
        return {MulDiv(x-16,dpi,96),MulDiv(1,dpi,96),
                MulDiv(x+16+BadgeWidth(i),dpi,96),MulDiv(Height-1,dpi,96)};
    }
    int Index(int px,int py)const{
        for(int i=0;i<static_cast<int>(order.size());++i){
            const auto r=Target(i);
            if(PtInRect(&r,{px,py}))return i;
        }
        return -1;
    }
public:
    static void Glyph(WidgetCanvas& c,char key,float x){
        constexpr unsigned ink=0xffffff, cut=0;
        const auto dot=[&](float dx,float dy,float r,unsigned color){
            c.Ellipse({x+dx-r,17+dy-r,2*r,2*r},color);
        };
        const auto line=[&](float a,float b,float d,float e,float weight=1.8f){
            c.Line(x+a,17+b,x+d,17+e,ink,1,weight);
        };
        if(key=='w'){
            const auto color=ink;
            c.Ellipse({x-11,8,16,13},color);
            c.Polygon({x-8,18,x-9,23,x-4,20},color);
            dot(-6,-4,1.1f,cut);dot(0,-4,1.1f,cut);
            c.Ellipse({x-4,13,16,13},cut);
            c.Ellipse({x-3,14,14,11},ink);
            c.Polygon({x+6,24,x+10,26,x+9,22},ink);
            dot(1.5f,1.5f,1,cut);dot(6.5f,1.5f,1,cut);
        } else if(key=='d'){
            for(int i=0;i<6;++i){
                const float a=i*1.04719755f,cs=std::cos(a),sn=std::sin(a);
                auto X=[&](float u,float v){return x+cs*u-sn*v;};
                auto Y=[&](float u,float v){return 17+sn*u+cs*v;};
                const float r=5.7f, offset=4.7f;
                c.AnnularSector(X(0,-offset),Y(0,-offset),r-.8f,r+.8f,270.f+60*i,146.f,ink);
                c.Line(X(-r,-offset),Y(-r,-offset),X(-r,3.3f),Y(-r,3.3f),ink,1,1.6f);
                c.Line(X(-r,3.3f),Y(-r,3.3f),X(.1f,6.65f),Y(.1f,6.65f),ink,1,1.6f);
                c.Line(X(-2.85f,-1.67f),Y(-2.85f,-1.67f),X(-2.85f,5),Y(-2.85f,5),ink,1,1.55f);
            }
        } else if(key=='l'){
            // Lvzhou's sweeping strokes in its native 256-unit grid.
            auto stroke=[&](std::initializer_list<float> nodes){
                auto it=nodes.begin();float ax=*it++,ay=*it++;
                std::vector<float> pts;
                auto plot=[&](float u,float v){pts.push_back(x+(u-128)*.112f);pts.push_back(17+(v-128)*.112f);};
                plot(ax,ay);
                while(it!=nodes.end()){
                    float bx=*it++,by=*it++,cx=*it++,cy=*it++,dx=*it++,dy=*it++;
                    for(int j=1;j<=12;++j){
                        const float t=j/12.f,a=1-t;
                        plot(a*a*a*ax+3*a*a*t*bx+3*a*t*t*cx+t*t*t*dx,
                             a*a*a*ay+3*a*a*t*by+3*a*t*t*cy+t*t*t*dy);
                    }
                    ax=dx;ay=dy;
                }
                c.Polygon(pts,ink);
            };
            stroke({125,151, 53,144,54,75,123,73, 174,71,164,110,194,90, 222,63,161,31,127,34,
                    30,37,9,138,125,151});
            stroke({43,87, 35,158,144,198,177,142, 129,243,2,184,43,87});
            stroke({126,156, 150,104,223,90,221,130, 220,192,154,242,89,214,
                    159,224,190,162,185,145, 180,129,154,137,126,156});

        } else if(key=='g'){
            for(float y:{-7.f,0.f,7.f})c.AnnularSector(x-3.5f,17+y,2.7f,4.3f,180,180,ink);
            c.AnnularSector(x+3.5f,10,2.7f,4.3f,0,180,ink);
            c.AnnularSector(x+3.5f,17,2.7f,4.3f,0,359.99f,ink);
            c.AnnularSector(x-3.5f,24,2.7f,4.3f,90,90,ink);
            line(-3.5f,-10.5f,3.5f,-10.5f,1.6f);
            line(-3.5f,-3.5f,3.5f,-3.5f,1.6f);
            line(-3.5f,3.5f,0,3.5f,1.6f);line(0,-10.5f,0,7,1.6f);
        } else if(key=='e'){
            c.Polygon({x-11,9,x+1,16,x+10,10,x+6,18,x-2,22,x-7,19},ink);
            c.Polygon({x-8,21,x-2,24,x+6,20,x+12,11,x+9,21,x+2,27,x-4,26},ink);
        } else if(key=='x'){
            c.Ellipse({x-11,8,22,17},ink);
            c.Polygon({x-6,22,x-7,27,x,23},ink);
            c.Line(x-7,15,x-1,19,cut,1,2);c.Line(x-1,19,x+10,10,cut,1,2);
        } else if(key=='s'){
            c.AnnularSector(x-2,15,4.9f,7,0,359.99f,ink);
            line(3,3,9,9,2.4f);
        } else if(key=='n'){
            for(float r:{7.f,12.f,17.f}) c.AnnularSector(x,25,r-2.6f,r,318,84,ink);
            dot(0,7,1.8f,ink);
        } else if(key=='v'){
            c.Polygon({x-10,14,x-6,14,x,9,x,25,x-6,20,x-10,20},ink,1,.8f);
            for(float r:{5.f,9.f})c.AnnularSector(x,17,r-1.9f,r,42,96,ink);
        } else if(key=='c'){
            for(int i:{-1,1}){
                c.Rounded({x-9,14.f+4.5f*i,18,6},3,ink);
                dot(5.5f*i,4.5f*i,2,cut);
            }
        } else if(key=='f'){
            c.Rounded({x-10,10,9,6},1.8f,ink);c.Rounded({x-10,12,20,13},2.2f,ink);
            c.Line(x-10,14,x+10,14,cut,.6f,1.2f);
        } else if(key=='q'){
            c.Ellipse({x-7,7,14,18},ink);
            for(int i:{-1,1}){dot(i*2.3f,-4,1,cut);dot(i*7.f,2,2,ink);dot(i*4.f,8,2.3f,ink);}
            c.Line(x-6,17,x+6,17,cut,1,1.3f);
        } else if(key=='b'){
            line(-6,-6,5,5);line(5,5,-1,10);line(-1,10,-1,-10);
            line(-1,-10,5,-5);line(5,-5,-6,6);
        }
    }
private:
    void FinishInk(){
        // White and red ink both have red=255. Black cutouts are a zero-alpha
        // mask so the actual wallpaper shows through the eyes and toggles.
        const int width=static_cast<int>(bitmap.width),height=static_cast<int>(bitmap.height);
        const int radius=std::max(1,MulDiv(1,dpi,96));
        const int offset=std::max(1,MulDiv(1,dpi,144));
        const int norm=(radius+1)*(radius+1);
        auto& pixels=bitmap.pixels;
        blur.resize(pixels.size());
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            int sum=0;
            for(int k=-radius;k<=radius;++k)if(x+k>=0 && x+k<width)
                sum+=int((pixels[y*width+x+k]>>16)&255)*(radius+1-std::abs(k));
            blur[y*width+x]=sum/norm;
        }
        for(int y=0;y<height;++y)for(int x=0;x<width;++x){
            int sum=0;
            for(int k=-radius;k<=radius;++k){
                const int row=y+k-offset;
                if(row>=0 && row<height)sum+=blur[row*width+x]*(radius+1-std::abs(k));
            }
            auto& pixel=pixels[y*width+x];
            const unsigned alpha=(pixel>>16)&255;
            const unsigned shadow=static_cast<unsigned>(sum/norm)*3/5;
            pixel=(pixel&0xffffffu)|((alpha+(255-alpha)*shadow/255)<<24);
        }
    }
    bool Paint(){
        if(!hwnd || order.empty() || !canvas.Begin(static_cast<float>(Width()),Height,dpi))return false;
        origin.x=rightEdge-MulDiv(Width(),dpi,96);
        for(int i=0;i<static_cast<int>(order.size());++i){
            const float x=float(Centre(i));
            const auto n=Count(order[i]);
            const float scale=1.f+motion[i]*.09f;
            canvas.Scale(scale);
            canvas.Offset(x/scale-x,(17.f-motion[i])/scale-17.f);
            Glyph(canvas,order[i],x);
            if(n){
                canvas.Ellipse({x+5,2,9,9},0);
                canvas.Ellipse({x+6,3,7,7},0xff394e);
            }
            canvas.Scale(1);canvas.Offset(0,0);
            if(n)canvas.Text(BadgeText(n),{x+14,0,float(BadgeWidth(i)),Height},13,0xffffff,1,true,WidgetTextAlign::Center);
        }
        if(!canvas.Finish(bitmap))return false;
        // Composite inactive logos at reduced opacity without adding a plate.
        for(int i=0;i<static_cast<int>(order.size());++i){
            const auto k=StatusKeys.find(order[i]);
            if(k==StatusKeys.npos || running[k] || preview)continue;
            const auto r=Target(i);
            const unsigned opacity=hot==i?190u:106u;
            for(LONG y=r.top;y<r.bottom;++y)for(LONG x=r.left;x<r.right;++x){
                auto& px=bitmap.pixels[y*bitmap.width+x];
                const auto light=((px>>16)&255u)*opacity/255u;
                px=light*0x01010101u;
            }
        }
        FinishInk();
        // Layered windows pass zero-alpha pixels directly to Explorer. Only
        // bridge holes inside the small target on the input surface, never gaps.
        input=bitmap;
        for(int i=0;i<static_cast<int>(order.size());++i){
            const auto r=Target(i);
            for(LONG y=r.top;y<r.bottom;++y)for(LONG x=r.left;x<r.right;++x){
                auto& px=input.pixels[y*input.width+x];
                if(!px)px=0x01000000;
            }
        }
        return surface.Present(hwnd,input,&origin);
    }
    void Animate(){
        bool moving=false;
        for(int i=0;i<static_cast<int>(motion.size());++i){
            const float goal=i!=hot?0.f:pressed<0?1.f:pressed==i?-1.f:0.f;
            const float delta=goal-motion[i];
            motion[i]+=std::clamp(delta,-.45f,.45f);
            if(std::abs(delta)>.45f)moving=true;
        }
        if(moving)SetTimer(hwnd,MotionTimer,16,nullptr);else KillTimer(hwnd,MotionTimer);
        Paint();
    }
    void Hover(int index){
        if(index==hot)return;
        if(index>=0){
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
        }
        hot=index;Animate();
    }
    void CancelInput(){
        hot=pressed=-1;motion.assign(order.size(),0.f);
        if(hwnd){
            KillTimer(hwnd,MotionTimer);
            if(GetCapture()==hwnd)ReleaseCapture();
        }
    }
    void Menu(int index){
        const HMENU menu=CreatePopupMenu();
        if(!menu)return;
        const auto add=[&](unsigned id,const wchar_t* zh,const wchar_t* en,bool enabled=true){
            AppendMenuW(menu,MF_STRING|(enabled?MF_ENABLED:MF_GRAYED),id,english?en:zh);
        };
        add(1,L"编辑顶部图标…",L"Edit status icons…");
        if(index>=0){
            add(2,L"向左移",L"Move left",index>0);
            add(3,L"向右移",L"Move right",index+1<static_cast<int>(order.size()));
            add(4,L"移除此图标",L"Remove icon",order.size()>1);
        }
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        if(std::any_of(order.begin(),order.end(),[this](char k){return Count(k)>0;}) && !preview)add(5,L"清除提醒",L"Clear alerts");
        else add(7,L"预览消息数字（5 秒）",L"Preview badges (5 s)");
        add(6,L"隐藏顶部图标栏",L"Hide status icons");
        POINT pt{};GetCursorPos(&pt);
        const auto before=order;
        SetForegroundWindow(hwnd);
        const int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,
                                    pt.x,pt.y,0,hwnd,nullptr);
        DestroyMenu(menu);
        if(!hwnd || order!=before || !shown)return;
        if(id==7)preview=SetTimer(hwnd,PreviewTimer,5000,nullptr)!=0;
        hot=-1;Paint();
        if(id==1 || id==5){if(invoke)invoke(id==1?'!':'-',{});return;}
        auto next=order;
        if(id==2 && index>0)std::swap(next[index],next[index-1]);
        if(id==3 && index>=0 && index+1<static_cast<int>(next.size()))std::swap(next[index],next[index+1]);
        if(id==4 && index>=0 && next.size()>1)next.erase(index,1);
        if(id==6)next.insert(next.begin(),'-');
        if(next!=order && save)save(next);
    }
    static LRESULT CALLBACK Proc(HWND h,UINT m,WPARAM w,LPARAM l){
        if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams));
        auto self=reinterpret_cast<IslandStatusStrip*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(!self)return DefWindowProcW(h,m,w,l);
        const auto index=[&]{return self->Index(GET_X_LPARAM(l),GET_Y_LPARAM(l));};
        switch(m){
        case WM_NCHITTEST:{
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            ScreenToClient(h,&pt);
            return self->Index(pt.x,pt.y)<0?HTTRANSPARENT:HTCLIENT;
        }
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_ERASEBKGND:return 1;
        case WM_MOUSEMOVE:self->Hover(index());return 0;
        case WM_MOUSELEAVE:self->Hover(-1);return 0;
        case WM_LBUTTONDOWN:case WM_RBUTTONDOWN:{
            const auto i=index();
            if(i<0 || self->pressed>=0)return 0;
            self->rightPress=m==WM_RBUTTONDOWN;
            self->pressed=i;SetCapture(h);
            if(self->hot==i)self->Animate();else self->Hover(i);
            return 0;
        }
        case WM_CANCELMODE:case WM_CAPTURECHANGED:
            if(self->pressed>=0){self->CancelInput();self->Paint();}
            return 0;
        case WM_LBUTTONUP:case WM_RBUTTONUP:{
            if(self->pressed<0 || self->rightPress!=(m==WM_RBUTTONUP))return 0;
            const int i=index(),down=self->pressed;
            self->pressed=-1;
            if(GetCapture()==h)ReleaseCapture();
            self->hot=-1;self->Animate();
            if(i<0 || i!=down || !self->shown)return 0;
            if(m==WM_RBUTTONUP){self->Menu(i);return 0;}
            if(self->invoke){
                RECT anchor=self->Target(i);
                OffsetRect(&anchor,self->origin.x,self->origin.y);
                self->invoke(self->order[i],anchor);
            }
            return 0;
        }
        case WM_TIMER:
            if(w==ScreenTimer)self->ObserveScreen();
            if(w==MotionTimer && self->shown)self->Animate();
            if(w==PreviewTimer){KillTimer(h,PreviewTimer);self->preview=false;self->Paint();}
            return 0;
        case WM_CLOSE:return 0;
        case WM_NCDESTROY:SetWindowLongPtrW(h,GWLP_USERDATA,0);self->hwnd=nullptr;self->shown=false;break;
        }
        return DefWindowProcW(h,m,w,l);
    }
public:
    std::function<void()> refresh;
    std::function<void(char,RECT)> invoke;
    std::function<void(const std::string&)> save;
    const WidgetBitmap& ContentSnapshot() const {return bitmap;}
    HWND Handle() const {return hwnd;}
    ~IslandStatusStrip(){Stop();}
    void Stop(){
        gate={};watching=false;preview=false;CancelInput();
        if(hwnd)DestroyWindow(hwnd);
        hwnd=nullptr;shown=false;hot=pressed=-1;surface.Release();
    }
    void ObserveScreen(){
        const auto fg=GetForegroundWindow();
        if(!fg || IsIconic(fg) || !IsWindowVisible(fg))return;
        if(!gate.Observe(window_layer::StatusCovered(monitorArea,window_layer::ReadContext())))return;
        if(!gate.visible)Hide();
        else if(refresh)refresh();
    }
    bool WatchWindowed(HINSTANCE instance,RECT area,bool fullscreen){
        if(!Ensure(instance,area))return false;
        monitorArea=area;
        if(!watching)watching=SetTimer(hwnd,ScreenTimer,95,nullptr)!=0;
        if(fullscreen || !watching){
            gate.Observe(fullscreen);
            if(!gate.visible)Hide();
        }
        return gate.visible;
    }
    void Hide(){
        if(shown && hwnd){
            if(preview){KillTimer(hwnd,PreviewTimer);preview=false;}
            CancelInput();ShowWindow(hwnd,SW_HIDE);shown=false;
        }
    }
    bool Ensure(HINSTANCE instance,RECT area){
        if(!hwnd){
            WNDCLASSW cls{};cls.hInstance=instance;cls.lpfnWndProc=Proc;
            cls.lpszClassName=L"LumeCustomStatusStrip";cls.hCursor=LoadCursorW(nullptr,IDC_HAND);
            if(!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
            hwnd=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE|WS_EX_TOPMOST,
                cls.lpszClassName,L"Lume Status",WS_POPUP,area.right-10,area.top+2,1,1,
                nullptr,nullptr,instance,this);
            if(!hwnd)return false;
        }
        return true;
    }
    void Update(HINSTANCE instance,RECT area,const std::string& keys,StatusNumbers active,bool en,StatusNumbers started){
        if(keys.empty() || keys.front()=='-' || window_layer::StatusCovered(area,window_layer::ReadContext())){Hide();return;}
        if(!Ensure(instance,area))return;
        const auto nextDpi=std::max(96u,GetDpiForWindow(hwnd));
        const float scale=nextDpi/96.f;
        // The last visible item owns the right margin, including any count.
        const LONG right=area.right;
        const LONG top=area.top+static_cast<LONG>(4*scale);
        english=en;
        if(shown && IsWindowVisible(hwnd) && right==rightEdge && top==origin.y && dpi==nextDpi && order==keys && counters==active && running==started)return;
        if(preview && (active!=counters || order!=keys)){KillTimer(hwnd,PreviewTimer);preview=false;}
        if(order!=keys || top!=origin.y || right!=rightEdge || dpi!=nextDpi){
            CancelInput();motion.assign(keys.size(),0.f);
        }
        rightEdge=right;origin.y=top;dpi=nextDpi;order=keys;counters=active;running=started;
        const bool show=!shown || !IsWindowVisible(hwnd);
        if(Paint() && show){
            SetWindowPos(hwnd,HWND_TOPMOST,origin.x,origin.y,0,0,SWP_NOSIZE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
            shown=true;
        }
    }
};
} // namespace lume::platform::windows
