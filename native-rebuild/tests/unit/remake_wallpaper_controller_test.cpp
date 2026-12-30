#include "apps/settings-shell/wallpaper/wallpaper_controller.h"
#include "apps/settings-shell/wallpaper/wallpaper_topics.h"
#include "apps/shell/account_session.h"
#include "core/account/backend.h"
#include "core/wallpaper/library.h"
#include "platform/windows/wallpaper/download.h"
#include "tests/unit/support/wallpaper_engagement_fixture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace lume::wallpaper;
using lume::remake::WallpaperController;

void Expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class Predicate>
void Wait(Predicate ready, const char* message) {
    const auto until = GetTickCount64() + 5000;
    while (!ready()) {
        if (GetTickCount64() >= until) throw std::runtime_error(message);
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

// No network or desktop operations run in this fixture.
CatalogItem Item(std::string id, bool image) {
    return {id, id, image ? MediaKind::Image : MediaKind::Video,
        "https://static.lumedesktop.com/lume/" + id + ".jpg",
        "https://static.lumedesktop.com/lume/" + id + (image ? ".jpg" : ".mp4"),
        1920, 1080, 100, std::string(64, 'a')};
}

void NoPreviousLibrary(const fs::path& area) {
    const auto program = area / "program";
    const auto local = area / "appdata" / "Lume";
    const auto current = area / "appdata" / "LumeRemake" / "Settings" / "Wallpapers";
    fs::create_directories(program);
    fs::create_directories(current);
    std::ofstream(current / "library.json") << R"({"version":1,"items":[]})";
    // A stale automatic Data registration resolves to the per-user path.
    // Neither the old profile nor either of the old libraries need exist.
    const lume::remake::LegacyWallpaperPaths paths{local,program,local};
    unsigned authorizations = 0;
    WallpaperController controller([](bool,const CatalogCursor&,const std::atomic<bool>&) {
        return CatalogResult{{Item("direct",true),Item("apply",true)}, {}, true,false};
    });
    Expect(controller.Initialize(GetModuleHandleW(nullptr),nullptr,current.u8string(),
        [&]() -> lume::shell::AccountSession* { ++authorizations; return nullptr; }, {}, {}, paths),
        "open the new library without a previous profile");
    const auto& state = controller.State();
    Expect(controller.Open(false,true),"open the image catalog");
    Wait([&]{return state.hasImages && !controller.HasWork();},"load the image catalog");
    Expect(state.error.empty() && state.items.size()==2,"no spurious old storage banner");
    Expect(controller.Download("direct"),"click Download");
    Wait([&]{return authorizations==1 && !controller.HasWork();},"Download reaches authorization");
    Expect(state.error=="WALLPAPER_DOWNLOAD_AUTHORIZATION","the isolated account stops the transfer");
    Expect(controller.Apply("apply",0),"click Download and apply");
    Wait([&]{return authorizations==2 && !controller.HasWork();},"Download and apply reaches authorization");
    Expect(state.error=="WALLPAPER_DOWNLOAD_AUTHORIZATION" && !fs::exists(program/"Data") &&
        !fs::exists(program/"Wallpapers") && !fs::exists(local),"both actions leave the old locations untouched");
    controller.Shutdown();
}

void RetainedFrames(const fs::path& area) {
    const auto root=area/"program"/"Wallpapers";
    lume::remake::LegacyWallpaperPaths paths;
    paths.frameRoot=area/L"用户"/"Wallpapers"/"frames";
    fs::create_directories(root/"frames");
    std::ofstream(root/"preferences.json")<<R"({"version":1,"pauseFullscreen":false,"displays":[]})";
    std::ofstream(root/"frames"/"frames.json")<<R"({"9":{"key":"unrelated"}})";
    WallpaperController controller([](bool,const CatalogCursor&,const std::atomic<bool>&) {
        return CatalogResult{{},"offline"};
    });
    const auto start=[&] {
        return controller.Initialize(GetModuleHandleW(nullptr),nullptr,root.u8string(),{},{},{},paths);
    };
    Expect(start()&&!fs::exists(root/"media")&&!fs::exists(paths.frameRoot),
        "unrelated frame metadata beside relocated media must not start desktop restoration");
    fs::create_directories(paths.frameRoot);
    std::ofstream(paths.frameRoot/"frames.json")<<R"({"1":{"key":"saved|cover"}})";
    Expect(start()&&fs::is_directory(root/"media"),
        "pending restoration in the retained folder starts the isolated session with the new media root");
    controller.Shutdown();
}

void LegacyWallpaperChoice(const fs::path& area) {
    using Paths = lume::remake::LegacyWallpaperPaths;
    const Paths paths{area / "Data", area / "program", area / "Lume"};
    const auto current = area / "current", custom = area / L"我的壁纸";
    const auto config = paths.settings / "application-settings.json";
    const auto backup = paths.settings / "application-settings.json.bak";
    const auto preferred = [&] { return Paths::Preferred(paths.settings); };
    Expect(preferred() == fs::path{} && !fs::exists(paths.settings),
        "no previous profile means automatic storage without creating a profile");
    fs::create_directories(paths.settings);
    fs::create_directory(custom);
    lume::application_settings::Preferences settings;
    settings.wallpaperDirectory = custom.u8string();
    std::ofstream(config) << lume::application_settings::EncodePreferences(settings);
    Expect(preferred() == custom && paths.Find(current) == std::string{} && fs::is_empty(custom),
        "retain an explicit empty download directory even before the first manifest");

    const auto installed = paths.program / "Wallpapers";
    fs::create_directories(installed);
    std::ofstream(installed / "library.json") << R"({"version":1,"items":[]})";
    fs::rename(custom, area / "offline");
    Expect(preferred() == custom && !paths.Find(current) && !fs::exists(custom),
        "retain the offline choice without falling back to a different library");
    fs::rename(area / "offline", custom);
    std::ofstream(custom / "library.json") << R"({"version":1,"items":[]})";
    fs::rename(config, backup);
    Expect(preferred() == custom && paths.Find(current) == custom.u8string() && !fs::exists(config),
        "read a valid settings backup without restoring files in the original profile");
    std::ofstream(config) << "{";
    Expect(preferred() == custom && paths.Find(current) == custom.u8string() && fs::file_size(config) == 1,
        "a truncated primary allows a valid backup to supply the selected folder");
    settings.wallpaperDirectory.clear();
    std::ofstream(config) << lume::application_settings::EncodePreferences(settings);
    Expect(preferred() == fs::path{} && paths.Find(current) == installed.u8string(),
        "an explicit reset to the default wins over an older custom path in the backup");
    auto moved = paths;
    moved.previousProgram = area / "original-install";
    const auto previous = moved.previousProgram / "Wallpapers";
    fs::create_directories(previous);
    std::ofstream(previous / "library.json") << R"({"version":1,"items":[]})";
    Expect(moved.Find(current) == previous.u8string(), "the old installation library survives a manual relocation");
    settings.wallpaperDirectory = custom.u8string();
    std::ofstream(config) << lume::application_settings::EncodePreferences(settings);
    Expect(moved.Find(current) == custom.u8string(), "a custom library still overrides the previous installation");
    fs::remove(config);
    fs::create_directory(config);
    Expect(!preferred() && !paths.Find(current),
        "an unreadable primary must not redirect storage to the backup or the installation");
}

void ProtectDownload(const fs::path& root, CatalogItem item, const std::string& body) {
    Library library(root.u8string());
    Expect(library.Load().ok,"load fixture library");
    fs::create_directories(root/"media");
    const auto file=root/"media"/(item.id+".apk");
    std::string error;
    auto writer=lume::platform::windows::wallpaper::MakeProtectedWriterFactory(root.u8string())(
        file.u8string(),error);
    Expect(writer&&writer->Append(reinterpret_cast<const std::uint8_t*>(body.data()),body.size(),error)&&
        writer->Finish(error),"protect offline fixture");
    writer.reset();
    item.sizeBytes=body.size();
    Expect(library.RegisterDownload(item,file.u8string()).ok,"register protected download");
}

void DownloadedOriginals(const fs::path& area) {
    namespace net = lume::platform::windows::wallpaper;
    const lume::remake::LegacyWallpaperPaths paths{area/"Data",area/"program",area/"Lume"};
    const auto current = area/"current", previous = paths.program/"Wallpapers";
    const auto bitmap = [](char gray) {
        constexpr DWORD pixels=128*256*3;
        const BITMAPFILEHEADER file{0x4d42,pixels+54,0,0,54};
        const BITMAPINFOHEADER info{sizeof(BITMAPINFOHEADER),128,256,1,24,BI_RGB,pixels,0,0,0,0};
        std::string bytes(reinterpret_cast<const char*>(&file),sizeof file);
        bytes.append(reinterpret_cast<const char*>(&info),sizeof info);
        return bytes.append(pixels,gray);
    };
    // Keep the fixture ID and metadata hash identical to exercise cache isolation
    // when a missing new file makes the gallery fall back to the previous store.
    const auto image = Item("overlap",true);
    ProtectDownload(current,image,bitmap(45));
    ProtectDownload(previous,image,bitmap(110));
    ProtectDownload(current,Item("missing",true),bitmap(55));
    fs::remove(current/"media"/"missing.apk");
    const auto project = [&] {
        WallpaperController controller([](bool,const CatalogCursor&,const std::atomic<bool>&) {
            return CatalogResult{{Item("overlap",true),Item("remote",true)}, {}, true,false};
        });
        Expect(controller.Initialize(GetModuleHandleW(nullptr),nullptr,current.u8string(),{},{},{},paths) &&
               controller.Open(false,true),"open a fixture catalog over both libraries");
        const auto& state=controller.State();
        Wait([&]{return state.hasImages&&!controller.HasWork();},"project the downloaded originals");
        const auto find = [&](const std::string& id) -> const lume::remake::WallpaperItem& {
            const auto row=std::find_if(state.items.begin(),state.items.end(),[&](const auto& item){return item.id==id;});
            Expect(row!=state.items.end(),"missing projected wallpaper");
            return *row;
        };
        const auto& selected=find("overlap");
        Expect(selected.inCatalog && selected.downloaded && selected.openOriginal && !selected.originalKey.empty() &&
               selected.originalKey.find_first_of(":/\\")==std::string::npos && selected.thumbnail==image.thumbnailUrl,
               "the local preview uses a non-path cache key and leaves the gallery cover unchanged");
        Expect(find("missing").missing && !find("missing").openOriginal && find("missing").originalKey.empty() &&
               !find("remote").downloaded && !find("remote").openOriginal && find("remote").originalKey.empty(),
               "missing files and catalog-only items have no local reader");
        return selected;
    };
    const auto read = [](const auto& card, const std::string& expected) {
        // The page can hand a job to a worker and close before it opens the file.
        std::async(std::launch::async,[open=card.openOriginal,&expected] {
            auto source=open();
            std::string bytes(expected.size(),'\0'),error;
            std::size_t count=0;
            Expect(source.bytes==expected.size() && source.read &&
                   source.read(0,bytes.data(),bytes.size(),count) && count==expected.size() && bytes==expected,
                   "read original bytes from the selected store after its session closes");
            net::StaticImage decoded;
            Expect(net::LoadStaticImage(L"",&source,128,256,false,nullptr,decoded,error)==net::StaticImageLoad::Loaded &&
                   decoded.sourceWidth==128 && decoded.sourceHeight==256 && decoded.pixels.size()==128*256,
                   "decode original dimensions from a seekable protected source");
        }).get();
    };
    const auto primary=project();
    read(primary,bitmap(45));
    fs::rename(current/"media"/"overlap.apk",current/"media"/"overlap.offline");
    Expect(!std::async(std::launch::async,primary.openOriginal).get().read,
           "a retained factory does not keep the file open or return stale pixels");
    const auto fallback=project();
    Expect(primary.originalKey!=fallback.originalKey,"switching library invalidates the original preview");
    read(fallback,bitmap(110));
}

void LegacyMedia(const fs::path& area) {
    const auto current = area / "current";
    const auto custom = area / L"自选目录";
    const lume::remake::LegacyWallpaperPaths paths{area / "Data",area / "program",area / "Lume"};
    const auto installed = paths.program / "Wallpapers", historical = paths.localData / "Wallpapers";
    const auto snapshot = [](const fs::path& file) {
        std::ifstream stream(file,std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>());
    };
    const auto protect = [](const fs::path& root, const std::string& id, const std::string& body) {
        auto item=Item(id,false);
        item.title=body;
        ProtectDownload(root,item,body);
    };
    Expect(paths.Find(current)==std::string{}&&!fs::exists(paths.program)&&!fs::exists(paths.localData),
        "fresh install discovery leaves all folders alone");
    protect(historical,"historical","legacy");
    fs::rename(historical/"library.json",historical/"library.json.bak");
    Expect(paths.Find(current)==historical.u8string()&&!fs::exists(current),
        "discover historical backup without moving it or creating the first-run target");
    Expect(paths.Find(historical)==std::string{},"never attach the active library twice");
    protect(current,"overlap","new");
    protect(installed,"installed","old");
    Expect(paths.Find(current)==installed.u8string(),"program library takes priority over historical fallback");
    fs::create_directories(paths.settings);
    lume::application_settings::Preferences preferences;
    preferences.wallpaperDirectory=custom.u8string();
    const auto config=paths.settings/"application-settings.json";
    std::ofstream(config)<<lume::application_settings::EncodePreferences(preferences);
    protect(custom,"overlap","previous");
    protect(custom,"saved","video");
    const auto photo=area/"local.bmp";
    std::ofstream(photo)<<"BM";
    Library prior(custom.u8string());
    Expect(prior.Load().ok,"open previous library");
    const auto imported=prior.ImportLocal(photo.u8string());
    Expect(imported.ok&&paths.Find(current)==custom.u8string(),"custom wallpaper directory wins");
    std::ofstream(custom/"preferences.json") <<
        R"({"version":1,"pauseFullscreen":true,"displays":[{"display":"1","wallpaperId":"saved","paused":false,"volume":75,"fit":"contain"}]})";
    std::ofstream(custom/"favorites.json")<<R"({"version":1,"ids":[")"<<imported.id<<R"("]})";
    const auto manifest=snapshot(custom/"library.json"), original=snapshot(current/"library.json");
    const auto oldKey=snapshot(custom/"cache-key.bin"), oldPlayback=snapshot(custom/"preferences.json");
    const auto retiredFavorites=snapshot(custom/"favorites.json");
    unsigned admissions=0;
    WallpaperController controller([](bool,const CatalogCursor&,const std::atomic<bool>&) {
        return CatalogResult{{Item("saved",false)}, {}, false,true};
    });
    const auto& state=controller.State();
    const auto open=[&] {
        Expect(controller.Initialize(GetModuleHandleW(nullptr),nullptr,current.u8string(),
            [&]() -> lume::shell::AccountSession* { ++admissions; return nullptr; }, {}, {}, paths),
            "initialize with a previous media source");
        Expect(!controller.HasWork(),"old playback preferences never start a player");
        Expect(controller.Open(true),"open offline collection");
        Wait([&]{return state.itemsVersion&&!controller.HasWork();},"load both library projections");
    };
    open();
    Expect(std::all_of(state.items.begin(),state.items.end(),[](const auto& item){
        return !item.openOriginal && item.originalKey.empty();
    }),"protected videos and imported photos keep their original preview routes");
    Expect(state.items.size()==3&&state.items.front().title==L"new"&&
        std::all_of(state.items.begin(),state.items.end(),[](const auto& item){
            return item.inLibrary&&item.downloaded&&!item.favorite;
        })&&state.items.back().id==imported.id&&fs::u8path(state.items.back().thumbnail)==fs::u8path(imported.path)&&
        std::none_of(state.displays.begin(),state.displays.end(),[](const auto& d){return !d.wallpaperId.empty();}),
        "new copy wins duplicate IDs; old media appear without old settings or favorites");
    std::atomic<int> preview{0};
    Expect(controller.PreviewVideo("saved",[&](std::wstring,auto openStream){
        std::atomic<bool> cancel{false};
        auto* stream=openStream?openStream(cancel):nullptr;
        char data[5]{};
        ULONG count=0;
        const bool ok=stream&&SUCCEEDED(stream->Read(data,5,&count))&&count==5&&std::string(data,5)=="video";
        if(stream)stream->Release();
        preview=ok?1:-1;
    }),"request encrypted legacy preview");
    Wait([&]{return preview.load()!=0;},"preview completed");
    Expect(preview==1,"preview uses the previous library's DPAPI key");
    Expect(controller.ToggleFavorite(imported.id)&&state.items.back().favorite,
        "a user may like an imported legacy photo in the new library");
    Expect(controller.Remove("saved"),"remove previous item from new collection");
    Wait([&]{return state.items.size()==2&&!controller.HasWork();},"hide previous item");
    controller.Shutdown();
    open();
    Expect(state.items.size()==2&&state.items.back().favorite&&controller.ToggleFavorite(imported.id)&&!state.items.back().favorite,
        "cancel a new local favorite after restart");
    Expect(state.items.size()==2&&controller.Download("saved"),"a hidden item stays hidden until requested");
    Wait([&]{return state.items.size()==3&&!controller.HasWork();},"reuse existing download without admission");
    controller.Shutdown();
    open();
    Expect(state.items.size()==3&&!state.items.back().favorite&&snapshot(custom/"favorites.json")==retiredFavorites,
        "a retired local favorites file cannot revive a cancelled favorite");
    controller.Shutdown();
    Expect(!admissions&&snapshot(custom/"library.json")==manifest&&snapshot(current/"library.json")==original&&
        snapshot(custom/"cache-key.bin")==oldKey&&snapshot(custom/"preferences.json")==oldPlayback&&
        !fs::exists(current/"preferences.json")&&fs::exists(custom/"media"/"saved.apk"),
        "no legacy writes, automatic desktop changes, duplicate charges or primary manifest replacement");

    // Disconnected user-selected storage can return without restarting the app.
    const auto device=area/"device";
    preferences.wallpaperDirectory=device.u8string();
    std::ofstream(config)<<lume::application_settings::EncodePreferences(preferences);
    open();
    Expect(state.items.size()==1&&controller.EnsureCatalog(false),"new content survives a detached old drive");
    Wait([&]{return state.hasVideos&&!controller.HasWork();},"load cloud row while drive is offline");
    Expect(controller.Download("saved"),"request previous download with old drive unavailable");
    Wait([&]{return state.error=="WALLPAPER_LEGACY_STORAGE_UNAVAILABLE"&&!controller.HasWork();},"do not re-authorize offline media");
    Expect(!admissions&&!fs::exists(device),"never create an empty old library");
    protect(device,"saved","reconnected");
    Expect(controller.Download("saved"),"retry after reconnect");
    Wait([&]{return state.error.empty()&&!controller.HasWork()&&std::any_of(state.items.begin(),state.items.end(),
        [](const auto& row){return row.id=="saved"&&row.downloaded;});},"reload returning drive");
    const auto detached=area/"detached";
    fs::rename(device,detached);
    Expect(controller.Download("saved"),"a previously attached drive disappeared");
    Wait([&]{return state.error=="WALLPAPER_LEGACY_STORAGE_UNAVAILABLE"&&!controller.HasWork();},
        "a detached source cannot trigger another grant");
    controller.Close();
    fs::rename(detached,device);
    Expect(controller.Open(true),"reopen gallery after reconnect");
    Wait([&]{return state.error.empty()&&!controller.HasWork()&&std::any_of(state.items.begin(),state.items.end(),
        [](const auto& row){return row.id=="saved"&&row.downloaded;});},"reopening retries the original source");
    Expect(!admissions,"no billable attempt after recovery");
    Expect(controller.EnsureCatalog(false),"obtain the official repair source");
    Wait([&]{return state.hasVideos&&!controller.HasWork();},"load the repair catalog");
    fs::rename(device/"media"/"saved.apk",device/"media"/"saved.offline");
    Expect(controller.Download("saved"),"request replacement for a missing download on a connected drive");
    Wait([&]{return admissions==1&&!controller.HasWork();},
        "an explicit repair reaches authorization once; no network request in the fixture");
    controller.Shutdown();
}

void Exercise(const fs::path& area) {
    const auto root = area / L"壁纸";
    std::atomic<unsigned> videos{0}, images{0};
    std::atomic<bool> blockVideo{true}, blockImages{false}, offline{false};
    WallpaperController controller([&](bool image, const CatalogCursor&, const std::atomic<bool>& cancel) {
        ++(image ? images : videos);
        while (!cancel && (image ? blockImages : blockVideo)) Sleep(2);
        if (cancel || offline) return CatalogResult{{}, "fixture-offline"};
        if (image) return CatalogResult{{Item("sea", true), Item("static-movie-2062", true)}, {}, true, false};
        return CatalogResult{{Item("forest", false)}, {}, false, true};
    });
    const auto& state = controller.State();
    unsigned admissions = 0;
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, root.u8string(),
        [&]() -> lume::shell::AccountSession* { ++admissions; return nullptr; }, {}),
        "initialize isolated controller");
    Expect(!controller.HasWork() && !fs::exists(root), "unused page creates no working directory");
    const auto close = [&] {
        controller.Close();
        Wait([&] { return !controller.HasWork(); }, "background work finishes after leaving");
        controller.ReleaseIdle();
        Expect(state.items.empty(), "leaving the page releases its projection");
    };

    Expect(controller.Open(true), "open my wallpapers first");
    Wait([&] { return state.itemsVersion && !controller.HasWork(); }, "load empty library");
    Expect(!videos && !images && !state.loading, "my wallpapers needs no network");
    Expect(controller.EnsureCatalog(false), "request video catalog");
    Wait([&] { return videos == 1 && state.loading; }, "start video fetch");
    Expect(!images, "first library visit skips static images");
    controller.EnsureCatalog(true);
    controller.EnsureCatalog(true);
    blockVideo = false;
    Wait([&] { return state.hasImages && state.hasVideos && !controller.HasWork(); }, "finish queued request");
    Expect(videos == 1 && images == 1 && state.items.size() == 3 && state.items.front().video,
        "coalesce requests across type switches and keep videos first");
    using Topic = lume::remake::WallpaperTopic;
    const auto& game = state.items.back();
    Expect(game.title == L"光环" && lume::remake::WallpaperMatches(game,Topic::Games,L"光环") &&
        lume::remake::WallpaperMatches(game,Topic::All,L"遊戲影視") &&
        !lume::remake::WallpaperMatches(game,Topic::Space,L"光环"),
        "corrected titles and localized category filters agree");
    lume::remake::WallpaperItem card;
    card.id = "static-movie-0003";
    card.title = L"电影";
    card.official = true;
    Expect(lume::remake::WallpaperMatches(card,Topic::Anime,L"动漫卡通"),
        "a reviewed animated work overrides a generic movie collection and title");
    card.official = false;
    card.id = "imported";
    card.title = L"林间雨雪";
    Expect(lume::remake::WallpaperMatches(card,Topic::Nature,L"唯美风景"),
        "forest and weather no longer need separate filters");
    Expect(controller.ToggleFavorite("sea"), "favorite without downloading");
    Expect(controller.Refresh(false), "explicit video refresh");
    Wait([&] { return videos == 2 && !controller.HasWork(); }, "finish explicit refresh");
    Expect(images == 1 && state.items.front().video && state.items[1].favorite,
        "refresh only the active type without losing favorites");
    close();

    Expect(controller.Open(true), "reopen my wallpapers");
    Wait([&] { return !state.items.empty() && !controller.HasWork(); }, "restore favorite from disk");
    Expect(state.items.size() == 1 && state.items.front().id == "sea" && state.items.front().favorite &&
        !state.items.front().downloaded && !state.hasImages && !state.hasVideos && videos == 2 && images == 1,
        "keep just the undownloaded favorite without requesting either catalog");
    const auto version = state.itemsVersion;
    Expect(controller.Download("sea"), "download from cached favorite");
    Wait([&] { return state.error == "WALLPAPER_DOWNLOAD_AUTHORIZATION"; }, "reject without an account");
    Expect(admissions == 1 && state.itemsVersion == version, "download status leaves the grid intact");
    Expect(controller.ToggleFavorite("sea"), "remove favorite");
    close();

    Expect(controller.Open(), "open with warm cache");
    Wait([&] { return state.hasVideos && !controller.HasWork(); }, "read cached videos");
    Expect(state.items.size() == 1 && !state.hasImages && videos == 2 && images == 1,
        "fresh videos need neither network nor static metadata");
    fs::last_write_time(root / "images" / "catalog-cache.json",
        fs::file_time_type::clock::now() - std::chrono::hours(25));
    blockImages = true;
    offline = true;
    controller.EnsureCatalog(true);
    Wait([&] { return state.hasImages && state.loading && images == 2; }, "show stale cache while refreshing");
    blockImages = false;
    Wait([&] { return state.catalogError == "WALLPAPER_CATALOG_OFFLINE" && !controller.HasWork(); },
        "retain usable cache on refresh failure");
    Expect(state.items.size() == 3 && state.items.front().video && videos == 2,
        "static refresh does not move or refetch videos");

    const auto source = area / L"导入.bmp";
    const auto video = area / L"星空.mp4";
    Expect(!controller.Import(), "a suppressed chooser must not report an import");
    std::ofstream(source, std::ios::binary) << "BM";
    std::ofstream(video, std::ios::binary) << "video fixture";
    Expect(controller.Import({source.wstring(), source.wstring(), video.wstring()}), "submit image, duplicate path and video");
    close();
    Expect(controller.Open(true), "open local library after background import");
    Wait([&] { return !state.items.empty() && !controller.HasWork(); }, "read managed import");
    const auto local = state.items.front();
    const auto copy = fs::u8path(local.thumbnail);
    Expect(state.items.size() == 2 && local.inLibrary && local.downloaded && !local.official && !local.video && local.title == L"导入" &&
        copy.parent_path() == root / "media" && fs::exists(copy), "deduplicate and project the owned import");
    const auto clip = state.items.back();
    Expect(clip.inLibrary && clip.downloaded && !clip.official && clip.video && clip.title == L"星空",
        "imported videos are available in downloads after reopening");
    controller.Close();
    Expect(controller.OpenPanel(2,0,30),"open downloaded wallpapers in the top bar");
    Wait([&]{return state.items.size()==2&&!controller.HasWork();},"load local wallpapers without network");
    Expect(videos==2&&images==2&&std::all_of(state.items.begin(),state.items.end(),
        [](const auto& row){return row.inLibrary&&row.downloaded&&!row.missing;}),"mine uses existing downloaded files only");
    Expect(controller.Open(true),"rejoin library");
    controller.ClosePanel();
    Expect(controller.Remove(clip.id), "remove managed video");
    Wait([&] { return state.items.size() == 1 && !controller.HasWork(); }, "remove video from library");
    Expect(controller.Remove(local.id), "remove managed import");
    Wait([&] { return state.items.empty() && !controller.HasWork(); }, "remove import from library");
    Expect(fs::exists(source) && fs::exists(video) && !fs::exists(copy) && videos == 2 && images == 2,
        "local actions preserve originals and never access catalogs");
}

