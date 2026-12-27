"""Read MSI file tables and unpack CAB data without running an installer."""

from __future__ import annotations
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import shutil
import subprocess


class Database:
    def __init__(self, path: Path):
        self.api = ctypes.WinDLL("msi")
        self.api.MsiOpenDatabaseW.argtypes = [wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.POINTER(wintypes.UINT)]
        self.api.MsiDatabaseOpenViewW.argtypes = [wintypes.UINT, wintypes.LPCWSTR, ctypes.POINTER(wintypes.UINT)]
        self.api.MsiViewExecute.argtypes = [wintypes.UINT, wintypes.UINT]
        self.api.MsiViewFetch.argtypes = [wintypes.UINT, ctypes.POINTER(wintypes.UINT)]
        self.api.MsiRecordGetStringW.argtypes = [wintypes.UINT, wintypes.UINT, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
        self.api.MsiCloseHandle.argtypes = [wintypes.UINT]
        self.handle = wintypes.UINT()
        self.check(self.api.MsiOpenDatabaseW(str(path), None, ctypes.byref(self.handle)))

    @staticmethod
    def check(status: int) -> None:
        if status:
            raise RuntimeError(f"MSI database read failed ({status})")

    def table(self, name: str, fields: list[str]) -> list[list[str]]:
        view = wintypes.UINT()
        statement = "SELECT " + ", ".join(f"`{field}`" for field in fields) + f" FROM `{name}`"
        self.check(self.api.MsiDatabaseOpenViewW(self.handle, statement, ctypes.byref(view)))
        rows = []
        try:
            self.check(self.api.MsiViewExecute(view, 0))
            while True:
                record = wintypes.UINT()
                status = self.api.MsiViewFetch(view, ctypes.byref(record))
                if status == 259:
                    break
                self.check(status)
                values = []
                try:
                    for index in range(1, len(fields) + 1):
                        size = wintypes.DWORD(1024)
                        buffer = ctypes.create_unicode_buffer(1024)
                        status = self.api.MsiRecordGetStringW(record, index, buffer, ctypes.byref(size))
                        if status == 234:
                            size.value += 1
                            buffer = ctypes.create_unicode_buffer(size.value)
                            status = self.api.MsiRecordGetStringW(record, index, buffer, ctypes.byref(size))
                        self.check(status)
                        values.append(buffer.value)
                finally:
                    self.api.MsiCloseHandle(record)
                rows.append(values)
        finally:
            self.api.MsiCloseHandle(view)
        return rows

    def close(self) -> None:
        self.api.MsiCloseHandle(self.handle)


def list_cabinets(path: Path) -> list[str]:
    database = Database(path)
    try:
        media = database.table("Media", ["Cabinet"])
    finally:
        database.close()
    result: list[str] = []
    seen: set[str] = set()
    for (cabinet,) in media:
        if not cabinet or cabinet.startswith("#"):
            continue
        key = cabinet.lower()
        if key not in seen:
            seen.add(key)
            result.append(cabinet)
    return result


def system_expand_exe() -> str:
    sys_root = os.environ.get("SystemRoot")
    if sys_root:
        candidate = Path(sys_root) / "System32" / "expand.exe"
        if candidate.is_file():
            return str(candidate)
    return "expand.exe"


def extract(path: Path, output: Path, cabinets: Path) -> int:
    database = Database(path)
    try:
        directories = {key: (parent, name) for key, parent, name in database.table("Directory", ["Directory", "Directory_Parent", "DefaultDir"])}
        components = dict(database.table("Component", ["Component", "Directory_"]))
        files = database.table("File", ["File", "Component_", "FileName"])
        media = database.table("Media", ["Cabinet"])
    finally:
        database.close()
    output.mkdir(parents=True, exist_ok=True)
    def directory(key: str, seen: set[str] | None = None) -> Path:
        if key not in directories:
            return output
        if seen is None:
            seen = set()
        if key in seen:
            raise RuntimeError(f"Cycle in MSI Directory table at {key}")
        seen.add(key)
        parent, name = directories[key]
        if not parent:
            return output
        target_name = name.split(":", 1)[0].split("|")[-1]
        base = directory(parent, seen)
        return base if target_name in (".", "SourceDir", "") else base / target_name
    destinations = {}
    for identifier, component, filename in files:
        destination = (directory(components[component]) / filename.split("|")[-1]).resolve()
        if not destination.is_relative_to(output.resolve()):
            raise RuntimeError(f"MSI file path escapes project toolchain: {filename}")
        destinations[identifier.lower()] = destination
    extracted_ids: set[str] = set()
    cabinets_root = cabinets.resolve()
    for (cabinet,) in media:
        if not cabinet:
            continue
        if cabinet.startswith("#") or cabinet.startswith("-") or "/" in cabinet or "\\" in cabinet:
            raise RuntimeError(f"Unsafe or unsupported MSI cabinet name: {cabinet}")
        cab = (cabinets_root / cabinet).resolve()
        if not cab.is_relative_to(cabinets_root):
            raise RuntimeError(f"MSI cabinet escapes download directory: {cabinet}")
        expanded = cabinets_root / (cab.stem + "-expanded")
        expanded.mkdir(exist_ok=True)
        marker = expanded / ".complete"
        if not marker.exists():
            result = subprocess.run(
                [system_expand_exe(), "-F:*", str(cab), str(expanded)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
            if result.returncode:
                raise RuntimeError(result.stdout.decode(errors="replace"))
            marker.write_text("complete\n", encoding="ascii")
        for file in expanded.iterdir():
            if not file.is_file():
                continue
            fid = file.name.lower()
            target = destinations.get(fid)
            if target is not None:
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(file, target)
                extracted_ids.add(fid)
    count = len(extracted_ids)
    if count != len(files):
        raise RuntimeError(f"Incomplete SDK extraction: found {count} of {len(files)} files")
    return count
