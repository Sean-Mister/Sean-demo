#pragma once
#include <windows.h>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_map>

namespace lume::platform::windows {
// Out-of-context hooks execute on the receiver's message-pump thread. The
// helper is deliberately not a launch target or an active chat window.
class LvzhouPopupWatch final {
public:
    enum class Match { None, WidgetOnly, Generic, Card };
    using Handler = std::function<bool(HWND, Match)>;
    LvzhouPopupWatch() = default;
    LvzhouPopupWatch(const LvzhouPopupWatch&) = delete;
    LvzhouPopupWatch& operator=(const LvzhouPopupWatch&) = delete;
    ~LvzhouPopupWatch() { Stop(); }

    static bool MatchesProcess(DWORD pid, const std::wstring& expected) {
        if (!pid || expected.empty()) return false;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return false;
        wchar_t path[2048]{};
        DWORD size = 2048;
        const bool match = QueryFullProcessImageNameW(process, 0, path, &size) &&
                           _wcsicmp(path, expected.c_str()) == 0;
        CloseHandle(process);
        return match;
    }
    DWORD Pid() const { return pid_; }
    bool Bind(DWORD pid, std::wstring path, Handler handler, DWORD parent = 0, std::wstring app = {}) {
        Stop();
        if (active_ || !handler || !MatchesProcess(pid, path)) return false;
        show_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, OnEvent, pid, 0,
                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (!show_) return false;
        move_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr,
                                OnEvent, pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (MatchesProcess(parent, app)) {
            parent_ = parent;
            app_ = std::move(app);
            mainShow_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, OnEvent, parent, 0,
                                        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        }
        pid_ = pid;
        path_ = std::move(path);
        handler_ = std::move(handler);
        active_ = this;
        return true;
    }
    void Stop() {
        if (active_ == this) active_ = nullptr;
        if (show_) UnhookWinEvent(show_);
        if (move_) UnhookWinEvent(move_);
        if (mainShow_) UnhookWinEvent(mainShow_);
        show_ = move_ = mainShow_ = nullptr;
        pid_ = parent_ = 0;
        handled_.clear();
        handler_ = {};
    }
    static bool MessageClass(std::wstring_view type, Match match = Match::Generic) {
        const auto last = type.rfind(L"::");
        if (last != type.npos) type.remove_prefix(last + 2);
        if (type == L"NativeMsgWidget" || type == L"NativeWidget") return true;
        if (match == Match::WidgetOnly || type == L"FileInformBox" || type == L"TrayMessageBox" ||
            type == L"SlideToast" || type == L"FloatWidget" || type == L"MyMessageBox" ||
            type == L"QTipLabel" || type == L"QMenu" || type == L"QDialog") return false;
        return match == Match::Card || type.empty() ||
               type == L"QWidget" || type == L"QWindow" || type == L"QFrame" ||
               (type.find(L"Qt") == 0 && type.find(L"QWindow") != type.npos);
    }
    // The same native helper also owns tray tooltips and file dialogs.
    // Match the short message card even when Qt implements it as a tooltip,
    // or when it becomes topmost only after the first SHOW.
    static bool CardShape(int width, int height, int right, int bottom) {
        return width >= 314 && width <= 387 && height >= 60 && height <= 102 &&
               width * 10 >= height * 36 && width <= height * 6 &&
               right >= -18 && right <= 32 && bottom >= -18 && bottom <= 48;
    }
    static Match Classify(HWND w, bool mainProcess = false) {
        if (!w || !IsWindowVisible(w) || IsIconic(w) || GetAncestor(w, GA_ROOT) != w) return Match::None;
        wchar_t name[128]{};
        if (!GetClassNameW(w, name, 128)) return Match::None;
        const std::wstring_view cls(name);
        const bool qt = cls.find(L"Qt") == 0 && cls.find(L"QWindow") != cls.npos;
        if (mainProcess ? cls != L"Chrome_WidgetWin_1" : !qt) return Match::None;
        if (cls.find(L"Menu") != cls.npos) return Match::None;
        const auto style = GetWindowLongPtrW(w, GWL_STYLE);
        const auto ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (style & WS_CHILD) return Match::None;
        const bool framed = (style & WS_CAPTION) || (ex & WS_EX_APPWINDOW);
        if (mainProcess && framed) return Match::None;
        if (mainProcess && (!(ex & WS_EX_TOPMOST) || w == GetForegroundWindow())) return Match::None;
        RECT r{};
        MONITORINFO info{sizeof(info)};
        if (!GetWindowRect(w, &r) || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONULL), &info)) return Match::None;
        const UINT dpi = GetDpiForWindow(w);
        if (!dpi) return Match::None;
        auto corner = [&](const RECT& area, UINT scale, bool strict) {
            auto dip = [scale](int n) { return MulDiv(n, 96, scale); };
            const int width = dip(r.right - r.left), height = dip(r.bottom - r.top);
            const int x = dip(area.right - r.right), y = dip(area.bottom - r.bottom);
            if (!framed && CardShape(width,height,x,y)) return Match::Card;
            if (strict || mainProcess || x < -24 || x > 80 || y < -24 || y > 96 ||
                width < 200 || width > 600 || height < 48) return Match::None;
            // A transparent host can contain a vertical stack of messages.
            // Outside the normal envelope require explicit Qt widget identity.
            if (framed || cls.find(L"ToolTip") != cls.npos || cls.find(L"Dialog") != cls.npos ||
                w == GetForegroundWindow() || !(style & WS_POPUP) || !(ex & WS_EX_TOPMOST) ||
                height > 300 || width < height) return Match::WidgetOnly;
            return Match::Generic;
        };
        // Qt can be system-DPI aware while Lume is per-monitor aware. Always
        // compare physical pixels in the latter's coordinate space.
        Match best = Match::None;
        const auto system = GetDpiForSystem();
        for (auto area : {info.rcWork, info.rcMonitor}) {
            auto match = corner(area, dpi, false);
            if (match > best) best = match;
            if (system && system != dpi && corner(area, system, true) == Match::Card) return Match::Card;
            if (dpi != 96 && corner(area, 96, true) == Match::Card) return Match::Card;
        }
        return best;
    }
    void Recheck() {
        if (!pid_) return;
        for (auto i = handled_.begin(); i != handled_.end();) {
            if (!IsWindowVisible(i->first)) i = handled_.erase(i);
            else ++i;
        }
        // A Qt animation can start off-screen, miss a location event or reuse
        // a previously hidden HWND. Only inspect windows of these two PIDs.
        EnumWindows([](HWND w, LPARAM data) -> BOOL {
            auto& watch = *reinterpret_cast<LvzhouPopupWatch*>(data);
            if (IsWindowVisible(w)) watch.Inspect(w);
            return TRUE;
        }, reinterpret_cast<LPARAM>(this));
    }