void Featured(const fs::path& area) {
    std::atomic<unsigned> requests{0};
    bool offline=false;
    auto selected=Item("selected",true);
    selected.category="nature";
    WallpaperController controller([](bool images,const CatalogCursor&,const std::atomic<bool>&) {
        return images?CatalogResult{{Item("ordinary",true)}, {},true,false}:
            CatalogResult{{Item("ordinary-video",false)}, {},false,true};
    },[&](const std::atomic<bool>&) {
        ++requests;
        return offline?CatalogResult{{},"offline"}:
            CatalogResult{{selected,Item("selected-video",false)}, {},true,true};
    });
    Expect(controller.Initialize(GetModuleHandleW(nullptr),nullptr,(area/"featured").u8string(),{},{}),"featured init");
    const auto& state=controller.State();
    Expect(controller.OpenPanel(0,9,12),"featured opens");
    Wait([&]{return state.hasFeatured&&!controller.HasWork();},"featured arrives");
    Expect(state.items.size()==2&&state.items[0].featuredRank==1&&state.items[1].featuredRank==2&&
        lume::remake::TopicOf(state.items[0])==lume::remake::WallpaperTopic::Nature,"featured order and explicit category");
    controller.EnsureCatalog(true);
    Wait([&]{return state.hasImages&&!controller.HasWork();},"ordinary arrives beside featured");
    Expect(state.items.size()==3&&state.items.front().featuredRank==0,"ordinary upload is excluded from featured");
    selected.title="new selection";
    controller.EnsureFeatured(true);
    Wait([&]{return requests==2&&!controller.HasWork();},"published selection refreshes");
    Expect(state.items[1].title==L"new selection","new featured content replaces cached title");
    offline=true;controller.EnsureFeatured(true);
    Wait([&]{return requests==3&&!controller.HasWork();},"offline refresh finishes");
    Expect(state.hasFeatured&&!state.featuredError.empty()&&state.items[1].title==L"new selection","offline keeps curated cache");
    controller.ClosePanel();controller.ReleaseIdle();
    Expect(controller.OpenPanel(0,9,12),"reopen featured");
    Wait([&]{return state.hasFeatured&&!controller.HasWork();},"featured cache restores");
    Expect(state.items.size()==2&&state.items[0].category=="nature","offline cache preserves category and selection");
    controller.Shutdown();
}
// The gallery asks for all three feeds in the same frame. Hold featured until
// the actor has seen both ordinary requests and the topic change behind them.
void GalleryFeeds(const fs::path& area) {
    using Topic = lume::remake::WallpaperTopic;
    const auto root = area / "gallery-feeds";
    std::atomic<unsigned> featured{0}, videos{0}, images{0};
    std::atomic<bool> hold{true};
    WallpaperController controller([&](bool image, const CatalogCursor&, const std::atomic<bool>&) {
        ++(image ? images : videos);
        if (image) return CatalogResult{{Item("static-dark-aesthetic-13165",true),Item("static-car-26944",true)}, {},true,false};
        return CatalogResult{{Item("gtr-in-rain",false)}, {},false,true};
    },[&](const std::atomic<bool>& cancel) {
        ++featured;
        while (hold && !cancel) Sleep(2);
        return CatalogResult{{Item("featured",true)}, {},true,true};
    });
    Expect(controller.Initialize(GetModuleHandleW(nullptr),nullptr,root.u8string(),{},{}),"gallery feeds init");
    const auto& state = controller.State();
    const auto request = [&](bool refresh, Topic topic) {
        hold = true;
        const auto n = featured.load();
        Expect(controller.EnsureFeatured(refresh),"start gallery featured");
        Wait([&]{return featured > n && state.featuredLoading;},"featured worker is active");
        for (bool image : {false,true}) {
            if (refresh) controller.Refresh(image);
            else controller.EnsureCatalog(image);
        }
        controller.SelectTopic(static_cast<unsigned>(topic));
        Wait([&]{return state.selectedTopic == static_cast<unsigned>(topic);},"actor saw both catalog requests");
        hold = false;
        Wait([&]{return state.hasFeatured && !state.loading && !controller.HasWork();},"gallery feeds finish");
        const auto count = [&](Topic key) {
            return std::count_if(state.items.begin(),state.items.end(),[&](const auto& item) {
                return item.inCatalog && lume::remake::TopicOf(item)==key;
            });
        };
        std::cout << "gallery: featured=" << featured << " videos=" << videos << " images=" << images
                  << " cars=" << count(Topic::Cars) << " people=" << count(Topic::People) << '\n';
        Expect(state.hasVideos && state.hasImages && count(Topic::Cars)==2 && count(Topic::People)==1,
               "gallery must include static cars and people while featured and videos load");
    };
    Expect(controller.Open(true),"open gallery locally");
    request(false,Topic::People);
    Expect(videos==1 && images==1,"cold start requests each stream once");
    request(true,Topic::Cars);
    Expect(videos==2 && images==2,"refresh keeps both streams");
    controller.Close();
    controller.ReleaseIdle();
    fs::last_write_time(root/"images"/"catalog-cache.json",fs::file_time_type::clock::now()-std::chrono::minutes(10));
    Expect(controller.Open(true),"reopen gallery with warm video cache");
    request(false,Topic::People);
    Expect(videos==2 && images==3,"fresh videos must not strand a pending stale image refresh");
    controller.Shutdown();
}

