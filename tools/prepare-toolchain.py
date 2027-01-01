"""Prepare a project-local x64 Microsoft toolchain without installing software."""
from __future__ import annotations
import concurrent.futures
import hashlib
import json
from pathlib import Path
import re
import urllib.request
import zipfile
import zlib
from extract_msi import extract, list_cabinets

ROOT = Path(__file__).resolve().parents[1]
DEPS = ROOT / ".deps"
DOWNLOADS = DEPS / "downloads"
HEADERS = {"User-Agent": "ShixNativeBuild/0.2"}


def digest(path: Path) -> str:
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()

def safe_path(root: Path, relative: str) -> Path:
    target = (root / relative.replace("\\", "/")).resolve()
    if not target.is_relative_to(root.resolve()):
        raise RuntimeError(f"Archive entry escapes destination: {relative}")
    return target

def download(url: str, name: str, expected: str | None = None) -> Path:
    destination = safe_path(DOWNLOADS, name)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_file() and (expected is None or digest(destination) == expected.lower()):
        return destination
    request = urllib.request.Request(url.replace(" ", "%20"), headers=HEADERS)
    partial = destination.with_suffix(destination.suffix + ".partial")
    with urllib.request.urlopen(request, timeout=90) as response, partial.open("wb") as target:
        while block := response.read(1 << 20):
            target.write(block)
    if expected is not None and digest(partial) != expected.lower():
        partial.unlink(missing_ok=True)
        raise RuntimeError(f"SHA256 mismatch for {name}")
    partial.replace(destination)
    print(f"Downloaded {name} ({destination.stat().st_size // 1024} KiB)", flush=True)
    return destination

def read_json(url: str) -> dict:
    return json.loads(urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=90).read())

def prepare_toolchain() -> None:
    toolroot = DEPS / "toolchain"
    if (toolroot / "versions.json").exists() and list(toolroot.glob("VC/Tools/MSVC/*/lib/x64/msvcprt.lib")) and list(toolroot.glob("Windows Kits/10/Include/*/um/Windows.h")):
        print("Project toolchain already available", flush=True)
        return
    channel = read_json("https://aka.ms/vs/17/release/channel")
    vs = next(x for x in channel["channelItems"] if x["id"] == "Microsoft.VisualStudio.Manifests.VisualStudio")
    payload = vs["payloads"][0]
    expected_sha = payload.get("sha256")
    manifest_path = download(payload["url"], "VisualStudio.vsman", expected_sha)
    manifest = json.loads(manifest_path.read_bytes())
    if manifest.get("info", {}).get("buildVersion") != vs["version"]:
        manifest_path.unlink(missing_ok=True)
        raise RuntimeError("Visual Studio channel and package manifest versions disagree")
    packages: dict[str, list[dict]] = {}
    for item in manifest["packages"]:
        packages.setdefault(item["id"].lower(), []).append(item)
    available = []
    for key in packages:
        match = re.fullmatch(r"microsoft\.vc\.(\d+(?:\.\d+)+)\.tools\.hostx64\.targetx64\.base", key)
        if match:
            available.append(match.group(1))
    version = max(available, key=lambda x: tuple(map(int, x.split("."))))
    sdk_ids = [key for key in packages if re.fullmatch(r"microsoft\.visualstudio\.component\.windows(?:10|11)sdk\.\d+", key)]
    sdk_id = max(sdk_ids, key=lambda x: int(x.rsplit(".", 1)[1]))
    vc_names = [
        f"microsoft.vc.{version}.tools.hostx64.targetx64.base",
        f"microsoft.vc.{version}.tools.hostx64.targetx64.res.base",
        f"microsoft.vc.{version}.crt.headers.base",
        f"microsoft.vc.{version}.crt.x64.desktop.base",
        f"microsoft.vc.{version}.crt.x64.store.base",
        f"microsoft.vc.{version}.asan.headers.base",
        f"microsoft.vc.{version}.pgo.headers.base",
    ]
    archives = []
    for name in vc_names:
        entry = next(x for x in packages[name] if x.get("language") in (None, "en-US"))
        archives.extend(entry["payloads"])
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        downloaded = list(pool.map(lambda p: download(p["url"], p["fileName"], p["sha256"]), archives))
    for path in downloaded:
        with zipfile.ZipFile(path) as archive:
            for member in archive.infolist():
                if member.is_dir() or not member.filename.startswith("Contents/"):
                    continue
                target = safe_path(toolroot, member.filename[len("Contents/"):])
                target.parent.mkdir(parents=True, exist_ok=True)
                if target.is_file() and target.stat().st_size == member.file_size and zlib.crc32(target.read_bytes()) == member.CRC:
                    continue
                target.write_bytes(archive.read(member))
    sdk_component = packages[sdk_id][0]
    sdk_package = next(
        packages[key.lower()][0]
        for key in sdk_component["dependencies"]
        if key.lower() in packages and packages[key.lower()][0].get("payloads")
    )
    sdk_payloads = {p["fileName"].replace("\\", "/").split("/")[-1].lower(): p for p in sdk_package["payloads"]}
    msi_names = [
        "Windows SDK for Windows Store Apps Headers-x86_en-us.msi",
        "Windows SDK for Windows Store Apps Headers OnecoreUap-x86_en-us.msi",
        "Windows SDK for Windows Store Apps Libs-x86_en-us.msi",
        "Universal CRT Headers Libraries and Sources-x86_en-us.msi",
        "Windows SDK Desktop Headers x86-x86_en-us.msi",
        "Windows SDK Desktop Headers x64-x86_en-us.msi",
        "Windows SDK Desktop Headers arm-x86_en-us.msi",
        "Windows SDK Desktop Headers arm64-x86_en-us.msi",
        "Windows SDK OnecoreUap Headers x86-x86_en-us.msi",
        "Windows SDK OnecoreUap Headers x64-x86_en-us.msi",
        "Windows SDK OnecoreUap Headers arm-x86_en-us.msi",
        "Windows SDK OnecoreUap Headers arm64-x86_en-us.msi",
        "Windows SDK Desktop Libs x64-x86_en-us.msi",
    ]
    msi_paths = []
    cabs: dict[str, dict] = {}
    for name in msi_names:
        entry = sdk_payloads.get(name.lower())
        if entry is None:
            continue
        path = download(entry["url"], name, entry["sha256"])
        msi_paths.append(path)
        for cab in list_cabinets(path):
            cab_key = cab.lower()
            if cab_key in sdk_payloads:
                cabs[cab_key] = sdk_payloads[cab_key]
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        cab_entries = [cabs[key] for key in sorted(cabs)]
        list(pool.map(lambda p: download(p["url"], p["fileName"].replace("\\", "/").split("/")[-1], p["sha256"]), cab_entries))
    for path in msi_paths:
        print(f"Extracting {path.name}", flush=True)
        print(f"Extracted {extract(path, toolroot, DOWNLOADS)} SDK files", flush=True)
    def ver_key(p: Path) -> tuple[int, ...]:
        return tuple(int(part) for part in p.name.split(".") if part.isdigit())
    vc = max((p for p in (toolroot / "VC/Tools/MSVC").iterdir() if p.is_dir()), key=ver_key)
    windows = max((p for p in (toolroot / "Windows Kits/10/Include").iterdir() if p.is_dir()), key=ver_key)
    versions = {"msvc": vc.name, "windows-sdk": windows.name, "visual-studio-manifest": digest(manifest_path), "channel-version": vs["version"]}
    (toolroot / "versions.json").write_text(json.dumps(versions, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(versions), flush=True)

if __name__ == "__main__":
    prepare_toolchain()