private:
    void Inspect(HWND w) noexcept {
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(w, &pid) || !pid || (pid != pid_ && pid != parent_)) return;
        const bool main = pid == parent_;
        const auto match = Classify(w, main);
        if (match == Match::None) return;
        const auto now = GetTickCount64();
        const auto prev = handled_.find(w);
        if (prev != handled_.end() && (!prev->second || now - prev->second < 120)) return;
        if (!MatchesProcess(pid, main ? app_ : path_)) return;
        try {
            // Reserve before UI Automation, which may pump a nested event.
            const bool fresh = prev == handled_.end();
            handled_[w] = 0;
            if (fresh && !handler_(w, match)) { handled_.erase(w); return; }
            handled_[w] = now;
            DWORD owner = 0;
            if (Classify(w, main) != Match::None && GetWindowThreadProcessId(w, &owner) && pid == owner)
                ShowWindowAsync(w, SW_HIDE);
        } catch (...) { handled_.erase(w); }
    }
    static void CALLBACK OnEvent(HWINEVENTHOOK hook, DWORD event, HWND w, LONG object, LONG child, DWORD, DWORD) {
        auto* self = active_;
        if (!self || (hook != self->show_ && hook != self->move_ && hook != self->mainShow_) ||
            object != OBJID_WINDOW || child != CHILDID_SELF || !w) return;
        if (event == EVENT_OBJECT_HIDE) { self->handled_.erase(w); return; }
        self->Inspect(w);
    }
    inline static thread_local LvzhouPopupWatch* active_ = nullptr;
    HWINEVENTHOOK show_ = nullptr, move_ = nullptr, mainShow_ = nullptr;
    DWORD pid_ = 0, parent_ = 0;
    std::unordered_map<HWND, ULONGLONG> handled_;
    std::wstring path_, app_;
    Handler handler_;
};

// A shell flash can precede or follow the same popup. Two separate popups
// still represent two arrivals, even in a short burst.
struct LvzhouArrivals {
    ULONGLONG last = 0;
    bool hadPopup = false;
    bool Accept(bool popup, ULONGLONG now) {
        if (last && now - last < 3000 && (!popup || !hadPopup)) {
            if (popup) hadPopup = true;
            return false;
        }
        hadPopup = popup;
        last = now;
        return true;
    }
};
}