void Paging(const fs::path& area) {
    std::atomic<unsigned> requests{0};
    std::atomic<bool> changed{false},offline{false};
    const std::string oldTag = "\"image-v1\"", newTag = "\"image-v2\"";
    WallpaperController controller([&](bool images, const CatalogCursor& start, const std::atomic<bool>&) {
        ++requests;
        if (!images) return CatalogResult{{}, "unexpected-video"};
        if (offline) return CatalogResult{{}, "fixture-offline"};
        if (!start.offset && start.etag.empty()) {
            if (changed) return CatalogResult{{Item("green", true)}, {}, true, false, {newTag, 80, 180}};
            return CatalogResult{{Item("blue", true)}, {}, true, false, {oldTag, 100, 300}};
        }
        if (start.etag == oldTag && start.offset == 100)
            return CatalogResult{{Item("blue", true), Item("red", true)}, {}, true, false, {oldTag, 200, 300}};
        if (start.etag == oldTag && start.offset == 200 && changed)
            return CatalogResult{{}, "WALLPAPER_CATALOG_CHANGED"};
        if (start.etag == newTag && start.offset == 80)
            return CatalogResult{{Item("brown", true)}, {}, true, false, {newTag, 180, 180}};
        return CatalogResult{{}, "unexpected-cursor"};
    });
    unsigned admissions = 0;
    const auto& state = controller.State();
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, (area / "pages").u8string(),
        [&]() -> lume::shell::AccountSession* { ++admissions; return nullptr; }, {}), "initialize paging");
    const auto close = [&] {
        controller.Close();
        Wait([&] { return !controller.HasWork(); }, "finish outstanding catalog jobs");
        controller.ReleaseIdle();
    };
    Expect(controller.Open(false, true), "open directly on static images");
    Wait([&] { return !controller.HasWork() && state.moreImages; }, "load just the first image range");
    Expect(requests == 1 && !state.hasVideos && state.items.size() == 1, "no speculative continuation");
    Expect(controller.LoadMore(true) && !controller.LoadMore(true), "coalesce repeated end-of-grid events");
    Wait([&] { return !state.loading && !controller.HasWork() && state.items.size() == 2; }, "merge second page");
    Expect(requests == 2 && state.items.back().id == "red" && state.moreImages, "skip repeated IDs across ranges");
    controller.ToggleFavorite("red");
    controller.Refresh(true);
    Wait([&] { return requests == 3 && !state.loading && !controller.HasWork(); }, "refresh first range only");
    Expect(state.items.size() == 2 && state.items.back().favorite, "same tag preserves later pages");
    close();

    controller.Open(false, true);
    Wait([&] { return !controller.HasWork() && state.moreImages && state.items.size() == 2; }, "restore cursor");
    Expect(requests == 3 && state.items.front().id == "blue", "warm cache preserves order without transfer");
    changed = true;
    controller.LoadMore(true);
    Wait([&] { return requests == 5 && !state.loading && !controller.HasWork(); }, "restart once on changed tag");
    Expect(state.items.size() == 2 && state.items.front().id == "green" && state.items.back().id == "red" &&
        state.items.back().favorite && !state.items.back().inCatalog, "don't mix versions or lose an old favorite");
    offline = true;
    controller.LoadMore(true);
    Wait([&] { return !state.loading && !state.catalogError.empty(); }, "report continuation network failure");
    Expect(requests == 6 && state.moreImages && state.items.size() == 2, "failure retains cursor without full retry");
    offline = false;
    controller.LoadMore(true);
    Wait([&] { return !state.loading && !state.moreImages && state.items.size() == 3; }, "resume to final range");
    Expect(requests == 7 && !controller.LoadMore(true), "never request beyond the end of the manifest");
    close();

    controller.Open(true);
    Wait([&] { return !controller.HasWork() && state.items.size() == 1; }, "recover unlisted favorite independently");
    Expect(state.items.front().id == "red" && state.items.front().favorite && requests == 7, "no network on favorites");
    controller.Download("red");
    Wait([&] { return state.error == "WALLPAPER_DOWNLOAD_AUTHORIZATION"; }, "authorize unlisted favorite");
    Expect(admissions == 1, "old favorite still uses normal authorization");
}

