"""Create a distributable runtime from a local installation and fresh build.

Usage: python stage-sean-demo.py INSTALLED_DIR BUILD_DIR STAGE_DIR
The installed directory supplies licensed runtimes. Personal data is excluded.
"""
import shutil
import sys
from pathlib import Path

installed, build, stage = map(lambda s: Path(s).resolve(), sys.argv[1:4])
if stage.exists():
    raise SystemExit(f"Stage already exists: {stage}")
stage.mkdir(parents=True)
for item in installed.iterdir():
    if item.name in {"Data", "Wallpapers", "ui", "ui-recovery", "Assets"}:
        continue
    if item.is_dir():
        shutil.copytree(item, stage / item.name)
    else:
        shutil.copy2(item, stage / item.name)
for name in ("LumeShell.exe", "LumeLauncher.exe"):
    shutil.copy2(build / name, stage / name)
for name in ("ui",):
    source = build / name
    if not source.is_dir():
        raise SystemExit(f"Missing built UI: {source}")
    shutil.copytree(source, stage / name)
shutil.copytree(installed / "ui-recovery", stage / "ui-recovery")
from PIL import Image
icon = Path(__file__).with_name("sean-demo.ico")
assets = stage / "Assets"
assets.mkdir()
with Image.open(icon) as image:
    for name, size in (("Square44x44Logo.png", 44), ("Square150x150Logo.png", 150), ("StoreLogo.png", 150)):
        image.resize((size, size)).save(assets / name)
if any((stage / name).exists() for name in ("Data", "Wallpapers")):
    raise SystemExit("Private runtime folders entered stage")
print(f"Staged {len(list(stage.rglob('*')))} items in {stage}")
