"""Prepare pinned SDKs, libwebp decoder, and a project-local x64 MSVC toolchain."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
DEPS = ROOT / ".deps"
DOWNLOADS = DEPS / "downloads"
HEADERS = {"User-Agent": "ShixNativeBuild/0.2"}


def is_complete(marker: Path, expected_sha: str) -> bool:
    if not marker.is_file():
        return False
    try:
        return marker.read_text(encoding="ascii").strip().lower() == expected_sha.lower()
    except OSError:
        return False


def digest(path: Path) -> str:
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def safe_path(root: Path, relative: str) -> Path:
    target = (root / relative.replace("\\", "/")).resolve()
    if not target.is_relative_to(root.resolve()):
        raise RuntimeError(f"Archive entry escapes destination {relative}")
    return target


def download(url: str, name: str, expected: str | None = None) -> Path:
    destination = DOWNLOADS / name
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


def prepare_sdks(lock: dict) -> None:
    sdk_target = DEPS / "foobar-sdk"
    if is_complete(sdk_target / ".complete", lock["foobar-sdk"]["sha256"]) and is_complete(
        sdk_target / "columns_ui-sdk" / ".complete", lock["columns-sdk"]["sha256"]
    ):
        print("SDKs ready (local)", flush=True)
        return
    unpacker = download(lock["7zr"]["url"], "7zr.exe", lock["7zr"]["sha256"])
    for key, target in [
        ("foobar-sdk", sdk_target),
        ("columns-sdk", sdk_target / "columns_ui-sdk"),
    ]:
        expected = lock[key]["sha256"]
        if is_complete(target / ".complete", expected):
            continue
        archive = download(lock[key]["url"], key + ".7z", expected)
        if target.exists():
            shutil.rmtree(target)
        target.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [str(unpacker), "x", str(archive), f"-o{target}", "-y"],
            check=True,
            stdout=subprocess.DEVNULL,
        )
        (target / ".complete").write_text(digest(archive), encoding="ascii")
    print("SDKs ready", flush=True)


def prepare_webp(lock: dict) -> None:
    target = DEPS / "libwebp"
    entry = lock["libwebp"]
    if is_complete(target / ".complete", entry["sha256"]):
        print("WebP decoder ready (local)", flush=True)
        return
    archive = download(entry["url"], f"libwebp-{entry['version']}.tar.gz", entry["sha256"])
    checksum = digest(archive)
    if target.exists():
        shutil.rmtree(target)
    target.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive, "r:gz") as bundle:
        for member in bundle.getmembers():
            relative = member.name.partition("/")[2]
            if not member.isfile() or not relative:
                continue
            if not relative.startswith(("src/", "sharpyuv/", "cmake/")) and relative not in (
                "COPYING",
                "PATENTS",
                "README.md",
                "CMakeLists.txt",
            ):
                continue
            destination = safe_path(target, relative)
            destination.parent.mkdir(parents=True, exist_ok=True)
            with bundle.extractfile(member) as source:
                destination.write_bytes(source.read())
    (target / ".complete").write_text(checksum, encoding="ascii")
    print("WebP decoder ready", flush=True)


def prepare_toolchain() -> None:
    target = DEPS / "toolchain"
    if ((target / "versions.json").is_file()
            and list(target.glob("VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe"))
            and list(target.glob("Windows Kits/10/Include/*/um/Windows.h"))):
        print("Toolchain ready (local)", flush=True)
        return
    subprocess.run(
        [sys.executable, "-B", str(ROOT / "tools/prepare-toolchain.py")],
        cwd=ROOT, check=True, creationflags=subprocess.CREATE_NO_WINDOW,
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", action="store_true", help="Also prepare an isolated x64 MSVC toolchain inside this project")
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("SDK preparation requires Windows")
    lock = json.loads((ROOT / "dependencies.lock.json").read_text(encoding="utf-8"))
    DEPS.mkdir(parents=True, exist_ok=True)
    prepare_sdks(lock)
    prepare_webp(lock)
    if args.toolchain or not shutil.which("cl.exe"):
        prepare_toolchain()


if __name__ == "__main__":
    main()