void PanelAndGallery(const fs::path& area) {
    std::atomic<unsigned> images{0}, videos{0};
    std::atomic<bool> offline{true}, hold{false};
    unsigned admissions = 0;
    WallpaperController controller([&](bool image, const CatalogCursor&, const std::atomic<bool>& cancel) {
        if (!image) {
            ++videos;
            return CatalogResult{{Item("wave", false)}, {}, false, true};
        }
        ++images;
        while (hold && !cancel) Sleep(2);
        if (offline || cancel) return CatalogResult{{}, "fixture-offline"};
        return CatalogResult{{Item("coast", true)}, {}, true, false};
    });
    const auto& state = controller.State();
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, (area / "panel").u8string(),
        [&]() -> lume::shell::AccountSession* { ++admissions; return nullptr; }, {}),
        "initialize a shared wallpaper session");

    Expect(controller.OpenPanel(1) && controller.OpenPanel(1), "open a single panel lease");
    Wait([&] { return !state.catalogError.empty() && !controller.HasWork(); }, "surface a panel catalog error");
    Expect(!videos && images == 1 && !state.hasImages, "no video or duplicate fetch on a panel-only visit");
    Expect(controller.Open(true), "open my wallpapers while the panel is visible");
    controller.ClosePanel();
    controller.ReleaseIdle();
    offline = false;
    hold = true;
    Expect(controller.OpenPanel(1), "retry the failed image request with the gallery still alive");
    Wait([&] { return images == 2 && state.loading; }, "start a fresh static request");
    controller.Close();
    controller.ReleaseIdle();
    hold = false;
    Wait([&] { return state.hasImages && !controller.HasWork(); }, "closing settings preserves the panel fetch");
    Expect(state.catalogError.empty() && state.items.size() == 1 && state.items.front().id == "coast" &&
        !videos && !admissions, "panel receives the live static catalog without engagement or playback");
    controller.ReleaseIdle();
    Expect(controller.Download("coast"), "submit a panel download to the existing library");
    controller.ClosePanel();
    controller.ReleaseIdle();
    Wait([&] { return admissions == 1 && !controller.HasWork(); },
        "a submitted transfer reaches normal authorization after both views close");
    controller.ReleaseIdle();
    Expect(state.items.empty() && !controller.Download("coast"), "the last close releases the view and its actions");

    Expect(controller.OpenPanel(1) && controller.Open(), "the settings gallery can join a panel session");
    controller.ClosePanel();
    controller.ClosePanel();
    controller.ReleaseIdle();
    Wait([&] { return state.hasImages && state.hasVideos && !controller.HasWork(); }, "gallery retains both catalogs");
    Expect(images == 2 && videos == 1 && state.items.size() == 2 && state.items.front().video &&
        state.items.back().id == "coast" && !state.items.back().downloaded,
        "reuse static cache without admitting a rejected download");
    controller.Close();
    Expect(state.items.empty(), "the gallery can also be the final client");
}

