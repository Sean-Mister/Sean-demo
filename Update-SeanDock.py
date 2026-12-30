"""Import an official release, merge local changes, and build a reviewable stage.

Run from a clean main branch: python Update-SeanDock.py [--source-zip FILE]
If Git reports conflicts, resolve them in the printed integration worktree,
then build it with Build-SeanDock.ps1. The installed runtime is never replaced.
"""
from pathlib import Path
import argparse
import json
import re
import shutil
import subprocess
import tempfile
import urllib.request
import zipfile

repo = Path(__file__).resolve().parent
worktrees = (repo / ".worktrees").resolve()

def git(*args, cwd=repo, check=True):
    return subprocess.run(["git", *args], cwd=cwd, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=check)

def checked_worktree(path):
    path = path.resolve()
    if path.parent != worktrees or path == repo:
        raise RuntimeError(f"Unsafe worktree path: {path}")
    return path

parser = argparse.ArgumentParser()
parser.add_argument("--source-zip", type=Path)
parser.add_argument("--version", help="Required with --source-zip")
parser.add_argument("--from-version", help="Override the most recent imported upstream version")
parser.add_argument("--proxy", help="HTTP proxy for downloading upstream release assets")
args = parser.parse_args()
branches = git("for-each-ref", "--format=%(refname:short)", "refs/heads/upstream/source-*").stdout.splitlines()
versions = [branch.removeprefix("upstream/source-") for branch in branches]
versions = [value for value in versions if re.fullmatch(r"\d+\.\d+\.\d+", value)]
if not versions:
    raise SystemExit("No imported upstream source branch exists.")
from_version = args.from_version or max(versions, key=lambda value: tuple(map(int, value.split("."))))
opener = urllib.request.build_opener(
    urllib.request.ProxyHandler({"https": args.proxy}) if args.proxy else urllib.request.ProxyHandler())
if git("branch", "--show-current").stdout.strip() != "main":
    raise SystemExit("Run this command on the customized main branch.")
if git("status", "--porcelain").stdout.strip():
    raise SystemExit("Commit or stash source changes before importing an upstream release.")
if args.source_zip:
    if not args.version:
        raise SystemExit("Provide --version with --source-zip.")
    archive = args.source_zip.resolve()
    version = args.version.removeprefix("v")
else:
    request = urllib.request.Request("https://api.github.com/repos/HLoongDev/Lumedesktop/releases/latest",
                                     headers={"Accept": "application/vnd.github+json", "User-Agent": "Sean-dock-updater"})
    with opener.open(request, timeout=30) as response:
        release = json.load(response)
    version = release["tag_name"].removeprefix("v")
    assets = [item for item in release["assets"] if "source" in item["name"].lower() and item["name"].lower().endswith(".zip")]
    if not assets:
        raise SystemExit("The release has no source ZIP asset. Provide --source-zip manually.")
    archive = repo / "dist" / f"upstream-source-{version}.zip"
    archive.parent.mkdir(exist_ok=True)
    request = urllib.request.Request(assets[0]["browser_download_url"], headers={"User-Agent": "Sean-dock-updater"})
    with opener.open(request, timeout=120) as response, archive.open("wb") as output:
        shutil.copyfileobj(response, output)
if not re.fullmatch(r"\d+\.\d+\.\d+", version):
    raise SystemExit(f"Unexpected release version: {version}")
if not archive.is_file():
    raise SystemExit(f"Missing source archive: {archive}")
upstream_branch = f"upstream/source-{version}"
integration_branch = f"integration/sean-dock-{version}"
if git("show-ref", "--verify", f"refs/heads/{upstream_branch}", check=False).returncode == 0:
    raise SystemExit(f"Already imported: {upstream_branch}")
if git("show-ref", "--verify", f"refs/heads/{integration_branch}", check=False).returncode == 0:
    raise SystemExit(f"Integration branch already exists: {integration_branch}")
worktrees.mkdir(exist_ok=True)
import_path = checked_worktree(worktrees / f"source-{version}")
merge_path = checked_worktree(worktrees / f"merge-{version}")
if import_path.exists() or merge_path.exists():
    raise SystemExit("A worktree for this release already exists.")
with tempfile.TemporaryDirectory(prefix="sean-upstream-") as temporary:
    extracted = Path(temporary)
    with zipfile.ZipFile(archive) as zipped:
        for entry in zipped.infolist():
            target = (extracted / entry.filename).resolve()
            if not target.is_relative_to(extracted.resolve()):
                raise SystemExit("Unsafe path in release source ZIP.")
        zipped.extractall(extracted)
    roots = list(extracted.iterdir())
    source = roots[0] if len(roots) == 1 and roots[0].is_dir() else extracted
    git("worktree", "add", "-b", upstream_branch, str(import_path), f"upstream/source-{from_version}")
    git("rm", "-r", "--quiet", "--", ".", cwd=import_path)
    for item in source.iterdir():
        if item.name == ".git":
            continue
        target = import_path / item.name
        if item.is_dir():
            shutil.copytree(item, target)
        else:
            shutil.copy2(item, target)
    git("add", "-A", cwd=import_path)
    git("commit", "-m", f"Import official Lume {version} release source", cwd=import_path)
git("worktree", "remove", str(import_path))
git("worktree", "add", "-b", integration_branch, str(merge_path), "main")
result = git("merge", "--no-commit", "--no-ff", upstream_branch, cwd=merge_path, check=False)
if result.returncode:
    print(result.stdout)
    raise SystemExit(f"Resolve Git conflicts in {merge_path}; the installed app was not changed.")
git("commit", "-m", f"Merge Lume {version} with Sean-dock customizations", cwd=merge_path)
print(f"Merged source: {merge_path}")
print(f"Build: powershell -ExecutionPolicy Bypass -File '{merge_path / 'Build-SeanDock.ps1'}' -Version {version} -StagePath '{repo / 'dist' / f'stage-{version}'}'")
