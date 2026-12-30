"""Stage 1.2 without copying personal settings or obsolete executables.

Usage: python stage-sean-demo.py OLD_RUNTIME BUILD_DIR STAGE_DIR
OLD_RUNTIME supplies separately licensed media and taskbar runtimes.
"""
from pathlib import Path
import shutil
import sys

old, build, stage = (Path(p).resolve() for p in sys.argv[1:4])
source = Path(__file__).resolve().parents[2]
if stage.exists():
    raise SystemExit(f"Stage already exists: {stage}")
required = [
    build / "LumeShell.exe", build / "LumeIconHost.exe",
    build / "LumeMinimizeHost32.exe", build / "LumeMinimizeHost64.exe",
    build / "LumeMinimizeHook32.dll", build / "LumeMinimizeHook64.dll",
    build / "LumeSetupShutdown.exe", build / "LumeGlass.dll",
    build / "ui", old / "taskbar-runtime", old / "wallpaper-runtime",
]
missing = [str(item) for item in required if not item.exists()]
if missing:
    raise SystemExit("Missing runtime components:\n" + "\n".join(missing))
stage.mkdir(parents=True)
for item in required:
    target = stage / item.name
    if item.is_dir():
        shutil.copytree(item, target)
    else:
        shutil.copy2(item, target)
for name in ("LumeGlass.NOTICE", "LumeMusic.NOTICE", "LumeMembershipQR.NOTICE",
             "LumeMinimize.NOTICE.md", "LumeMinimize.SOURCES.md"):
    item = build / name
    if item.exists():
        shutil.copy2(item, stage / name)
for name in ("LICENSE", "THIRD-PARTY.md", "SOURCE-REVISION.txt"):
    item = source / name
    if item.exists():
        shutil.copy2(item, stage / name)
shutil.copy2(source / "native-rebuild/platform/windows/wallpaper/LumeWide.glsl", stage / "LumeWide.glsl")
for name in ("licenses", "ui-recovery"):
    if (old / name).is_dir():
        shutil.copytree(old / name, stage / name)
if (build / "Assets").is_dir():
    shutil.copytree(build / "Assets", stage / "Assets")
from PIL import Image
with Image.open(Path(__file__).with_name("sean-demo.ico")) as image:
    assets = stage / "Assets"
    assets.mkdir(exist_ok=True)
    for name, size in (("Square44x44Logo.png", 44), ("Square150x150Logo.png", 150), ("StoreLogo.png", 150)):
        image.resize((size, size)).save(assets / name)
assert not any((stage / name).exists() for name in ("Data", "Wallpapers"))
print(f"Staged {len(list(stage.rglob('*')))} items in {stage}")