CatalogCursor StaticCursor(bool changed = false) {
    return {changed ? "\"changed\"" : "\"7261434dd45556764673638d986839f1\"", 113634, 16383898};
}

void PanelFeed(const fs::path& area) {
    using Json = lume::account::Json;
    const auto root = area / "panel-feed";
    const auto dated = [&](const std::string& createdAt) {
        const auto item = Item("static-anime-c7f1cd7564d15b3f", true);
        const Json row{{"id", item.id}, {"title", item.title}, {"downloadUrl", item.mediaUrl},
            {"thumbnailUrl", item.thumbnailUrl}, {"createdAt", createdAt}, {"sizeBytes", item.sizeBytes},
            {"sha256", item.sha256}};
        const auto page = ParseCatalog(Json{{"wallpapers", Json::array({row})}}.dump());
        Expect(page.error.empty() && page.items.size() == 1, "optional dates cannot reject a usable image");
        return page.items.front();
    };
    Expect(dated("2025-02-29T02:04:06Z").createdAt.empty() &&
        dated("2024-02-29T24:04:06Z").createdAt.empty() &&
        dated("2024-02-29T02:04:06.BADZ").createdAt.empty() &&
        dated("2024-02-29T02:04:06Z").createdAt == "2024-02-29T02:04:06.000Z",
        "use validated and sortable UTC timestamps only");
    const auto first = dated("2024-02-29T02:04:06.15Z");
    std::atomic<unsigned> requests{0};
    std::atomic<bool> changed{false};
    unsigned admissions = 0;
    WallpaperController controller([&](bool images, const CatalogCursor&, const std::atomic<bool>&) {
        ++requests;
        if (!images) return CatalogResult{{}, "unexpected-video"};
        return CatalogResult{{first}, {}, true, false, StaticCursor(changed)};
    });
    const auto& state = controller.State();
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, root.u8string(),
        [&]() -> lume::shell::AccountSession* { ++admissions; return nullptr; }, {}),
        "initialize the panel feed fixture");
    Expect(controller.OpenPanel(1, 7, 3), "start a panel-only feed with the first catalog request");
    Wait([&] { return state.panelIndexed && !controller.HasWork(); }, "wait for the version-bound panel feed");
    Expect(state.panelTab == 1 && state.panelSeed == 7 && state.panelMore && state.moreImages &&
        state.items.size() == 3 && state.items.front().id == first.id && state.items.front().inCatalog &&
        state.items.front().panelRank == 1 && !state.items[1].inCatalog && state.items[1].panelRank == 2 &&
        !state.items[2].inCatalog && state.items[2].panelRank == 3 && !state.items[2].inLibrary,
        "merge a duplicate ID in place without exposing panel suggestions in the gallery");
    const auto second = state.items[1].id;
    const auto third = state.items[2].id;
    controller.SetPanelFeed(1, 7, 4);
    Wait([&] { return state.items.size() == 4 && !controller.HasWork(); }, "extend the panel in memory");
    Expect(requests == 1 && state.items[1].id == second && state.items[2].id == third &&
        state.items.back().panelRank == 4 && state.panelMore, "stable ranks without advancing the online cursor");
    Expect(controller.Download(second) && controller.Download(third), "queue two panel-only items");
    controller.ClosePanel();
    controller.ReleaseIdle();
    Wait([&] { return admissions == 2 && !controller.HasWork(); },
        "both admitted items retain metadata through panel close and reach the authorization gate");
    controller.ReleaseIdle();
    Expect(controller.Open(false, true), "return to the ordinary image gallery");
    Wait([&] { return state.hasImages && !controller.HasWork(); }, "restore the ordinary stream only");
    Expect(requests == 1 && state.items.size() == 1 && !state.items.front().panelRank &&
        state.items.front().createdAt == "2024-02-29T02:04:06.150Z",
        "the disk cache preserves dates but never stores panel-only suggestions");
    Expect(controller.OpenPanel(1), "open the panel beside the normal gallery");
    controller.SetPanelFeed(2, 9, 500);
    Wait([&] { return state.panelIndexed && state.panelTab == 2 && !controller.HasWork(); },
        "build a portrait feed with an independent selection");
    Expect(!state.panelMore && state.panelSeed == 9 && state.items.size() > 1 && requests == 1,
        "portrait feed ends when the local index is exhausted");
    controller.ClosePanel();
    Wait([&] { return !state.panelIndexed && state.items.size() == 1 && !controller.HasWork(); },
        "closing the panel drops the extra rows while leaving the gallery alive");
    Expect(controller.OpenPanel(1), "reopen the indexed feed");
    controller.SetPanelFeed(1, 13, 3);
    Wait([&] { return state.panelIndexed && state.panelSeed == 13 && !controller.HasWork(); },
        "restore the new selection");
    changed = true;
    Expect(controller.Refresh(true), "refresh after a manifest change");
    Wait([&] { return requests == 2 && !state.panelIndexed && !controller.HasWork(); },
        "drop stale panel records when the manifest changes");
    Expect(!state.panelMore && state.panelTab == 1 && state.items.size() == 1 && !state.items[0].panelRank &&
        state.moreImages, "fall back to regular paging without losing the active feed");
}

