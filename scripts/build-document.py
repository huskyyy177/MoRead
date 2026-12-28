"""Prepare the optional Windows document worker and WebView2 SDK."""
import json
from pathlib import Path
import subprocess
from zipfile import ZipFile
import sys

root = Path(__file__).resolve().parents[1]
build = root / "build"
cache = build / "document-downloads"
cache.mkdir(parents=True, exist_ok=True)
runtime = build / "document"
runtime.mkdir(exist_ok=True)


def get(url, name):
    dest = cache / name
    if not dest.exists():
        temp = dest.with_suffix(".download")
        subprocess.run(["curl.exe", "-fsSL", "--retry", "3", "--retry-all-errors", "--max-time", "300", url, "-o", str(temp)], check=True)
        temp.replace(dest)
    return dest


def unpack(zipfile, dest):
    with ZipFile(zipfile) as archive:
        for item in archive.infolist():
            path = (dest / item.filename).resolve()
            if not path.is_relative_to(dest.resolve()):
                raise ValueError(item.filename)
            if not path.exists() and not item.is_dir():
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(archive.read(item))


sdk = build / "webview"
ver = "1.0.3537.50"
unpack(get(f"https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/{ver}/microsoft.web.webview2.{ver}.nupkg",
           "webview2.nupkg"), sdk)
unpack(get("https://www.python.org/ftp/python/3.14.6/python-3.14.6-embed-amd64.zip", "python314.zip"), runtime)
(runtime / "python314._pth").write_text("python314.zip\n.\npackages\n", "ascii")
lock = root / "scripts" / "document-wheels.json"
if "--resolve" in sys.argv:
    from packaging.tags import cpython_tags, compatible_tags
    from packaging.utils import parse_wheel_filename, canonicalize_name
    from packaging.requirements import Requirement
    from packaging.version import Version
    target = dict(python_version="3.14",python_full_version="3.14.6",sys_platform="win32",
                  platform_system="Windows",platform_machine="AMD64",extra="")
    tags = list(cpython_tags((3,14), ["cp314"], ["win_amd64"])) + list(compatible_tags((3,14),"cp314",["win_amd64"]))
    packages = {}
    pending = ["pyhanko==0.38.2", "PyMuPDF==2.1", "pillow", "python-docx", "tzdata",
               "cssselect2==0.8.0", "tinycss2==1.4.0", "msoffcrypto-tool==5.4.2"]
    while pending:
        req = Requirement(pending.pop(0))
        key = canonicalize_name(req.name)
        if req.marker and not req.marker.evaluate(target):
            continue
        if key in packages:
            assert Version(packages[key]["version"]) in req.specifier, req
            continue
        meta = json.loads(get(f"https://pypi.org/pypi/{key}/json",key+".json").read_bytes())
        for v in sorted((Version(k) for k in meta["releases"] if "-" not in k and k[:1].isdigit()), reverse=True):
            if v not in req.specifier or v.is_prerelease:
                continue
            files = []
            for item in meta["releases"][str(v)]:
                name = item["filename"]
                if not name.endswith(".whl") or item["yanked"]: continue
                rank = min((tags.index(t) for t in parse_wheel_filename(name)[3] if t in tags),default=-1)
                if rank >= 0: files.append((rank, name, item["url"]))
            if files:
                _, name, url = min(files)
                if str(v) != meta["info"]["version"]:
                    meta=json.loads(get(f"https://pypi.org/pypi/{key}/{v}/json",f"{key}-{v}.json").read_bytes())
                pending.extend(meta["info"]["requires_dist"] or [])
                packages[key]=dict(version=str(v),file=name,url=url)
                print(key, v, flush=True)
                break
        else: raise RuntimeError(str(req))
    lock.write_text(json.dumps(packages,indent=2)+"\n","utf8")
for name, part in json.loads(lock.read_text("utf8")).items():
    assert part["url"].startswith("https://files.pythonhosted.org/")
    unpack(get(part["url"], part["file"]), runtime / "packages")
print("Document worker ready")
