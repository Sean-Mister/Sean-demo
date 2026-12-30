"""Publish a reviewed Sean-demo installer to this repository's GitHub Releases.

Usage: python Publish-SeanDock.py --version 1.2.0 [--proxy http://127.0.0.1:7897]
Uses the existing Git credential helper; never writes its token to disk.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import urllib.error
import urllib.parse
import urllib.request

repo = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("--version", required=True)
parser.add_argument("--revision", type=int, default=1)
parser.add_argument("--proxy")
args = parser.parse_args()
asset = repo / "dist" / f"Sean-demo-Setup-{args.version}.exe"
if not asset.is_file():
    raise SystemExit(f"Missing installer: {asset}")
if subprocess.run(["git", "status", "--porcelain"], cwd=repo, capture_output=True, text=True, check=True).stdout.strip():
    raise SystemExit("Commit source changes before publishing an installer.")
credential = subprocess.run(["git", "credential", "fill"], input="protocol=https\nhost=github.com\n\n",
                            capture_output=True, text=True, check=True)
password = next((line.partition("=")[2] for line in credential.stdout.splitlines()
                 if line.startswith("password=")), "")
if not password:
    raise SystemExit("GitHub credential helper has no repository token.")
proxy = urllib.request.ProxyHandler({"https": args.proxy}) if args.proxy else urllib.request.ProxyHandler()
opener = urllib.request.build_opener(proxy)
headers = {"Authorization": "Bearer " + password, "Accept": "application/vnd.github+json",
           "X-GitHub-Api-Version": "2022-11-28", "User-Agent": "Sean-dock-publisher"}
api = "https://api.github.com/repos/Sean-Mister/Sean-demo"
if args.revision < 1:
    raise SystemExit("Release revision must be positive.")
tag = f"v{args.version}-sean.{args.revision}"
request = urllib.request.Request(api + "/releases/tags/" + tag, headers=headers)
try:
    with opener.open(request, timeout=30) as response:
        release = json.load(response)
except urllib.error.HTTPError as error:
    if error.code != 404:
        raise
    body = {
        "tag_name": tag, "target_commitish": "main", "name": f"Sean-demo {args.version}",
        "body": "基于 Lume " + args.version + " 完整源码整合的 Sean-demo 定制版。包含 Dock、启动台、通知、多屏壁纸与手势定制。安装包保留 AGPL-3.0 和第三方许可。\n\n上游项目：https://github.com/HLoongDev/Lumedesktop",
        "draft": False, "prerelease": False,
    }
    request = urllib.request.Request(api + "/releases", data=json.dumps(body).encode(),
                                     headers={**headers, "Content-Type": "application/json"}, method="POST")
    with opener.open(request, timeout=30) as response:
        release = json.load(response)
if any(item["name"] == asset.name for item in release["assets"]):
    raise SystemExit("This release already contains the installer; no asset was replaced.")
upload = f"https://uploads.github.com/repos/Sean-Mister/Sean-demo/releases/{release['id']}/assets?" + urllib.parse.urlencode({"name": asset.name})
data = asset.read_bytes()
request = urllib.request.Request(upload, data=data,
    headers={**headers, "Content-Type": "application/octet-stream", "Content-Length": str(len(data))}, method="POST")
with opener.open(request, timeout=300) as response:
    uploaded = json.load(response)
if uploaded.get("size") != len(data) or uploaded.get("state") != "uploaded":
    raise SystemExit("GitHub did not confirm the uploaded asset size and state.")
print(release["html_url"])
print(uploaded["browser_download_url"])
print("SHA256 " + hashlib.sha256(data).hexdigest().upper())