void PanelDuringVideoFetch(const fs::path& area) {
    const auto root = area / "panel-during-videos";
    const auto cursor = StaticCursor();
    const auto cache = root / "images";
    Expect(CatalogCache(cache.u8string()).Save({{Item("coast", true)}, {}, true, false, cursor}).ok,
        "prepare static metadata for the panel");
    fs::last_write_time(cache / "catalog-cache.json",
        fs::file_time_type::clock::now() - std::chrono::hours(25));
    std::atomic<bool> holdVideo{true};
    std::atomic<unsigned> videos{0}, images{0};
    WallpaperController controller([&](bool image, const CatalogCursor&, const std::atomic<bool>& cancel) {
        if (image) {
            ++images;
            return CatalogResult{{Item("replacement", true)}, {}, true, false, {"\"new-image-tag\"", 30, 60}};
        }
        ++videos;
        while (holdVideo && !cancel) Sleep(2);
        return CatalogResult{{Item("clouds", false)}, {}, false, true};
    });
    const auto& state = controller.State();
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, root.u8string(), {}, {}) && controller.Open(),
        "start the independent gallery video request");
    Wait([&] { return videos == 1 && state.loading; }, "hold the video transfer");
    Expect(controller.OpenPanel(1, 37, 3), "open the panel without waiting for the video worker");
    Wait([&] { return state.hasImages && state.panelIndexed && state.panelSeed == 37; },
        "publish cached static panel items while the video is still blocked");
    Expect(!images && state.loading && !state.hasVideos && state.items.size() == 4 &&
        state.items.front().id == "coast" && state.items.back().panelRank == 3,
        "static cache is immediately usable without starting parallel network work");
    holdVideo = false;
    Wait([&] { return images == 1 && state.hasVideos && !state.loading && !state.panelIndexed &&
        !controller.HasWork(); }, "run the deferred refresh and invalidate the old index");
    Expect(videos == 1 && state.items.size() == 2 && state.items.front().video &&
        state.items.back().id == "replacement" && state.panelSeed == 37,
        "revalidation preserves the video collection and active panel selection");
}

void IndexedTopics(const fs::path& area) {
    const CatalogCursor videos{"\"996cf3e4c596682c94d7932c9c7b6271\"", 48935, 504379};
    constexpr unsigned cars = static_cast<unsigned>(lume::remake::WallpaperTopic::Cars);
    const auto indexedCars = lume::remake::ReadIndexedTopic(cars, videos, StaticCursor());
    Expect(!indexedCars.empty() && indexedCars.front().id == "video-cars-6ce6e2af84a6cd24" &&
        indexedCars.front().kind == MediaKind::Video &&
        indexedCars.front().mediaUrl == "https://static.lumedesktop.com/lume/wallpapers/official/videos/video-cars-6ce6e2af84a6cd24.mp4" &&
        indexedCars.front().previewUrl == "https://static.lumedesktop.com/lume/wallpapers/official/previews/video-cars-6ce6e2af84a6cd24-d3bf582eb07c24a8bb19.mp4",
        "the new car video leads its category with separate original and preview URLs");
    std::atomic<unsigned> requests{0};
    std::atomic<bool> changed{false};
    WallpaperController controller([&](bool images, const CatalogCursor&, const std::atomic<bool>&) {
        ++requests;
        if (images) return CatalogResult{{Item("static-landscape-08366",true)}, {}, true, false, StaticCursor(changed)};
        return CatalogResult{{Item("the-dock",false)}, {}, false, true, videos};
    });
    const auto& state = controller.State();
    Expect(controller.Initialize(GetModuleHandleW(nullptr), nullptr, (area / "topics").u8string(), {}, {}),
        "initialize indexed topics");
    Expect(controller.Open() && controller.EnsureCatalog(true), "request both ranges");
    constexpr unsigned people = static_cast<unsigned>(lume::remake::WallpaperTopic::People);
    controller.SelectTopic(people);
    Wait([&] { return !controller.HasWork() && state.indexedTopic == people; }, "index after both tags");
    Expect(requests == 2 && state.items.size() == 143 && state.moreImages && state.moreVideos,
        "deduplicate the first portrait while retaining both streaming cursors");
    const auto version = state.itemsVersion;
    Expect(controller.OpenPanel(1), "open the panel over an indexed gallery");
    controller.ClosePanel();
    Wait([&] { return !controller.HasWork(); }, "release the panel without unloading the selected topic");
    controller.ReleaseIdle();
    Expect(state.indexedTopic == people && state.selectedTopic == people && state.itemsVersion == version &&
        !controller.HasWork() && requests == 2, "the panel leaves the gallery selection and cursors intact");
    const auto last = state.items.back().id;
    Expect(controller.ToggleFavorite(last), "save indexed item");
    controller.SelectTopic(0);
    Wait([&] { return !state.selectedTopic && state.items.size() == 3; }, "release extra rows");
    Expect(state.items.back().id == last && state.items.back().favorite && !state.items.back().inCatalog,
        "preserve indexed favorite outside the main stream");
    controller.SelectTopic(people);
    Wait([&] { return state.indexedTopic == people; }, "return to indexed topic");
    changed = true;
    controller.Refresh(true);
    Wait([&] { return requests == 3 && !state.loading && !state.indexedTopic; }, "invalidate changed tag");
    Expect(state.items.size() == 3 && state.moreImages && state.selectedTopic == people,
        "use streaming fallback and retain favorites on manifest change");
    controller.Shutdown();
}

