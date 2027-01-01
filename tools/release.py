"""Shared native release identity and reproducible input fingerprint."""

from __future__ import annotations

import hashlib
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
VERSION = re.search(
    r'#define SHIX_NATIVE_VERSION "([^"]+)"',
    (ROOT / "version.h").read_text(encoding="utf-8"),
)[1]


def source_sha256() -> str:
    paths = [
        ROOT / "version.h",
        ROOT / "dependencies.lock.json",
        ROOT / "tools/build.py",
        ROOT / "tools/release.py",
        ROOT / "tools/package-portable.py",
        ROOT / "tools/preview.cpp",
        ROOT / "tests/host_checks.cpp",
    ]
    searchers = ROOT / "tools/eslyric-searchers"
    if searchers.is_dir():
        paths.extend(p for p in searchers.rglob("*") if p.suffix == ".js")
    for folder in ("component", "core", "host", "render", "views"):
        directory = ROOT / folder
        if directory.is_dir():
            paths.extend(p for p in directory.rglob("*") if p.suffix in (".cpp", ".h"))
    digest = hashlib.sha256()
    for path in sorted(paths, key=lambda p: p.relative_to(ROOT).as_posix()):
        name = path.relative_to(ROOT).as_posix().encode("utf-8")
        data = path.read_bytes()
        digest.update(len(name).to_bytes(4, "little"))
        digest.update(name)
        digest.update(len(data).to_bytes(8, "little"))
        digest.update(data)
    return digest.hexdigest()
