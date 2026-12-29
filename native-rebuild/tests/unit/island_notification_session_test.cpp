#include "apps/shell/dynamic_island_session.h"
#include "platform/windows/video_shelf.h"
#include "platform/windows/dynamic_island/island_status_strip.h"
#include <fstream>
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "vendor/nlohmann/json.hpp"
#include <objbase.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <thread>
#include <vector>

namespace {
using namespace lume;
using Json = nlohmann::json;
using ui::PageCommand;
namespace layer = platform::windows::window_layer;
constexpr std::uint64_t Minute = 60000;
void Check(bool value, const char* reason) {
    if (!value) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
struct Files final : settings::IFileStore {
    std::map<std::string, std::string> values;
    bool fail = false;
    bool Read(const std::string& path, std::string& out) const override {
        const auto found = values.find(path); if (found == values.end()) return false; out = found->second; return true;
    }
    bool ReadBounded(const std::string& path, std::size_t limit, std::string& out) const override {
        const auto found = values.find(path);
        if (found == values.end() || found->second.size() > limit) return false;
        out = found->second; return true;
    }
    bool Exists(const std::string& path) const override { return values.count(path) != 0; }
    bool Write(const std::string& path, const std::string& value) override {
        if (fail) return false; values[path] = value; return true;
    }
    bool Rename(const std::string& from, const std::string& to) override {
        if (fail || !Exists(from)) return false; values[to] = values[from]; values.erase(from); return true;
    }
    bool Remove(const std::string& path) override { values.erase(path); return true; }
};
Json Notifications(const shell::DynamicIslandSession& session) { return Json::parse(session.NotificationsState()); }
Json State(const shell::DynamicIslandSession& session) { return Json::parse(session.State()); }
Json Set(shell::DynamicIslandSession& session, const char* key, Json value) {
    const auto encoded = Json{{"version", 1}, {"scope", "island-notifications"}, {"action", "set"},
        {"key", key}, {"value", std::move(value)}}.dump();
    const auto reply = session.HandleNotifications(std::wstring(encoded.begin(), encoded.end()));
    Check(reply.has_value(), "notification setting returns a native acknowledgement");
    return Json::parse(*reply);
}
void Saved(shell::DynamicIslandSession& session, const char* key, Json value) {
    const auto result = Set(session, key, std::move(value));
    Check(result["saved"] == true && result["error"] == "", "notification setting is durably confirmed");
}
bool Overlay(HWND window) {
    return window && (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}
std::vector<HWND> IslandWindows() {
    std::vector<HWND> result;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
        wchar_t name[80]{}; GetClassNameW(window, name, 80);
        if (std::wstring(name) == L"LumeWindowsDynamicIsland")
            reinterpret_cast<std::vector<HWND>*>(data)->push_back(window);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    return result;
}
void Pump(unsigned milliseconds) {
    const auto end = GetTickCount64() + milliseconds;
    do {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message); DispatchMessageW(&message);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    } while (GetTickCount64() < end);
}
void ClickMiddle(HWND window) {
    RECT area{}; Check(GetClientRect(window, &area) != FALSE, "notification has a client area");
    const auto point = MAKELPARAM((area.right - area.left) / 2, (area.bottom - area.top) / 2);
    SendMessageW(window, WM_LBUTTONDOWN, 0, point); SendMessageW(window, WM_LBUTTONUP, 0, point);
}
void ClickHistory(HWND window, int x, int y) {
    const auto dpi = static_cast<int>(std::lround(GetDpiForWindow(window) * 1.2f));
    const auto point = MAKELPARAM(MulDiv(x, dpi, 96), MulDiv(y, dpi, 96));
    SendMessageW(window, WM_LBUTTONDOWN, 0, point);
    SendMessageW(window, WM_LBUTTONUP, 0, point);
}
void Advance(shell::DynamicIslandSession& session, shell::IslandReminderTick& context, unsigned minutes) {
    for (unsigned i = 0; i < minutes; ++i) {
        context.nowMs += Minute;
        if (++context.minuteOfDay >= 1440) { context.minuteOfDay = 0; ++context.localDay; }
        session.PollNotifications();
    }
}
void NoMessaging(const Json& state) {
    Check(state["receiving"] == false && state["runtime"]["qq"] == "disabled" &&
        state["runtime"]["wechat"] == "disabled", "care and weather do not authorize or start message reception");
}
void NoOtherWidgetWindow() {
    bool found = false;
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM data) -> BOOL {
        wchar_t name[128]{}; GetClassNameW(window, name, 128);
        if (wcsstr(name, L"Weather") != nullptr) *reinterpret_cast<bool*>(data) = true;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    Check(!found, "notification weather consumer does not create a desktop weather widget");
}
std::vector<HWND> NotificationDispatchers() {
    std::vector<HWND> result; HWND previous = nullptr;
    while ((previous = FindWindowExW(HWND_MESSAGE, previous, L"LumeIslandNotificationDispatch", nullptr)) != nullptr) {
        DWORD process = 0;
        const auto thread = GetWindowThreadProcessId(previous, &process);
        if (process == GetCurrentProcessId() && thread == GetCurrentThreadId()) result.push_back(previous);
    }
    return result;
}
HWND OnlyNotificationDispatcher() {
    const auto dispatchers = NotificationDispatchers();
    Check(dispatchers.size() == 1, "an enabled messaging session owns exactly one message-only dispatcher");
    Check(!IsWindowVisible(dispatchers.front()), "the receiver dispatcher never becomes a visible desktop surface");
    return dispatchers.front();
}
void CheckNotificationDispatcher() {
    Check(NotificationDispatchers().empty(), "no earlier notification dispatcher outlives its session");
    Files files; shell::IslandReminderTick context; context.localDay = 20000; context.minuteOfDay = 12 * 60;
    unsigned contextReads = 0;
    shell::DynamicIslandSessionOptions options; options.preferencesPath = "dispatcher-session.json";
    options.notificationContext = [&] { ++contextReads; return context; };
    options.notificationAllowed = [] { return true; };
    options.monotonicMillis = [&] { return context.nowMs; };
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore() && NotificationDispatchers().empty(), "default opt-out never creates a notification dispatcher");
        Saved(session, "topStrip", "wc"); // Isolate WeChat's dispatcher lifetime.
        Saved(session, "messagesWeChat", true);
        auto state = Notifications(session);
        Check(NotificationDispatchers().empty() && state["runtime"]["islandEnabled"] == false,
            "saved message opt-ins do not create a dispatcher while the island is off");
        Check(state["preferences"]["messagesQQ"] == false && state["preferences"]["messagePreview"] == false &&
            state["runtime"]["qq"] == "disabled", "dispatcher verification uses only WeChat with no QQ listener or message preview");
        session.HandlePage(PageCommand::IslandEnable);
        HWND dispatcher = OnlyNotificationDispatcher();
        const auto readsBeforeWrongCookie = contextReads;
        SendMessageW(dispatcher, WM_APP + 0x362, 0, 0);
        Check(contextReads == readsBeforeWrongCookie, "an invalid dispatcher cookie cannot poll session state or deliver a notice");

        files.fail = true; state = Set(session, "messagesWeChat", false);
        Check(state["saved"] == false && state["preferences"]["messagesWeChat"] == true &&
            OnlyNotificationDispatcher() == dispatcher, "failed opt-out preserves the confirmed dispatcher lifetime");
        files.fail = false; Saved(session, "messagesWeChat", false);
        Check(!IsWindow(dispatcher) && NotificationDispatchers().empty(), "successful message opt-out destroys its dispatcher");
        Saved(session, "topStrip", "lc");
        const auto lvzhouDispatcher = OnlyNotificationDispatcher();
        Saved(session, "topStrip", "wc");
        Check(!IsWindow(lvzhouDispatcher) && NotificationDispatchers().empty(), "Lvzhou alone owns and releases its dispatcher");
        Saved(session, "messagesWeChat", true);
        const auto restartedDispatcher = OnlyNotificationDispatcher();
        Check(restartedDispatcher != dispatcher, "reenabling messaging creates a new dispatcher window lifetime");
        dispatcher = restartedDispatcher;
        const auto readsBeforeStaleCookie = contextReads;
        SendMessageW(dispatcher, WM_APP + 0x362, 0, 0);
        Check(contextReads == readsBeforeStaleCookie, "a stale invalid wake remains harmless after dispatcher recreation");
        session.HandlePage(PageCommand::IslandDisable);
        Check(!IsWindow(dispatcher) && NotificationDispatchers().empty(), "island disable detaches the receiver and destroys its dispatcher");
        session.HandlePage(PageCommand::IslandEnable); dispatcher = OnlyNotificationDispatcher();
        state = Notifications(session);
        Check(state["preferences"]["messagesQQ"] == false && state["preferences"]["messagePreview"] == false &&
            state["runtime"]["qq"] == "disabled", "dispatcher restart never enables QQ or content preview");
        session.Shutdown();
        Check(!IsWindow(dispatcher) && NotificationDispatchers().empty(), "shutdown destroys the dispatcher after stopping its receiver");
        session.PollNotifications(); Pump(20);
        Check(NotificationDispatchers().empty(), "late queued receiver work cannot recreate a stopped session dispatcher");
    }
    Check(NotificationDispatchers().empty(), "explicit shutdown and destruction leave no message-only dispatcher");
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore(), "reopen persisted dispatcher preferences");
        OnlyNotificationDispatcher();
    }
    Check(NotificationDispatchers().empty(), "ordinary session destruction also releases its notification dispatcher");
}
void CheckSquidwardPresentation(layer::Context& policy) {
    Check(IslandWindows().empty(), "earlier session leaves no island windows before voice verification");
    auto connected = platform::windows::ConnectedIslandMonitors();
    Check(!connected.empty(), "read one actual monitor for isolated mirror geometry");
    auto first = connected.front(); first.primary = true;
    auto second = first; second.primary = false; second.device = L"verification-voice-screen-2";
    const auto width = first.bounds.right - first.bounds.left;
    OffsetRect(&second.bounds, -width, 0); OffsetRect(&second.work, -width, 0);
    connected = {first, second};
    Files files; shell::IslandReminderTick context;
    context.localDay = 21000; context.minuteOfDay = 17 * 60 + 59; context.secondOfMinute = 54;
    unsigned voiceStarts = 0, voiceStops = 0, levelReads = 0, positionReads = 0;
    std::optional<unsigned> audioPosition = 0;
    bool voicePlaying = false;
    shell::DynamicIslandSessionOptions options; options.preferencesPath = "voice-session.json";
    options.monitors = [&] { return connected; };
    options.notificationContext = [&] { return context; };
    options.monotonicMillis = [&] { return context.nowMs; };
    options.notificationAllowed = [&] { return !context.locked; };
    options.reminderVoice = [&](bool playing) {
        Check(voicePlaying != playing, "shared voice receives balanced start and stop transitions");
        voicePlaying = playing;
        if (playing) ++voiceStarts; else ++voiceStops;
    };
    options.reminderVoiceLevel = [&] { ++levelReads; return voicePlaying ? .75f : 0.f; };
    options.reminderVoicePosition = [&] { ++positionReads; return audioPosition; };
    shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
    Check(session.Restore(), "restore isolated voice session without enabling it");
    session.HandlePage(PageCommand::IslandScreenFirst);
    Saved(session, "offWorkStyle", "squidward"); Saved(session, "offWorkEnabled", true);
    Check(!session.Running() && voiceStarts == 0, "saved voice choices alone create no island or audio");
    session.HandlePage(PageCommand::IslandEnable); session.HandlePage(PageCommand::IslandAutoHideOff);
    const auto mirrored = [&](bool overlay, const char* stage) {
        const auto windows = IslandWindows();
        std::cout << "VOICE_STAGE " << stage << " windows=" << windows.size() << " expectedOverlay=" << overlay
            << " starts=" << voiceStarts << " stops=" << voiceStops << " day=" << context.localDay
            << " minute=" << context.minuteOfDay << " second=" << context.secondOfMinute << '\n';
        Check(windows.size() == 2 && State(session)["screen"] == 0, "all-screen policy creates exactly two isolated native islands");
        for (const auto window : windows) {
            std::cout << "VOICE_WINDOW " << stage << " handle=" << window << " overlay=" << Overlay(window)
                << " visible=" << IsWindowVisible(window) << " exStyle=" << GetWindowLongPtrW(window, GWL_EXSTYLE)
                << " suppressed=" << layer::Suppressed(window) << '\n';
            Check(Overlay(window) == overlay, "both native mirrors share the expected notification layer");
        }
    };
    mirrored(false, "before-trigger");
    Check(voiceStarts == 0, "17:59:54 remains silent before an 18:00 squidward reminder");
    const auto foreground = GetForegroundWindow();
    context.nowMs += 1000; context.secondOfMinute = 55; session.PollNotifications();
    mirrored(true, "first-trigger");
    Check(voiceStarts == 1 && voiceStops == 0 && voicePlaying,
        "both actual native mirrors present at 17:59:55 while sharing one voice start");
    session.PollNotifications(); Pump(120);
    Check(voiceStarts == 1 && levelReads > 0 && GetForegroundWindow() == foreground,
        "repeated polls do not restart voice and native rendering reads its PCM level without activation");
    const auto readsBeforeAdvance=positionReads;
    audioPosition=1367;Pump(80);
    Check(positionReads>=readsBeforeAdvance+2 && voiceStarts==1,
        "both native mirrors read the shared recording position without starting another voice");
    audioPosition.reset();Pump(45);
    Check(voiceStarts==1&&voicePlaying,"an unavailable device-position sample does not stop or restart shared voice");
    audioPosition=3720;Pump(45);
    NoMessaging(Notifications(session));
    Saved(session, "offWorkEnabled", false);
    mirrored(false, "reminder-disabled");
    Check(!voicePlaying && voiceStops == 1, "disabling the reminder releases both mirrors and stops voice once");
    Saved(session, "offWorkEnabled", true); session.PollNotifications();
    Check(voiceStarts == 1 && !voicePlaying, "reenabling during the consumed second does not replay voice");
    const auto nextVoice = [&] {
        ++context.localDay; context.minuteOfDay = 17 * 60 + 59; context.secondOfMinute = 54;
        context.nowMs += Minute; context.locked = false; policy.allDisplays = false; layer::Refresh();
        session.PollNotifications();
        const auto starts = voiceStarts;
        context.nowMs += 1000; context.secondOfMinute = 55; session.PollNotifications();
        mirrored(true, "next-day-trigger");
        Check(voicePlaying && voiceStarts == starts + 1 && voiceStarts == voiceStops + 1,
            "a fresh target day starts one shared voice for two native presentations");
    };
    nextVoice();
    session.HandlePage(PageCommand::IslandDisable);
    Check(IslandWindows().empty() && !voicePlaying && voiceStops == 2,
        "disabling the island destroys both mirrors and stops their shared voice once");
    session.HandlePage(PageCommand::IslandEnable); session.PollNotifications();
    mirrored(false, "island-reopened");
    Check(voiceStarts == 2 && !voicePlaying, "reopening the island cannot replay its consumed target day");
    nextVoice();
    context.locked = true; session.PollNotifications();
    mirrored(false, "locked");
    Check(!voicePlaying && voiceStops == 3, "locking clears both live presentations and immediately cancels voice");
    context.locked = false; context.nowMs += 1000; context.secondOfMinute = 56; session.PollNotifications();
    Check(voiceStarts == 3 && !voicePlaying, "unlocking within the early time window does not replay the canceled voice");
    nextVoice();
    policy.allDisplays = true; layer::Refresh();
    // Exercise the same foreground policy check used by the production 1s timer.
    for (const auto window : IslandWindows()) SendMessageW(window, WM_TIMER, 1, 0);
    const auto protectedWindows = IslandWindows();
    Check(protectedWindows.size() == 2, "fullscreen protection preserves both native window lifetimes");
    for (const auto window : protectedWindows)
        Check(!IsWindowVisible(window) && layer::Suppressed(window), "fullscreen protection hides and suppresses both native mirrors");
    Check(!voicePlaying && voiceStops == 4, "fullscreen protection cancels the two live mirrors with one shared voice stop");
    policy.allDisplays = false; layer::Refresh();
    for (const auto window : IslandWindows()) SendMessageW(window, WM_TIMER, 1, 0);
    Pump(40); session.PollNotifications(); mirrored(false, "fullscreen-restored");
    Check(voiceStarts == 4 && !voicePlaying, "leaving fullscreen does not restart a canceled voice");

    ++context.localDay; context.minuteOfDay = 17 * 60 + 59; context.secondOfMinute = 54; context.nowMs += Minute;
    policy.allDisplays = true; layer::Refresh(); session.PollNotifications();
    context.secondOfMinute = 55; context.nowMs += 1000; session.PollNotifications();
    Check(voiceStarts == 4 && !voicePlaying, "a timed notification blocked on both screens never starts voice");
    policy.allDisplays = false; layer::Refresh();
    for (const auto window : IslandWindows()) SendMessageW(window, WM_TIMER, 1, 0);
    session.PollNotifications(); mirrored(false, "fullscreen-trigger-skipped");
    Check(voiceStarts == 4, "a skipped fullscreen countdown is not queued for later playback");

    ++context.localDay; context.minuteOfDay = 17 * 60 + 59; context.secondOfMinute = 54; context.nowMs += Minute;
    context.locked = true; session.PollNotifications();
    context.secondOfMinute = 55; context.nowMs += 1000; session.PollNotifications();
    context.locked = false; context.secondOfMinute = 56; context.nowMs += 1000; session.PollNotifications();
    mirrored(false, "locked-trigger-skipped");
    Check(voiceStarts == 4 && !voicePlaying, "a locked trigger is consumed without audio or an unlock replay");
    Saved(session,"offWorkTime","18:01");
    Check(voiceStarts==4&&!voicePlaying,"saving a different future time rearms without playing immediately");
    files.fail=true;
    const auto rejectedTime=Set(session,"offWorkTime","18:03");
    Check(rejectedTime["saved"]==false&&Notifications(session)["preferences"]["offWorkTime"]=="18:01",
        "a failed time save leaves the confirmed schedule intact");
    files.fail=false;
    context.minuteOfDay=18*60;context.secondOfMinute=54;context.nowMs+=58000;session.PollNotifications();
    Check(voiceStarts==4,"the new schedule remains silent before its own five-second lead");
    context.secondOfMinute=55;context.nowMs+=1000;audioPosition=0;session.PollNotifications();
    mirrored(true,"retimed-same-day");
    Check(voiceStarts==5&&voiceStops==4&&voicePlaying,
        "a saved future time on the same day starts exactly one shared voice on both mirrors");
    Saved(session,"offWorkTime","18:02");
    Check(voiceStarts==5&&voiceStops==5&&!voicePlaying,
        "changing time during playback closes the old capsule and arms the new time");
    context.minuteOfDay=18*60+1;context.secondOfMinute=54;context.nowMs+=59000;session.PollNotifications();
    context.secondOfMinute=55;context.nowMs+=1000;session.PollNotifications();
    mirrored(true,"retimed-again-same-day");
    Check(voiceStarts==6&&voiceStops==5&&voicePlaying,
        "a second distinct time on the same day also starts once without restarting Lume");
    Saved(session,"offWorkTime","18:00");
    Saved(session,"offWorkTime","18:01");
    Saved(session,"offWorkTime","18:02");
    Saved(session,"offWorkEnabled",false);Saved(session,"offWorkEnabled",true);session.PollNotifications();
    mirrored(false,"used-slots-stay-consumed");
    Check(voiceStarts==6&&voiceStops==6&&!voicePlaying,
        "switching back to a consumed slot or toggling it never replays its voice");
    session.Shutdown();
    Check(IslandWindows().empty() && voiceStarts == 6 && voiceStops == 6,
        "shutdown leaves no mirrored windows or outstanding voice leases");
}
void CheckReminderHistory() {
    Files files;
    shell::IslandReminderTick context;
    context.localDay = 20000;
    context.minuteOfDay = 12 * 60;
    unsigned opened = 0;
    std::string openedTask;
    shell::DynamicIslandSessionOptions options;
    options.preferencesPath = "history-island.json";
    options.notificationContext = [&] { return context; };
    options.monotonicMillis = [&] { return context.nowMs; };
    options.notificationAllowed = [&] { return !context.locked; };
    options.openUpdateSettings = [&] { ++opened; };
    options.todos.openTask = [&](const std::string& task) { openedTask = task; };
    const std::string path = "history-island-reminder-history.json";
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore() && !session.ShowUpdateNotice("9.3.0") && !files.Exists(path),
            "the disabled island neither displays nor records an update");
        session.HandlePage(PageCommand::IslandEnable);
        session.HandlePage(PageCommand::IslandAutoHideOff);
        context.locked = true;
        Check(!session.ShowUpdateNotice("9.3.0") && !files.Exists(path),
            "a locked session cannot consume an update reminder");
        context.locked = false;
        Check(session.UpdateRemindersEnabled() && session.ShowUpdateNotice("9.3.0"),
            "an enabled island presents update reminders by default");
        const auto history = Json::parse(files.values.at(path));
        Check(history["entries"].size() == 1 && history["entries"][0]["kind"] == "update" &&
            history["entries"][0]["body"].get<std::string>().find("9.3.0") != std::string::npos,
            "one actual update popup creates one durable history row");
        Check(!session.ShowUpdateNotice("9.3.1") && Json::parse(files.values.at(path)) == history,
            "a busy island defers the next update without recording it");
        Pump(200);
        ClickMiddle(session.Handle());
        Check(opened == 1, "clicking the update popup opens the update settings callback once");
        Saved(session, "updateEnabled", false);
        Check(!session.UpdateRemindersEnabled() && !session.ShowUpdateNotice("9.3.1"),
            "turning off update reminders blocks future popups");
        Saved(session, "waterIntervalMinutes", 15);
        Saved(session, "waterEnabled", true);
        Advance(session, context, 15);
        const auto updated = Json::parse(files.values.at(path));
        Check(updated["entries"].size() == 2 && updated["entries"][0]["kind"] == "water" &&
            updated["entries"][1] == history["entries"][0], "history includes the newest care reminder first");
    }
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore() && !session.UpdateRemindersEnabled(), "restart restores the reminder preferences");
        const auto history = Json::parse(files.values.at(path));
        Saved(session, "updateEnabled", true);
        Check(session.ShowUpdateNotice("9.3.1"), "enabling update reminders allows the next popup");
        const auto updated = Json::parse(files.values.at(path));
        Check(updated["entries"].size() == 3 && updated["entries"][0]["kind"] == "update" &&
            updated["entries"][1] == history["entries"][0] && updated["entries"][2] == history["entries"][1],
            "reopening the island reloads history and keeps it when appending a new reminder");
        session.HandlePage(PageCommand::IslandDisable);
        session.RecordPomodoroReminder(pomodoro::Phase::Focus);
        session.RecordPomodoroReminder(pomodoro::Phase::ShortBreak);
        const auto withPomodoro = Json::parse(files.values.at(path))["entries"];
        Check(withPomodoro.size() == 5 && withPomodoro[0]["kind"] == "pomodoro" &&
            withPomodoro[1]["kind"] == "pomodoro" && withPomodoro[0]["title"] != withPomodoro[1]["title"],
            "audible focus and rest completions can be recorded with the island closed");
        session.RecordTodoReminder(L"Calendar task", L"12:30", "task-17");
        Check(Json::parse(files.values.at(path))["entries"][0]["taskId"] == "task-17",
            "new to-do history preserves the task destination");
    }
    auto older = Json::parse(files.values.at(path));
    const auto oldRow = older["entries"].back();
    while (older["entries"].size() < 25) older["entries"].push_back(oldRow);
    files.values[path] = older.dump();
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore(), "restore an existing oversized history");
        const auto trimmed = Json::parse(files.values.at(path))["entries"];
        Check(trimmed.size() == 20 && trimmed[0] == older["entries"][0] &&
            trimmed[19] == older["entries"][19], "migration keeps the newest twenty rows and prunes the file");
        session.RecordTodoReminder(L"Newest", L"12:31", "task-18");
        const auto appended = Json::parse(files.values.at(path))["entries"];
        Check(appended.size() == 20 && appended[0]["taskId"] == "task-18" && appended[19] == trimmed[18],
            "adding a twenty-first reminder evicts the oldest");
        session.Open();
        Pump(320);
        ClickHistory(session.Handle(), 110, 14);
        Pump(250);
        RECT client{};
        Check(GetClientRect(session.Handle(), &client) != FALSE, "expanded history has a client area");
        const auto dpi = static_cast<int>(std::lround(GetDpiForWindow(session.Handle()) * 1.2f));
        const int panelWidth = MulDiv(client.right, 96, dpi);
        files.fail = true;
        ClickHistory(session.Handle(), panelWidth - 39, 92);
        Check(Json::parse(files.values.at(path))["entries"] == appended && openedTask.empty(),
            "a failed deletion leaves the record in storage and does not open it");
        files.fail = false;
        ClickHistory(session.Handle(), panelWidth - 39, 92);
        const auto remaining = Json::parse(files.values.at(path))["entries"];
        Check(remaining.size() == 19 && remaining[0]["taskId"] == "task-17" && openedTask.empty(),
            "deleting one row removes just that entry durably");
        Pump(200);
        ClickHistory(session.Handle(), 100, 92);
        Check(openedTask == "task-17", "clicking the remaining to-do opens the task restored from history");
    }
}
void CheckVideoShelf(){
    using namespace platform::windows::video_shelf;
    Check(Match(L"预告片 - 哔哩哔哩 - microsoft edge",L"预告片",false,false),"browser video");
    Check(Match(L"short film - google chrome",L"short film",true,false),"fullscreen movie");
    Check(!Match(L"notes - google chrome",L"short film",true,true),"different tab");
    Check(!Match(L"song - youtube music",L"song",true,false),"music excluded");
    Check(!Match(L"article - google chrome",L"article",false,false),"ambiguous metadata");
    auto swipe=[](unsigned n,float x,float y){
        Swipe input;
        input.Frame(n,.45f,.45f,10);
        input.Frame(n,x,y,60);
        return input.Frame(0,0,0,100);
    };
    Check(swipe(3,.3f,.45f) && swipe(3,.6f,.45f),"three-finger left and right");
    Check(!swipe(2,.2f,.45f) && !swipe(4,.7f,.45f),"other finger counts");
    Check(!swipe(3,.46f,.45f) && !swipe(3,.46f,.7f),"tap and vertical swipe");
    const auto reflected=TaskSwitchMirror::Fit({2560,0,7680,1440},{2560,1600});
    Check(reflected.left==3968 && reflected.right==6272 && reflected.top==0 && reflected.bottom==1440,
        "Windows task switching centered on 32:9 without stretching");
    DesktopCorner corner;
    const RECT display{-1920,-50,0,1030};
    Check(!corner.Enter({-1,1029},display,false),"do not fire on startup");
    Check(!corner.Enter({-400,600},display,false) && !corner.Enter({-1,1027},display,false),
          "bottom edge outside the corner");
    Check(corner.Enter({-1,1029},display,false) && !corner.Enter({-2,1029},display,false),
          "bottom-right corner fires once");
    Check(!corner.Enter({-6,1024},display,false) && !corner.Enter({-1,1029},display,false),
          "ignore jitter near the corner");
    corner.Enter({-30,1029},display,false);
    Check(!corner.Enter({-1,1029},display,true) && !corner.Enter({-1,1029},display,false),
          "dragging into the corner never shows the desktop");
    corner.Enter({-1,940},display,false);
    Check(corner.Enter({-2,1028},display,false),"leaving rearms the corner");
    DownSwipe down;
    Check(!down.Frame(3,.34f,.34f,10) && down.Frame(3,.35f,.46f,45) &&
        !down.Frame(3,.36f,.61f,60),"downward privacy gesture fires once");
    down.Frame(0,0,0,70);
    Check(!down.Frame(3,.34f,.34f,100) && !down.Frame(3,.34f,.2f,130) &&
        !down.Frame(3,.34f,.52f,150),"up then reversal never parks PiP");
    down.Frame(0,0,0,160);
    Check(!down.Frame(4,.3f,.3f,200) && !down.Frame(3,.3f,.34f,220) &&
        !down.Frame(3,.3f,.56f,250),"four-finger gesture ignored");
    down.Frame(0,0,0,270);
    Check(!down.Frame(3,.3f,.3f,300) && !down.Frame(3,.45f,.44f,330) &&
        !down.Frame(3,.32f,.54f,360),"horizontal movement cannot become privacy swipe");
    down.Frame(1,0,0,370);
    Check(!down.Frame(3,.30f,.30f,400) && !down.Frame(3,.31f,.36f,440) &&
        down.Frame(3,.31f,.46f,460),"down swipe rearms on partial lift");
    Swipe consecutive;
    for(unsigned t=100;t<=1000;t+=150){
        consecutive.Frame(3,.50f,.50f,t);
        consecutive.Frame(3,.524f,.525f,t+50);
        Check(consecutive.Frame(1,0,0,t+70),"short diagonal swipe with partial lift");
    }
    Check(swipe(3,.472f,.45f) && swipe(3,.428f,.45f),"short swipes in both directions");
    Check(!swipe(3,.475f,.505f),"vertical drift does not trigger a switch");
    Swipe rebound;
    rebound.Frame(3,.50f,.50f,20);rebound.Frame(3,.53f,.50f,70);
    rebound.Frame(3,.516f,.50f,85);
    Check(rebound.Frame(0,0,0,90),"minor rebound still commits");
    Swipe quick;
    quick.Frame(3,.65f,.35f,100);
    quick.Frame(3,.20f,.35f,212);
    Check(!quick.preview && quick.steps==1 && quick.Frame(1,0,0,225),"fast flick advances just one");
    Check(!quick.Frame(3,.12f,.35f,230) && !quick.tracking,"no second switch as fingers lift");
    Swipe slow;
    slow.Frame(3,.4f,.5f,500);
    slow.Frame(3,.48f,.5f,590);
    slow.Update(780);
    Check(slow.preview && slow.steps==-1,"hold opens picker");
    slow.Frame(3,.57f,.5f,820);
    Check(slow.steps==-2,"slow swipe selects another");
    slow.Frame(3,.401f,.5f,910);
    Check(!slow.Frame(0,0,0,940),"slow swipe reverses to cancel");
    Swipe delayed;
    delayed.Frame(3,.4f,.4f,10);delayed.Frame(3,.45f,.4f,310);
    delayed.PreviewRendered(310,2310);
    Check(delayed.Frame(0,0,0,2320),"slow picker painting does not discard the lift");
    delayed.Frame(3,.4f,.4f,2450);delayed.Frame(3,.45f,.4f,2750);
    delayed.PreviewRendered(2750,2760);
    Check(!delayed.Frame(0,0,0,4700),"stale gesture still expires");
    HWND ghost=CreateWindowExW(WS_EX_TOPMOST,L"STATIC",L"Off-screen helper",WS_POPUP,
        -31950,-31970,640,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(ghost!=nullptr,"create offscreen focus fixture");
    ShowWindow(ghost,SW_SHOWNOACTIVATE);
    Check(!Switcher::Eligible(ghost),"offscreen helper never selected");
    DestroyWindow(ghost);
    auto makeFixture=[](int x){
        return CreateWindowExW(0,L"STATIC",L"Swipe fixture",WS_OVERLAPPEDWINDOW,
            x,10,300,210,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    };
    HWND page=makeFixture(10),other=makeFixture(120);
    Check(page && other,"create browser mode fixtures");
    WNDCLASSW cls{};cls.lpfnWndProc=DefWindowProcW;cls.hInstance=GetModuleHandleW(nullptr);
    cls.lpszClassName=L"Chrome_WidgetWin_1";
    Check(RegisterClassW(&cls)!=0,"register PiP fixture");
    auto pip=CreateWindowExW(WS_EX_TOPMOST,cls.lpszClassName,L"画中画",WS_POPUP|WS_THICKFRAME,
        10,10,300,180,nullptr,nullptr,cls.hInstance,nullptr);
    Check(pip!=nullptr,"create PiP fixture");
    ShowWindow(pip,SW_SHOWNOACTIVATE);
    Check(Switcher::PictureWindow(pip) && !Switcher::Eligible(pip),"PiP is not a switch destination");
    Check(!Browser::Capture(pip).Valid(),"ignore non-browser lookalike");
    SetWindowTextW(pip,L"Picture-in-Picture");
    Check(Switcher::PictureWindow(pip),"English PiP");
    SetWindowTextW(pip,L"画中画 - Google Chrome");
    Check(!Switcher::PictureWindow(pip),"regular browser title is not PiP");
    DestroyWindow(pip);UnregisterClassW(cls.lpszClassName,cls.hInstance);
    ShowWindow(page,SW_SHOWNOACTIVATE);ShowWindow(other,SW_SHOWNOACTIVATE);
    Browser browser{page,GetCurrentProcessId(),false,false};
    Check(!browser.FoldOnSwitch(page),"leave ordinary browser windows in place");
    browser.full=true;
    Check(browser.FoldOnSwitch(page) && !browser.FoldOnSwitch(other),"only fold the source screen");
    Check(Switcher::ShouldFoldChrome(page,other,browser.pid) &&
        !Switcher::ShouldFoldChrome(page,page,browser.pid) &&
        !Switcher::ShouldFoldChrome(page,other,browser.pid+1),"distinct target and live browser identity");
    browser.edge=true;
    Check(!browser.FoldOnSwitch(page),"preserve other browser behavior");
    ShowWindow(page,SW_MAXIMIZE);browser.edge=false;browser.full=false;
    Check(browser.FoldOnSwitch(page)==browser.pid,"maximized Chrome follows fullscreen");
    DestroyWindow(page);DestroyWindow(other);
    Switcher picker;
    picker.items.resize(4);picker.home=0;
    Check(picker.Destination(1)==1 && picker.Destination(-1)==3,"opposite traversal");
    picker.home=1;
    Check(picker.Destination(1)==2 && picker.Destination(-1)==0,"stable repeat and reversal");
    Swipe cancel;
    cancel.Frame(3,.4f,.4f,10);cancel.Frame(3,.6f,.4f,50);cancel.Frame(3,.4f,.4f,80);
    Check(!cancel.Frame(0,0,0,120),"cancelled swipe");
}
void CheckStatusStrip() {
    using namespace platform::windows;
    Check(BadgeText(0).empty() && BadgeText(99)==L"99" && BadgeText(100)==L"99+" && BadgeText(300)==L"99+","badge boundary");
    Check(PublishedBadge(L"绿舟3.0")==-1 && PublishedBadge(L"Codex (17)")==17 &&
          PublishedBadge(L"[9] 微信")==9 && PublishedBadge(L"微信 132 条未读消息")==100,"read explicit app counts");
    StatusCounter count;
    count.Signal();count.Signal();Check(count.Value()==2,"count app signals");
    count.Update(7);count.Signal();Check(count.Value()==7,"published count supersedes flashes");
    count.Clear();count.Update(7);Check(count.Value()==0,"do not replay acknowledged count");
    count.Update(8);Check(count.Value()==8,"changed total");
    StatusArrivals arrivals;
    StatusNumbers counts{},signals{};
    Check(arrivals.Take("wd",counts,signals,false,10).empty(),"first sample is a baseline");
    counts[0]=2;
    Check(arrivals.Take("wd",counts,signals,false,20).empty(),"windowed badge only");
    Check(arrivals.Take("wd",counts,signals,true,300).empty(),"no stale alert at fullscreen entry");
    counts[0]=3;signals[0]=1;
    Check(arrivals.Take("wd",counts,signals,true,500)=="w","fresh WeChat signal in fullscreen");
    counts[0]=4;
    Check(arrivals.Take("wd",counts,signals,true,1100).empty(),"coalesce delayed published total");
    counts[1]=100;counts[4]=8;
    Check(arrivals.Take("wd",counts,signals,true,3000)=="d","new total for selected application");
    signals[1]++;
    Check(arrivals.Take("wd",counts,signals,true,6500)=="d","attention still works at 99+");
    counts[2]=1;signals[2]++;
    Check(arrivals.Take("l",counts,signals,false,6600).empty(),"windowed Lvzhou badge only");
    Check(arrivals.Take("l",counts,signals,true,6700).empty(),"no Lvzhou replay on maximize");
    signals[2]++;
    Check(arrivals.Take("l",counts,signals,true,6800)=="l","Lvzhou fullscreen alert");
    counts[2]=2;
    Check(arrivals.Take("l",counts,signals,true,6900).empty(),"no duplicate on badge refresh");
    StatusWindowGate gate;
    Check(gate.visible && !gate.Observe(false),"windowed desktop stays visible");
    Check(gate.Observe(true) && !gate.visible,"hide in fullscreen");
    Check(!gate.Observe(false) && !gate.Observe(true) && !gate.visible,"ignore transient fullscreen focus loss");
    Check(!gate.Observe(false) && gate.Observe(false) && gate.visible,"return to windowed");
    const RECT screen{0,0,1600,900};
    Check(!layer::ForegroundCoversMonitor(screen,screen,true,WS_OVERLAPPEDWINDOW,QUNS_ACCEPTS_NOTIFICATIONS),"maximized window with hidden taskbar");
    Check(layer::ForegroundCoversMonitor(screen,screen,false,WS_POPUP,QUNS_ACCEPTS_NOTIFICATIONS),"borderless fullscreen window");
    platform::windows::IslandStatusStrip row;
    char clicked=0;
    RECT anchor{};
    row.invoke=[&](char c,RECT r){clicked=c;anchor=r;};
    const auto update=[&](const std::string& keys,bool alert){
        row.Update(GetModuleHandleW(nullptr),{0,0,1600,900},keys,alert?platform::windows::StatusNumbers{8,12,110,0,3,7,21}:platform::windows::StatusNumbers{},false,{1,1,1,1,1,1,1});
    };
    const auto capture=[&](const char* name){
        const auto& bmp=row.ContentSnapshot();
        Check(bmp.width && bmp.height && !bmp.pixels.empty(),"status foreground rendered");
        if(!std::getenv("LUME_STATUS_PREVIEW"))return;
        std::ofstream file(name,std::ios::binary);
        file.write(reinterpret_cast<const char*>(&bmp.width),sizeof(bmp.width));
        file.write(reinterpret_cast<const char*>(&bmp.height),sizeof(bmp.height));
        file.write(reinterpret_cast<const char*>(bmp.pixels.data()),bmp.pixels.size()*4);
    };
    update("wdlgexc",false);
    Check(row.Handle() && IsWindowVisible(row.Handle()),"visible independent status row");
    capture("top-normal.bin");
    const auto normal=row.ContentSnapshot();
    row.Update(GetModuleHandleW(nullptr),screen,"wdlgexc",{},false,{0,1,1,1,0,0,0});
    const auto mixed=row.ContentSnapshot();
    Check(normal.width==mixed.width && normal.pixels!=mixed.pixels,"inactive icons stay in place");
    const auto energy=[](const WidgetBitmap& image,unsigned from,unsigned to){
        unsigned sum=0;
        for(unsigned y=0;y<image.height;++y)for(unsigned x=from;x<to;++x)sum+=image.pixels[y*image.width+x]>>24;
        return sum;
    };
    const auto slice=normal.width/7;
    Check(energy(mixed,0,slice)>0 && energy(mixed,0,slice)<energy(normal,0,slice) &&
          energy(mixed,slice,slice*2)==energy(normal,slice,slice*2),"only stopped apps dim");
    capture("top-mixed.bin");
    row.Update(GetModuleHandleW(nullptr),screen,"wdlgexc",StatusNumbers{0,0,3,0,0,0,0},false,{1,1,1,0,0,0,0});
    capture("lvzhou-strip.bin");
    update("wdlgexc",true);
    capture("top-alert.bin");
    const auto alert=row.ContentSnapshot();
    Check(normal.width==alert.width && normal.pixels!=alert.pixels,"fixed width for badge changes");
    const auto px=[&](int n){return MulDiv(n,GetDpiForWindow(row.Handle()),96);};
    auto pixel=[&](const WidgetBitmap& b,int x,int y){return b.pixels[px(y)*b.width+px(x)];};
    for(int x:{1,56,130,199,253,317,386}){
        Check(!pixel(normal,x,17) && !pixel(alert,x,17),"transparent spaces on both sides of a badge");
    }
    RECT bounds{};GetWindowRect(row.Handle(),&bounds);
    const auto hit=[&](int x,int y){
        return SendMessageW(row.Handle(),WM_NCHITTEST,0,MAKELPARAM(bounds.left+px(x),bounds.top+px(y)));
    };
    Check(hit(56,17)==HTTRANSPARENT && hit(24,0)==HTTRANSPARENT,"gaps pass through to Explorer");
    Check(hit(24,17)==HTCLIENT && hit(43,18)==HTCLIENT,"logo and badge hit areas");
    Check(std::any_of(alert.pixels.begin(),alert.pixels.end(),[](auto p){return p==0xffff394e;}),"visible red alert dot");
    update("wdlgexc",true);
    Check(row.ContentSnapshot().pixels==alert.pixels,"persistent badge during subsequent ticks");
    const auto tap=MAKELPARAM(px(24),px(17));
    auto click=[&](){
        SendMessageW(row.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,tap);
        SendMessageW(row.Handle(),WM_LBUTTONUP,0,tap);
    };
    SendMessageW(row.Handle(),WM_MOUSEMOVE,0,tap);
    Check(row.ContentSnapshot().pixels!=alert.pixels && !pixel(row.ContentSnapshot(),56,17),"hover without background");
    SendMessageW(row.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,tap);
    SendMessageW(row.Handle(),WM_LBUTTONUP,0,MAKELPARAM(px(88),px(17)));
    Check(!clicked && GetCapture()!=row.Handle(),"release on neighbour cancels click");
    SendMessageW(row.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,tap);
    SendMessageW(row.Handle(),WM_CANCELMODE,0,0);
    SendMessageW(row.Handle(),WM_LBUTTONUP,0,tap);
    Check(!clicked,"cancelled press does not activate");
    click();Check(clicked=='w',"WeChat target");
    for(const auto& test:std::array<std::pair<int,char>,8>{{{42,'w'},{88,'d'},{106,'d'},{184,'l'},{216,'g'},{280,'e'},{344,'x'},{408,'c'}}}){
        const auto pos=MAKELPARAM(MulDiv(test.first,GetDpiForWindow(row.Handle()),96),10);
        SendMessageW(row.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,pos);
        SendMessageW(row.Handle(),WM_LBUTTONUP,0,pos);
        Check(clicked==test.second,"hit testing follows each expanded count");
    }
    Check(anchor.left==bounds.left+px(392) && anchor.right==bounds.left+px(424),"controls anchored to icon");
    update("cw",true);click();Check(clicked=='c',"order changes dispatch");
    RECT shortRow{};GetWindowRect(row.Handle(),&shortRow);
    Check(shortRow.right==1600 && bounds.right==shortRow.right,"right anchored after removing apps");
    update("-cw",true);Check(!IsWindowVisible(row.Handle()),"hide strip");
    update("wdlgexc",false);
    Check(row.ContentSnapshot().pixels==normal.pixels,"clear highlight");
    MONITORINFO mainScreen{};mainScreen.cbSize=sizeof(mainScreen);
    Check(GetMonitorInfoW(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY),&mainScreen)!=0,"test display");
    const RECT area=mainScreen.rcMonitor;
    auto instance=GetModuleHandleW(nullptr);
    HWND back=CreateWindowExW(0,L"STATIC",L"background",WS_OVERLAPPEDWINDOW|WS_MAXIMIZE,
        10,10,400,300,nullptr,nullptr,instance,nullptr);
    HWND floating=CreateWindowExW(0,L"STATIC",L"floating",WS_OVERLAPPEDWINDOW,
        55,80,240,200,nullptr,nullptr,instance,nullptr);
    Check(back && floating,"create layered app fixtures");
    ShowWindow(back,SW_SHOWNA);ShowWindow(floating,SW_SHOWNOACTIVATE);
    Check(IsZoomed(back)!=FALSE,"background fixture maximized");
    layer::Context scene;scene.foreground=floating;
    Check(layer::StatusCovered(area,scene),"floating window above maximized app");
    update("cw",false);Check(!IsWindowVisible(row.Handle()),"no strip over background title bar");
    ShowWindow(back,SW_SHOWMINNOACTIVE);
    Check(!layer::StatusCovered(area,scene),"ignore minimized background app");
    update("cw",false);Check(IsWindowVisible(row.Handle()),"floating window over desktop");
    DestroyWindow(back);
    back=CreateWindowExW(0,L"STATIC",L"normal",WS_OVERLAPPEDWINDOW,
        10,10,400,300,nullptr,nullptr,instance,nullptr);
    Check(back!=nullptr,"create normal fixture");
    ShowWindow(back,SW_SHOWNOACTIVATE);
    Check(!layer::StatusCovered(area,scene),"two normal windows over desktop");
    DestroyWindow(back);
    HWND full=CreateWindowExW(0,L"STATIC",L"borderless",WS_POPUP,
        area.left,area.top,area.right-area.left,area.bottom-area.top,nullptr,nullptr,instance,nullptr);
    Check(full!=nullptr,"create fullscreen fixture");
    ShowWindow(full,SW_SHOWNOACTIVATE);
    SetWindowPos(floating,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    Check(layer::StatusCovered(area,scene),"borderless fullscreen behind window");
    struct OtherScreen { RECT primary;RECT other; } displays{area,{}};
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR,HDC,LPRECT r,LPARAM context)->BOOL{
        auto& d=*reinterpret_cast<OtherScreen*>(context);
        if(EqualRect(&d.primary,r))return TRUE;
        d.other=*r;return FALSE;
    },reinterpret_cast<LPARAM>(&displays));
    if(!IsRectEmpty(&displays.other)){
        const auto other=displays.other;
        Check(!layer::StatusCovered(other,scene),"primary fullscreen leaves external strip available");
        SetWindowPos(full,nullptr,other.left,other.top,other.right-other.left,other.bottom-other.top,
            SWP_NOACTIVATE|SWP_NOZORDER);
        Check(layer::StatusCovered(other,scene) && !layer::StatusCovered(area,scene),
            "external fullscreen leaves primary strip available");
    }
    ShowWindow(full,SW_HIDE);
    Check(!layer::StatusCovered(area,scene),"ignore hidden fullscreen app");
    DestroyWindow(full);DestroyWindow(floating);
    row.Stop();Check(!row.Handle(),"status row released");
}
void CheckFullscreenSource(layer::Context& policy){
    using namespace platform::windows;
    IslandWindow island(GetModuleHandleW(nullptr),[](dynamic_island::Action){},[]{return true;});
    widget::Preferences prefs{};prefs.enabled=true;
    IslandDisplay display{};display.hideFullscreen=true;
    Check(island.Start(prefs,display),"start test island");
    island.Settle();
    Check(!island.ShowSourceAlert('w',[]{}),"never send source capsule over a windowed app");
    policy.fullscreen={{-8000,-8000,8000,8000}};
    layer::Refresh();
    Check(!IsWindowVisible(island.Handle()),"ordinary island suppressed in fullscreen");
    Check(!island.ShowSourceAlert('c',[]{}),"non-app key rejected");
    Check(island.ShowSourceAlert('w',[]{}),"WeChat source on suppressed island");
    island.Settle();
    Check(IsWindowVisible(island.Handle()) && !layer::Suppressed(island.Handle()),"transient capsule above fullscreen");
    const auto frame=island.Frame();
    Check(!frame.pixels.empty() && std::any_of(frame.pixels.begin(),frame.pixels.end(),[](auto px){
        return (px & 0xffffff)==0xff394e;
    }),"source capsule shows red indicator");
    if(std::getenv("LUME_STATUS_PREVIEW")){
        std::ofstream file("top-full.bin",std::ios::binary);
        file.write(reinterpret_cast<const char*>(&frame.width),sizeof(frame.width));
        file.write(reinterpret_cast<const char*>(&frame.height),sizeof(frame.height));
        file.write(reinterpret_cast<const char*>(frame.pixels.data()),frame.pixels.size()*4);
    }
    Check(!island.ShowSourceAlert('g',[]{}),"preserve current alert before another source");
    island.ClearSourceAlert();island.Settle();
    Check(!IsWindowVisible(island.Handle()) && layer::Suppressed(island.Handle()),"restore fullscreen protection on dismiss");
    int activated = 0;
    Check(island.ShowSourceAlert('l',[&]{++activated;}),"show Lvzhou capsule while fullscreen");
    island.Settle();
    Check(IsWindowVisible(island.Handle()),"Lvzhou capsule is visible");
    const auto lvzhouFrame = island.Frame();
    Check(lvzhouFrame.pixels != frame.pixels && std::any_of(lvzhouFrame.pixels.begin(),lvzhouFrame.pixels.end(),
        [](auto px){return (px & 0xffffff)==0xff394e;}),"Lvzhou uses distinct artwork with a red indicator");
    if (std::getenv("LUME_STATUS_PREVIEW")) {
        std::ofstream file("lvzhou-full.bin",std::ios::binary);
        file.write(reinterpret_cast<const char*>(&lvzhouFrame.width),sizeof(lvzhouFrame.width));
        file.write(reinterpret_cast<const char*>(&lvzhouFrame.height),sizeof(lvzhouFrame.height));
        file.write(reinterpret_cast<const char*>(lvzhouFrame.pixels.data()),lvzhouFrame.pixels.size()*4);
    }
    ClickMiddle(island.Handle());
    Check(activated==1,"clicking the Lvzhou capsule activates its application once");
    island.ClearSourceAlert();island.Settle();
    Check(island.ShowSourceAlert('d',[]{}),"show next application");
    policy.fullscreen.clear();layer::Refresh();island.ClearSourceAlert();island.Settle();
    Check(IsWindowVisible(island.Handle()),"restore normal island on fullscreen exit");
    island.Stop();
}
void Scenario() {
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "initialize isolated COM apartment");
    layer::Context policy; policy.foreignForeground = true;
    layer::contextReader = [&] { return policy; }; layer::Start();
    CheckVideoShelf();
    CheckStatusStrip();
    CheckFullscreenSource(policy);
    Files files; shell::IslandReminderTick context; context.localDay = 20000; context.minuteOfDay = 12 * 60;
    std::vector<bool> weatherConsumers; unsigned weatherSettings = 0, todoFinds = 0, todoMutations = 0, defaultVoiceCalls = 0;
    shell::DynamicIslandSessionOptions options; options.preferencesPath = "notification-session.json";
    options.monotonicMillis = [&] { return context.nowMs; };
    options.notificationContext = [&] { return context; };
    options.notificationAllowed = [&] { return !context.locked; };
    options.reminderVoice = [&](bool) { ++defaultVoiceCalls; };
    options.reminderVoiceLevel = [] { return 0.f; };
    options.weather = [&] { return context.weather; };
    options.weatherActive = [&](bool enabled) { weatherConsumers.push_back(enabled); };
    options.openWeatherSettings = [&] { ++weatherSettings; };
    options.todos.find = [&](const std::string&) -> std::optional<platform::windows::IslandTodo> { ++todoFinds; return {}; };
    options.todos.toggle = [&](const auto&) { ++todoMutations; };
    options.todos.edit = [&](const auto&, auto) { ++todoMutations; };
    options.todos.remove = [&](const auto&) { ++todoMutations; };
    options.todos.openTask = [&](const auto&) { ++todoMutations; };
    {
        shell::DynamicIslandSession session(GetModuleHandleW(nullptr), options, &files);
        Check(session.Restore(), "restore defaults without starting the island");
        Advance(session, context, 120);
        auto state = Notifications(session);
        Check(!session.Running() && !session.Snapshot().enabled && weatherConsumers.empty() && files.values.empty() &&
            state["runtime"]["islandEnabled"] == false && state["runtime"]["care"] == "off" &&
            state["runtime"]["weather"] == "off", "default notifications have no windows, weather consumer or preference writes");
        NoMessaging(state);
        Check(NotificationDispatchers().empty(), "care and weather defaults do not allocate a message dispatcher");
        Saved(session, "topStrip", "wc"); // No independent Lvzhou source during QQ opt-in rollback.
        Saved(session, "messagesQQ", true);
        const auto selectedSource = session.HandleNotifications(LR"({"version":1,"scope":"island-notifications","action":"snapshot"})");
        Check(selectedSource.has_value(), "selected source has a readable native snapshot");
        state = Json::parse(*selectedSource);
        Check(state["result"] == "snapshot" && state["saved"] == false && state["preferences"]["messagesQQ"] == true &&
            !state["preferences"].contains("messagesEnabled") && state["availability"] == "not-connected" &&
            !session.Running() && weatherConsumers.empty(), "saving a QQ source alone never implies an active receiver or enabled island");
        NoMessaging(state);
        Saved(session, "messagesQQ", false);
        Saved(session, "standEnabled", false); Saved(session, "waterIntervalMinutes", 15);
        Saved(session, "waterGoal", 20); Saved(session, "waterEnabled", true);
        Check(Notifications(session)["runtime"]["care"] == "island-off" && !session.Running() && weatherConsumers.empty(),
            "saving care preferences never implicitly enables the island");
        session.HandlePage(PageCommand::IslandEnable); session.HandlePage(PageCommand::IslandAutoHideOff);
        Check(session.Running() && Notifications(session)["runtime"]["care"] == "active", "explicit island enable starts saved care policy");
        HWND window = session.Handle(); const HWND foreground = GetForegroundWindow();
        Check(!Overlay(window), "idle island keeps its selected desktop layer");
        Advance(session, context, 14); Check(!Overlay(window), "no care reminder before the configured interval");
        const auto savedFile = files.values.at("notification-session-notifications.json");
        files.fail = true; state = Set(session, "waterIntervalMinutes", 240);
        Check(state["saved"] == false && state["error"] == "save" && state["preferences"]["waterIntervalMinutes"] == 15 &&
            files.values.at("notification-session-notifications.json") == savedFile, "failed preference write preserves the persisted interval");
        state = Set(session, "messagesQQ", true);
        Check(state["saved"] == false && state["preferences"]["messagesQQ"] == false,
            "failed source opt-in never configures a QQ receiver");
        const auto afterFailure = session.HandleNotifications(LR"({"version":1,"scope":"island-notifications","action":"snapshot"})");
        Check(afterFailure.has_value(), "failed opt-in remains readable through the snapshot command");
        const auto failureSnapshot = Json::parse(*afterFailure);
        Check(failureSnapshot["result"] == "snapshot" && failureSnapshot["saved"] == false &&
            failureSnapshot["availability"] == "not-connected" && failureSnapshot["preferences"] == state["preferences"],
            "snapshot preserves confirmed preferences and never turns a failed save into a listening claim");
        NoMessaging(failureSnapshot);
        Check(NotificationDispatchers().empty(), "a failed message opt-in cannot create a receiver dispatcher");
        NoMessaging(state); files.fail = false;
        Advance(session, context, 1);
        Check(Overlay(window) && GetForegroundWindow() == foreground, "confirmed care timer reaches a real native transient notice without activation");
        const auto beforeCareRead = files.values;
        Pump(180); ClickMiddle(window);
        Check(Overlay(window) && State(session)["expanded"] == true && GetForegroundWindow() == foreground,
            "care notification click opens its island detail without activating another window");
        Check(todoFinds == 0 && todoMutations == 0 && weatherSettings == 0 && files.values == beforeCareRead,
            "reading care details neither enters todo history nor opens settings or changes preferences");
        session.HandlePage(PageCommand::IslandCollapse);
        Check(!Overlay(window) && State(session)["expanded"] == false,
            "explicit collapse closes care details and restores the configured desktop layer");
        session.HandlePage(PageCommand::IslandExpand);
        SendMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), 0); Pump(180);
        Check(todoFinds == 0 && todoMutations == 0, "care notifications never enter todo lookup, history or mutations");
        session.HandlePage(PageCommand::IslandCollapse);
        Advance(session, context, 15); Check(Overlay(window), "next interval can display another transient notice");
        session.HandlePage(PageCommand::IslandDisable);
        state = Notifications(session);
        Check(!IsWindow(window) && !session.Running() && state["runtime"]["islandEnabled"] == false &&
            state["runtime"]["care"] == "island-off", "disabling the island clears the notice and reports island-off");
        Advance(session, context, 120);
        session.HandlePage(PageCommand::IslandEnable); window = session.Handle();
        Check(!Overlay(window), "reenabling never replays the old visible notice or missed intervals");
        Advance(session, context, 14); Check(!Overlay(window), "reenabled care starts a fresh full interval");
        Saved(session, "waterEnabled", false);

        Saved(session, "weatherSevere", false); Saved(session, "weatherTemperatureDrop", false);
        Saved(session, "weatherRain", true);
        state = Notifications(session);
        Check(!weatherConsumers.empty() && weatherConsumers.back() && state["runtime"]["weather"] == "waiting",
            "weather opt-in requests a shared consumer and waits for actual data");
        Check(State(session)["leftWidget"] == 0 && State(session)["rightWidget"] == 0,
            "weather notification opt-in does not select a weather widget");
        NoOtherWidgetWindow(); NoMessaging(state);
        context.weather.enabled = context.weather.available = true; context.weather.city = L"广州";
        context.weather.code = 0; context.weather.temperature = 24; context.weather.hours = 2;
        context.weather.hourly[0] = {L"12", 24, 0, true};
        context.weather.hourly[1] = {L"13", 23, 61, true};
        context.weatherAgeMs = 0; context.weatherRevision = 1;
        session.PollNotifications();
        Check(Notifications(session)["runtime"]["weather"] == "active" && Overlay(window),
            "fresh actual hourly weather reaches the native notification surface");
        const auto beforeWeatherRead = files.values;
        Pump(180); ClickMiddle(window);
        Check(Overlay(window) && State(session)["expanded"] == true && weatherSettings == 0 &&
            todoFinds == 0 && todoMutations == 0 && files.values == beforeWeatherRead,
            "weather notice click reads its island detail without settings, todo access or preference changes");
        session.HandlePage(PageCommand::IslandCollapse);
        Check(!Overlay(window) && State(session)["expanded"] == false && weatherSettings == 0,
            "explicit collapse closes weather details without opening weather settings");
        const auto consumerCalls = weatherConsumers.size();
        files.fail = true; state = Set(session, "weatherRain", false);
        Check(state["saved"] == false && state["preferences"]["weatherRain"] == true &&
            weatherConsumers.size() == consumerCalls && weatherConsumers.back(), "failed weather disable keeps the confirmed shared consumer");
        files.fail = false; Saved(session, "weatherRain", false);
        Check(!weatherConsumers.back() && Notifications(session)["runtime"]["weather"] == "off" && !Overlay(window),
            "successful weather disable releases its consumer and clears pending notices");
        Saved(session, "weatherRain", true);
        Check(weatherConsumers.back(), "weather consumer can be enabled again");
        session.HandlePage(PageCommand::IslandDisable);
        Check(!weatherConsumers.back() && Notifications(session)["runtime"]["weather"] == "island-off",
            "island disable releases weather consumption even with the saved opt-in");
        Saved(session, "weatherRain", false);
        Saved(session, "waterEnabled", false); Saved(session, "standEnabled", false);
        Saved(session, "sleepEnabled", false);
        Saved(session, "offWorkTime", "18:00"); Saved(session, "offWorkEnabled", true);
        context.minuteOfDay = 17 * 60 + 59;
        session.HandlePage(PageCommand::IslandEnable); window = session.Handle();
        Check(!Overlay(window) && Notifications(session)["preferences"]["offWorkEnabled"] == true,
            "confirmed work reminder waits for its configured time on the enabled island");
        Advance(session, context, 1);
        Check(Overlay(window) && defaultVoiceCalls == 0, "configured default end-of-work time reaches the native surface silently");
        const auto beforeWorkRead = files.values;
        Pump(180); ClickMiddle(window);
        Check(Overlay(window) && State(session)["expanded"] == true && files.values == beforeWorkRead &&
            todoFinds == 0 && todoMutations == 0,
            "work reminder opens island details without mutating settings or todos");
        NoMessaging(Notifications(session));
        session.HandlePage(PageCommand::IslandCollapse);
        Advance(session, context, 1);
        Check(!Overlay(window), "work reminder is not replayed on subsequent polls that day");
        session.HandlePage(PageCommand::IslandDisable);
        session.Shutdown(); session.PollNotifications();
        Check(!session.Running() && !session.HandleNotifications(LR"({"version":1,"scope":"island-notifications","action":"snapshot"})"),
            "shutdown cannot restart notification delivery");
    }
    Check(defaultVoiceCalls == 0, "ordinary care, weather and default work reminders never request voice playback");
    CheckSquidwardPresentation(policy);
    CheckNotificationDispatcher();
    CheckReminderHistory();
    layer::Stop(); layer::contextReader = {}; CoUninitialize();
}
} // namespace
int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto name = L"LumeIslandNotificationSessionTest-" + std::to_wstring(GetCurrentProcessId());
    const HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    Check(desktop != nullptr, "create private desktop without switching user input");
    std::thread worker([&] {
        Check(SetThreadDesktop(desktop) != FALSE, "bind the test thread to the private desktop");
        Gdiplus::GdiplusStartupInput input; ULONG_PTR token = 0;
        Check(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok, "initialize isolated drawing");
        Scenario(); Gdiplus::GdiplusShutdown(token);
    });
    worker.join(); Check(CloseDesktop(desktop) != FALSE, "release private desktop");
    std::cout << "ISLAND_NOTIFICATION_SESSION_PASS: persisted policy, native transient delivery, weather consumer, rollback and shutdown\n";
}