void QuotaPrompts(const fs::path& area) {
    using namespace lume::account;
    const auto instance = GetModuleHandleW(nullptr);
    auto http = std::make_shared<testing::EngagementTransport>();
    http->wallpaperStatus = 429;
    lume::shell::AccountSessionOptions options;
    options.verification = true;
    options.transport = http;
    options.credentials = std::make_shared<testing::MemoryCredentials>();
    options.clock = [] { return 1000; };
    WallpaperController controller([](bool, const CatalogCursor&, const std::atomic<bool>&) {
        auto coast = Item("coast", true);
        coast.mediaUrl = "https://static.lumedesktop.com/lume/wallpapers/static/images/coast.jpg";
        return CatalogResult{{coast, Item("sea", true)}, {}, true, false};
    });
    lume::shell::AccountSession account(instance, options, [&](const std::wstring& event) {
        controller.AccountChanged(StrictJson(Utf8(event)));
    });
    Expect(controller.Initialize(instance, nullptr, (area / "quota").u8string(), [&] { return &account; }, {}),
        "initialize the quota fixture");
    unsigned prompts = 0;
    bool handled = true;
    controller.SetQuotaHandler([&] { ++prompts; return handled; });
    const auto& state = controller.State();
    Expect(controller.Open(false, true) && controller.OpenPanel(1), "open both download surfaces");
    Wait([&] { return state.hasImages && !controller.HasWork(); }, "both views share the image catalog");
    controller.SetVisibleLikes({"coast"});
    controller.PumpLikes();
    Wait([&] { return http->statsRequests && !account.HasWork(); }, "reject background statistics");
    Expect(!prompts, "a stats denial must never open the download prompt");

    http->holdGrant = true;
    Expect(controller.Download("coast") && controller.Download("sea"), "queue two wallpapers");
    Wait([&] { return http->grantRequests == 1 && state.queued.size() == 1; }, "wait for the first grant");
    http->holdGrant = false;
    Wait([&] { return prompts && !controller.HasWork(); }, "show one quota prompt");
    Expect(prompts == 1 && state.quotaHandled && state.error.empty() && state.queued.empty() &&
        http->grantRequests == 1, "one prompt replaces both error copies and stops the queue");
    controller.SetPanelFeed(1, 8, 2);
    Wait([&] { return state.panelSeed == 8 && !controller.HasWork(); }, "republish the failed snapshot");
    Expect(prompts == 1 && state.error.empty(), "repainting the feed must not repeat the prompt or banner");

    controller.Close();
    handled = false;
    controller.DismissDownloadError();
    Expect(controller.Download("coast"), "retry the same item from the panel");
    Wait([&] { return state.error == "WALLPAPER_DOWNLOAD_QUOTA"; }, "fall back to the inline quota message");
    Expect(prompts == 2 && !state.quotaHandled, "a retry can present a new notice");
    http->wallpaperStatus = 503;
    controller.DismissDownloadError();
    Expect(controller.Download("coast"), "retry with an unavailable service");
    Wait([&] { return state.error == "WALLPAPER_DOWNLOAD_AUTHORIZATION"; }, "report the authorization failure");
    Expect(prompts == 2, "an authorization failure does not consume another prompt");
    http->wallpaperStatus = 429;
    http->holdGrant = true;
    handled = true;
    const auto grants = http->grantRequests.load();
    Expect(controller.Download("coast"), "start a transfer before hiding");
    Wait([&] { return http->grantRequests > grants && !state.downloading.empty(); }, "hold the last grant");
    controller.ClosePanel();
    http->holdGrant = false;
    Wait([&] { return !controller.HasWork(); }, "drain the hidden request");
    Expect(controller.Open(false, true), "reopen without replaying the denial");
    Wait([&] { return state.hasImages && !controller.HasWork(); }, "restore after hidden failure");
    Expect(prompts == 2 && state.error.empty() && !http->ticketRequests,
        "no hidden or replayed prompt, stale banner or media download");
    handled = false;
    controller.AccountChanged({{"type","account-state"},{"status","signed-in"},
        {"profile",{{"id","member-35"},{"vip",true}}}});
    Expect(controller.Download("coast"), "retry with a paid profile and no modal surface");
    Wait([&] { return state.error == "WALLPAPER_VIP_QUOTA"; }, "member fallback is not a free-quota upsell");
    controller.AccountChanged({{"type","account-state"},{"status","signed-in"},
        {"profile",{{"id","member-35"},{"vip",false}}}});
    Expect(state.error.empty() && prompts == 3, "a membership change clears the old message without replay");
    controller.Shutdown();
    account.Shutdown();
}

void Likes(const fs::path& area) {
    using namespace lume::account;
    auto http = std::make_shared<testing::EngagementTransport>();
    auto store = std::make_shared<testing::MemoryCredentials>();
    lume::shell::AccountSessionOptions options;
    options.verification = true;
    options.transport = http;
    options.credentials = store;
    options.clock = [] { return 1000; };
    Backend seed(http, store, options.clock);
    Cancellation cancel;
    seed.Login({"fixture-code", "fixture-nonce", "fixture-verifier"}, cancel);

    std::unique_ptr<lume::shell::AccountSession> account;
    WallpaperController controller([](bool, const CatalogCursor&, const std::atomic<bool>&) {
        return CatalogResult{{Item("lake", false), Item("tree", false), Item("fog", false)}, {}, false, true};
    });
    bool posted = false;
    const auto instance = GetModuleHandleW(nullptr);
    const auto countPath = area / "likes" / "like-counts.json";
    const auto initialize = [&] {
        Expect(controller.Initialize(instance, nullptr, (area / "likes").u8string(),
            [&] { return account.get(); }, [&] { posted = true; }), "initialize local likes fixture");
    };
    initialize();
    account = std::make_unique<lume::shell::AccountSession>(instance, options, [&](const std::wstring& event) {
        controller.AccountChanged(StrictJson(Utf8(event)));
    });
    const auto pump = [&] {
        if (!posted) return;
        posted = false;
        controller.ReleaseIdle();
        controller.PumpLikes();
    };
    const auto idle = [&] {
        pump();
        // HasWork also covers the lifetime of a signed-in account.
        return !posted && !controller.HasWork() && StrictJson(Utf8(account->State())).at("busy") == false &&
            StrictJson(Utf8(account->WallpaperState())).at("status") == "idle";
    };
    account->Restore();
    Expect(controller.Open(), "open gallery for likes");
    Wait([&] { return idle() && account->SignedIn() && controller.State().items.size() == 3; },
        "restore isolated member");
    const auto show = [&] { controller.SetVisibleLikes({"lake", "tree", "lake", "unknown"}); };
    show();
    Expect(http->statsRequests == 0 && !controller.Likes("lake").count, "no synchronous lookup or fake zero");
    Wait(idle, "visible stats settle");
    Expect(http->statsRequests == 2 && controller.Likes("lake").count == 0 &&
        controller.Likes("tree").count == 0 && !controller.Likes("fog").count,
        "query visible official IDs once and preserve real zeros");
    Expect(controller.ToggleFavorite("lake") && !controller.ToggleLike("unknown") &&
        !http->likeRequests, "a favorite never writes a like");
    http->holdLike = true;
    Expect(controller.ToggleLike("tree") && controller.Likes("tree").busy && !controller.ToggleLike("tree") &&
        controller.Likes("tree").liked && controller.Likes("tree").count == 1 && !controller.ConfirmedLike("tree"),
        "show one pending like instantly without changing the saved filter");
    Wait([&] { pump(); return http->likeRequests == 1; }, "the click reaches the write endpoint");
    Expect(http->statsRequests == 2, "no redundant stats request before a click");
    http->holdLike = false;
    Wait(idle, "server confirms like");
    Expect(http->likeRequests == 1 && controller.Likes("tree").liked && controller.Likes("tree").count == 1 &&
        !controller.Likes("tree").busy && !controller.State().items[1].favorite, "confirmed like is independent");
    Expect(fs::exists(countPath), "public totals flush once when the visible read batch settles");
    controller.Close();
    Wait(idle, "close gallery");
    controller.ReleaseIdle();
    Json counts;
    {
        std::ifstream input(countPath);
        input >> counts;
    }
    Expect(counts.size() == 2 && counts.at("version") == 1 && counts.at("counts").size() == 2 &&
        fs::file_size(countPath) <= 16384, "a single small cache contains verified public totals");
    for (const auto& row : counts.at("counts"))
        Expect(row.size() == 3 && row.contains("id") && row.contains("count") && row.contains("savedAt"),
            "the public cache contains no user identity, heart or download history");
    {
        WallpaperController panel([](bool, const CatalogCursor&, const std::atomic<bool>&) {
            return CatalogResult{{}, {}, true, true};
        });
        Expect(panel.Initialize(instance, nullptr, (area / "likes").u8string(), {}, {}) &&
            panel.OpenPanel(2), "the top-bar downloaded tab loads the shared public-count cache");
        Wait([&] { return !panel.HasWork(); }, "load panel state from the local library");
        Expect(panel.Likes("tree").count == 1 && !panel.Likes("tree").liked,
            "the panel can paint public totals without private account state");
        panel.Shutdown();
    }
    const auto reads = http->statsRequests.load();
    Expect(controller.Open(true), "reopen my wallpapers without the catalog");
    Wait([&] { return idle() && controller.State().items.size() == 2; }, "restore saved and liked metadata");
    Expect(!controller.State().hasVideos && !controller.State().hasImages && http->statsRequests == reads &&
        std::any_of(controller.State().items.begin(), controller.State().items.end(), [&](const auto& item) {
            return item.id == "tree" && !item.favorite && controller.Likes(item.id).liked;
        }), "an undownloaded like is available in My wallpapers alongside legacy favorites");
    controller.Close();
    Wait(idle, "close my wallpapers");
    controller.ReleaseIdle();
    Expect(controller.Open(), "reopen gallery");
    Wait([&] { return idle() && controller.State().items.size() == 3; }, "restore gallery");
    show();
    Wait(idle, "reuse recent counts");
    Expect(http->statsRequests == reads && controller.Likes("tree").liked, "warm reopen needs no new stats");

    http->wallpaperStatus = 503;
    Expect(controller.ToggleLike("tree") && !controller.Likes("tree").liked &&
        controller.Likes("tree").count == 0 && controller.ConfirmedLike("tree"),
        "undo previews zero but does not remove the item from Saved yet");
    Wait(idle, "failed unlike settles");
    Expect(controller.Refresh(false), "refresh the grid after a rejected unlike");
    Wait(idle, "let the independent catalog snapshot arrive");
    Expect(controller.State().error == "WALLPAPER_LIKE_FAILED" && controller.Likes("tree").liked &&
        controller.Likes("tree").count == 1 && !controller.Likes("tree").busy && http->statsRequests == reads,
        "a rejected write rolls back both the count and heart");
    http->wallpaperStatus = 200;
    controller.Shutdown();
    initialize();
    Expect(controller.Open(), "cold gallery before the account restore");
    Wait([&] { return idle() && controller.State().items.size() == 3; }, "restore the cached gallery");
    Expect(controller.Likes("tree").count == 1 && controller.Likes("lake").count == 0 &&
        !controller.Likes("tree").liked, "public counts, including zero, can paint before account verification");
    controller.AccountChanged(StrictJson(Utf8(account->State())));
    Expect(controller.Likes("tree").liked && controller.Likes("tree").count == 1,
        "confirmed account restores its private heart without clearing public totals");
    http->holdStats = true;
    controller.SetVisibleLikes({"tree"});
    Wait([&] { pump(); return http->statsRequests > reads; }, "refresh the persisted total in the background");
    http->holdLike = true;
    Expect(controller.ToggleLike("lake"), "write while a different stats request is waiting");
    Wait([&] { pump(); return http->likeRequests == 3; }, "explicit target preempts the stale selection");
    controller.Close();
    controller.ReleaseIdle();
    http->holdLike = false;
    http->holdStats = false;
    Wait(idle, "hidden write completes before ending the selection");
    Expect(controller.Open(), "reopen after the pending write");
    Wait([&] { return idle() && controller.State().items.size() == 3; }, "reopen the gallery after a hidden write");
    Expect(controller.Likes("lake").liked && controller.Likes("lake").count == 1 &&
        http->statsRequests == reads + 1, "closing must not drop a submitted like or read hidden cards");

    http->holdLike = true;
    Expect(controller.ToggleLike("lake"), "start a write before a page switch");
    Wait([&] { pump(); return http->likeRequests == 4; }, "hold the page-switch write");
    controller.Close();
    const auto pendingWrite = StrictJson(Utf8(account->WallpaperState()));
    Expect(pendingWrite.at("id") == "lake" && pendingWrite.at("busy") == true,
        "closing the page must not send EndStats during a write");
    http->holdLike = false;
    Wait(idle, "let the submitted write finish while the page is closed");
    Expect(controller.Open(true) && !controller.ConfirmedLike("lake"),
        "the completed write updates the saved list before another view opens");
    controller.Close();
    Wait(idle, "close the saved view after the write");

    Expect(controller.Open(), "reopen gallery before the logout write");
    Wait([&] { return idle() && controller.State().items.size() == 3; }, "restore gallery before logout");
    http->holdLike = true;
    Expect(controller.ToggleLike("tree"), "start next click");
    Wait([&] { pump(); return http->likeRequests == 5; }, "hold the write before logout");
    account->HandlePage({lume::ui::AccountAction::Logout, {}});
    Expect(!controller.Likes("tree").busy && !controller.Likes("tree").liked && controller.Likes("tree").count == 1,
        "logout clears the pending identity but retains the public count");
    http->holdLike = false;
    show();
    Wait(idle, "reload anonymous totals");
    Expect(controller.Likes("tree").count == 1 && !controller.Likes("tree").liked &&
        !controller.ToggleLike("tree") && controller.State().error == "WALLPAPER_AUTH_REQUIRED" &&
        http->likeRequests == 5, "logout discards queued writes; guests only see the public count");
    controller.DismissDownloadError();
    http->wallpaperStatus = 503;
    controller.SetVisibleLikes({"fog"});
    Wait(idle, "failed stats settle");
    const auto failed = http->statsRequests.load();
    controller.SetVisibleLikes({});
    pump();
    controller.SetVisibleLikes({"fog"});
    Wait(idle, "suppress hot retries");
    Expect(!controller.Likes("fog").count && http->statsRequests == failed && controller.State().error.empty(),
        "failed stats neither invent zero nor block the gallery");
    controller.Shutdown();
    for (auto& row : counts.at("counts")) row["savedAt"] = 1;
    std::ofstream(countPath) << counts.dump();
    initialize();
    Expect(controller.Open(true) && !controller.Likes("tree").count, "expired public counts are never shown");
    controller.Shutdown();
    account->Shutdown();
}
} // namespace

int main() {
    const auto area = fs::current_path() / "wallpaper-controller-fixture" /
        (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    try {
        Expect(fs::create_directories(area), "create unique fixture directory");
        NoPreviousLibrary(area/"no-previous");
        RetainedFrames(area/"retained-frames");
        LegacyWallpaperChoice(area/"legacy-choice");
        DownloadedOriginals(area/"originals");
        LegacyMedia(area/"legacy");
        Exercise(area);
        Featured(area);
        GalleryFeeds(area);
        Paging(area);
        PanelAndGallery(area);
        PanelFeed(area);
        PanelDuringVideoFetch(area);
        IndexedTopics(area);
        QuotaPrompts(area);
        Likes(area);
        fs::remove_all(area);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
