"""Build a clean, click-and-play portable foobar2000 x64 bundle with the Nora component."""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import struct
import subprocess
import time
import uuid
import zipfile

from release import VERSION, source_sha256

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"

NORA_PANEL_GUID = uuid.UUID("815ca598-4616-45e5-9e04-2d8634e04cd1")
DUI_MODULE_GUID = uuid.UUID("6ebce8de-a55c-4e09-9efe-a8b6a66d69fd")
CUI_MODULE_GUID = uuid.UUID("f12d0a24-a8a4-4618-9659-6f66de067524")

AUDIO_EXTENSIONS = {
    ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus", ".wma",
    ".ape", ".wv", ".tta", ".alac", ".aiff", ".aif", ".dsf", ".dff", ".cue",
}
FORBIDDEN_EXTENSIONS = {".pdb", ".log", ".tmp", ".bak", ".corrupt", ".dmp"}
FORBIDDEN_PROFILE_NAMES = {
    "amber",
    "amber-native",
    "nora",
    "nora-native",
    "cache",
    "crash reports",
    "index-data",
    "library-v2.0",
    "metadb.sqlite",
    "playlists-v2.0",
    "running",
    "user-components",
}
ESLYRIC_SEARCHERS_DIR = ROOT / "tools" / "eslyric-searchers"
OFFICIAL_DOC_NAMES = {
    "license.txt",
    "license-gpl.txt",
    "license-lgpl.txt",
    "foobar2000_license.txt",
    "query syntax help.html",
    "titleformat_help.html",
}
DEFAULT_ESSENTIAL_COMPONENTS = (
    "foo_input_sacd",
    "foo_input_dvda",
    "foo_input_tta",
    "foo_playcount",
)


class StartupInfo(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD), ("lpReserved", wintypes.LPWSTR),
        ("lpDesktop", wintypes.LPWSTR), ("lpTitle", wintypes.LPWSTR),
        ("dwX", wintypes.DWORD), ("dwY", wintypes.DWORD),
        ("dwXSize", wintypes.DWORD), ("dwYSize", wintypes.DWORD),
        ("dwXCountChars", wintypes.DWORD), ("dwYCountChars", wintypes.DWORD),
        ("dwFillAttribute", wintypes.DWORD), ("dwFlags", wintypes.DWORD),
        ("wShowWindow", wintypes.WORD), ("cbReserved2", wintypes.WORD),
        ("lpReserved2", ctypes.POINTER(ctypes.c_ubyte)),
        ("hStdInput", wintypes.HANDLE), ("hStdOutput", wintypes.HANDLE),
        ("hStdError", wintypes.HANDLE),
    ]


class ProcessInfo(ctypes.Structure):
    _fields_ = [
        ("hProcess", wintypes.HANDLE),
        ("hThread", wintypes.HANDLE),
        ("dwProcessId", wintypes.DWORD),
        ("dwThreadId", wintypes.DWORD),
    ]


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        while chunk := handle.read(1 << 20):
            digest.update(chunk)
    return digest.hexdigest()


def is_pe_x64(path: Path) -> bool:
    data = path.read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        return False
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset + 6 > len(data):
        return False
    return data[pe_offset : pe_offset + 4] == b"PE\0\0" and struct.unpack_from("<H", data, pe_offset + 4)[0] == 0x8664


def copy_clean_tree(src: Path, dst: Path) -> None:
    dst.mkdir(parents=True, exist_ok=True)
    for item in sorted(src.iterdir()):
        lower = item.name.lower()
        if item.is_dir():
            if lower in ("__pycache__", "cache", "logs", "crash reports"):
                continue
            copy_clean_tree(item, dst / item.name)
            continue
        if item.suffix.lower() in FORBIDDEN_EXTENSIONS or item.suffix.lower() in AUDIO_EXTENSIONS:
            continue
        if lower == "汉化说明.txt":
            continue
        shutil.copy2(item, dst / item.name)


def build_nora_dui_theme() -> bytes:
    """Generate a clean foobar2000 2.x Default UI theme.fth with Nora filling the main window."""
    def pack_chunk(chunk_guid: str, payload: bytes) -> bytes:
        return (
            uuid.UUID(chunk_guid).bytes_le
            + struct.pack("<I", len(payload))
            + hashlib.md5(payload).digest()
            + payload
        )

    status_fmt = b"%codec% | %bitrate% kbps | %samplerate% Hz | %channels% | %playback_time%[ / %length%]"
    chunk0_data = struct.pack("<III", 1, 0, len(status_fmt)) + status_fmt
    menu_bar_guid = uuid.UUID("07c074e0-126f-40c8-9dde-e9f94c51f439").bytes_le
    chunk1_data = struct.pack("<II", 0, 1) + menu_bar_guid + struct.pack("<III", 0x123, 0, 0)
    main_layout_guid = uuid.UUID("6872cafd-f704-4a1f-9223-b1249c4ee2f5").bytes_le
    element_names_guid = uuid.UUID("9cf8150d-f2e6-420c-85ee-13256771d0dd").bytes_le
    nora_guid_bytes = NORA_PANEL_GUID.bytes_le
    nora_name = b"Nora"
    names_payload = struct.pack("<I", 1) + nora_guid_bytes + struct.pack("<I", len(nora_name)) + nora_name
    chunk2_data = (
        struct.pack("<I", 2)
        + main_layout_guid + struct.pack("<I", len(nora_guid_bytes)) + nora_guid_bytes
        + element_names_guid + struct.pack("<I", len(names_payload)) + names_payload
    )
    chunk3_data = struct.pack("<I", 0)
    chunk4_data = bytes.fromhex(
        "04000000"
        "e78bd35d8aff6f41882da48e318785b200000080"
        "c140fc16ba1c8543933be9327f6e351fffffff80"
        "4280f9d26a3e3a42b8666501fea975930066cc80"
        "6ba3e1eb0a7e9a468ec5cf03129040b50078d780"
    )
    header = uuid.UUID("ada0ba98-36d4-4a16-8e14-415f73b4cb21").bytes_le + struct.pack("<I", 5)
    return (
        header
        + pack_chunk("3670c62d-2cc8-4762-97a0-2440abe8518d", chunk0_data)
        + pack_chunk("4f958346-b4d5-484c-aaca-2eb6fe004a49", chunk1_data)
        + pack_chunk("16691d51-440b-4e55-a459-f1afa3ebf343", chunk2_data)
        + pack_chunk("779e8557-2f11-4099-a04d-527d1b61742a", chunk3_data)
        + pack_chunk("598cee8c-8a8d-488d-aa95-ca5bda02622d", chunk4_data)
    )


def write_clean_config_sqlite(db_path: Path, use_columns_ui: bool, has_columns_ui: bool) -> None:
    """Create a fresh, privacy-clean foobar2000 2.x config.sqlite ready for click-and-play launch."""
    if db_path.exists():
        db_path.unlink()
    conn = sqlite3.connect(db_path)
    try:
        cur = conn.cursor()
        cur.execute("CREATE TABLE config (name TEXT PRIMARY KEY, value)")
        cur.execute("CREATE TABLE configStrings (name TEXT PRIMARY KEY, value TEXT)")
        cur.execute("CREATE TABLE configInts (name TEXT PRIMARY KEY, value INTEGER)")
        cur.execute("CREATE TABLE configReals (name TEXT PRIMARY KEY, value REAL)")
        cur.execute("CREATE TABLE configBlobs (name TEXT PRIMARY KEY, value BLOB)")

        cur.executemany("INSERT INTO config VALUES (?, ?)", [("version", 1), ("version2", 2)])
        cur.executemany(
            "INSERT INTO configInts VALUES (?, ?)",
            [
                ("nora.appearance", 3),
                ("nora.focusLyricFontSize", 38),
                ("nora.lyricFontSize", 38),
                ("nora.lyrics", 1),
                ("nora.reduceMotion", 0),
                ("nora.spectrum", 1),
                ("nora.startView", 0),
                ("nora.translatedLyrics", 1),
                ("nora.vuReference", -12),
                ("nora.waveform", 1),
                ("core.activePlaylistIndex", 0),
                ("core.configVersion", 2000),
            ],
        )

        selected_ui = CUI_MODULE_GUID.bytes_le if use_columns_ui else DUI_MODULE_GUID.bytes_le
        known_modules = [DUI_MODULE_GUID.bytes_le]
        if has_columns_ui:
            known_modules.insert(0, CUI_MODULE_GUID.bytes_le)
        known_blob = struct.pack("<I", len(known_modules)) + b"".join(known_modules)
        placement_blob = struct.pack(
            "<IIIiiiiiiiiII",
            44, 0, 1, -1, -1, -1, -1, 100, 56, 1540, 936, 96, 96,
        )
        cur.executemany(
            "INSERT INTO configBlobs VALUES (?, ?)",
            [
                ("cfg_var.094A28DA-C6E8-4392-BAF1-AD0F29E5B303", selected_ui),
                ("cfg_var.AD13B1D4-A6F7-425E-A93B-2A3C7DC37A93", known_blob),
                ("cfg_var.64DCCFA1-B289-407A-BD59-98841A205717", placement_blob),
            ],
        )
        conn.commit()
    finally:
        conn.close()


def install_verified_eslyric_searchers(profile: Path) -> None:
    """Replace ESLyric's outdated/dead built-in searchers with verified NetEase/QQ/Kugou/LRCLIB scripts."""
    if not ESLYRIC_SEARCHERS_DIR.is_dir():
        return
    searcher_dir = profile / "eslyric-data" / "scripts" / "searcher"
    searcher_dir.mkdir(parents=True, exist_ok=True)
    for item in list(searcher_dir.iterdir()):
        if item.is_dir():
            shutil.rmtree(item, ignore_errors=True)
        elif item.is_file():
            item.unlink(missing_ok=True)
    for script in sorted(ESLYRIC_SEARCHERS_DIR.glob("*.js")):
        shutil.copy2(script, searcher_dir / script.name)


def bootstrap_seamless_columns_ui(staging: Path, has_eslyric: bool) -> dict[str, str]:
    """Use foobar2000 itself on an isolated desktop to write an official zero-chrome Columns UI config."""
    harness = ROOT / "build" / "foo_nora_checks.dll"
    if not harness.is_file():
        raise RuntimeError("Run tools/build.py first to build build/foo_nora_checks.dll")

    profile = staging / "profile"
    h_dir = profile / "user-components-x64" / "foo_nora_checks"
    h_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(harness, h_dir / harness.name)

    state_dir = profile / "nora-native"
    state_dir.mkdir(parents=True, exist_ok=True)
    (state_dir / "bootstrap-cui-nora").touch()

    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    user32.CreateDesktopW.argtypes = [
        wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_void_p,
        wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
    ]
    user32.CreateDesktopW.restype = wintypes.HANDLE
    user32.CloseDesktop.argtypes = [wintypes.HANDLE]
    cb_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumDesktopWindows.argtypes = [wintypes.HANDLE, cb_type, wintypes.LPARAM]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user32.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetDlgItem.restype = wintypes.HWND
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]

    kernel32.CreateProcessW.argtypes = [
        wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p,
        wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p, wintypes.LPCWSTR,
        ctypes.POINTER(StartupInfo), ctypes.POINTER(ProcessInfo),
    ]
    kernel32.CreateProcessW.restype = wintypes.BOOL
    kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.WaitForSingleObject.restype = wintypes.DWORD
    kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]

    desk_name = "NoraPortableBootstrap" + str(time.time_ns())
    desk = user32.CreateDesktopW(desk_name, None, None, 0, 0x10000000, None)
    if not desk:
        raise ctypes.WinError(ctypes.get_last_error())

    startup = StartupInfo()
    startup.cb = ctypes.sizeof(startup)
    startup.lpDesktop = desk_name
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 1
    proc_info = ProcessInfo()
    exe = str(staging / "foobar2000.exe")
    cmdline = ctypes.create_unicode_buffer(subprocess.list2cmdline([exe]))
    if not kernel32.CreateProcessW(
        exe, cmdline, None, None, False, 0, None, str(staging),
        ctypes.byref(startup), ctypes.byref(proc_info),
    ):
        user32.CloseDesktop(desk)
        raise ctypes.WinError(ctypes.get_last_error())
    kernel32.CloseHandle(proc_info.hThread)

    def dismiss_dialogs() -> None:
        @cb_type
        def on_win(hwnd, _):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            if owner.value == proc_info.dwProcessId and user32.IsWindowVisible(hwnd):
                klass = ctypes.create_unicode_buffer(64)
                user32.GetClassNameW(hwnd, klass, len(klass))
                if klass.value == "#32770":
                    title_buf = ctypes.create_unicode_buffer(128)
                    user32.GetWindowTextW(hwnd, title_buf, len(title_buf))
                    title_lo = title_buf.value.lower()
                    if any(tok in title_lo for tok in ("foobar", "columns", "appearance", "quick", "select", "information", "提示", "选择")):
                        btn = user32.GetDlgItem(hwnd, 1) or user32.GetDlgItem(hwnd, 2)
                        if btn:
                            user32.PostMessageW(btn, 0x00F5, 0, 0)
            return True
        user32.EnumDesktopWindows(desk, on_win, 0)

    try:
        deadline = time.monotonic() + 20.0
        code = wintypes.DWORD(259)
        while time.monotonic() < deadline:
            dismiss_dialogs()
            kernel32.GetExitCodeProcess(proc_info.hProcess, ctypes.byref(code))
            if code.value != 259:
                break
            time.sleep(0.15)
        if code.value == 259:
            kernel32.TerminateProcess(proc_info.hProcess, 1)
            kernel32.WaitForSingleObject(proc_info.hProcess, 5000)
            raise RuntimeError("Timed out bootstrapping Columns UI configuration")
        if (state_dir / "bootstrap-cui-error.txt").is_file():
            raise RuntimeError((state_dir / "bootstrap-cui-error.txt").read_text(encoding="utf-8").strip())
        if not (state_dir / "bootstrap-cui-done").is_file():
            raise RuntimeError("Columns UI bootstrap did not finish cleanly")
        if not (profile / "configuration" / "foo_ui_columns.dll.cfg").is_file():
            raise RuntimeError("Columns UI did not produce profile/configuration/foo_ui_columns.dll.cfg")
        bootstrap_note = (state_dir / "bootstrap-cui-done").read_text(encoding="utf-8").strip()
    finally:
        exit_code = wintypes.DWORD(259)
        if kernel32.GetExitCodeProcess(proc_info.hProcess, ctypes.byref(exit_code)) and exit_code.value == 259:
            kernel32.TerminateProcess(proc_info.hProcess, 1)
        kernel32.WaitForSingleObject(proc_info.hProcess, 5000)
        kernel32.CloseHandle(proc_info.hProcess)
        user32.CloseDesktop(desk)

        def remove_with_retry(path: Path) -> None:
            for _ in range(25):
                if not path.exists():
                    return
                try:
                    if path.is_dir():
                        shutil.rmtree(path)
                    else:
                        path.unlink()
                    return
                except OSError:
                    time.sleep(0.1)
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            elif path.is_file():
                path.unlink(missing_ok=True)

        remove_with_retry(h_dir)
        remove_with_retry(state_dir)
        for stale in (
            "metadb.sqlite", "playlists-v2.0", "library-v2.0", "cache", "running",
            "config.fb2k-dsp", "version.txt", "theme.fth", "index-data",
        ):
            remove_with_retry(profile / stale)
        if has_eslyric:
            install_verified_eslyric_searchers(profile)
        else:
            remove_with_retry(profile / "eslyric-data")
        cfg_dir = profile / "configuration"
        if cfg_dir.is_dir():
            for cfg_file in list(cfg_dir.iterdir()):
                if cfg_file.name.lower() != "foo_ui_columns.dll.cfg":
                    remove_with_retry(cfg_file)
        # Rewrite a pristine config.sqlite so no host machine device IDs or runtime entries leak
        write_clean_config_sqlite(profile / "config.sqlite", use_columns_ui=True, has_columns_ui=True)
    return {"bootstrap": bootstrap_note}


def verify_component_package() -> Path:
    package = DIST / f"Nora-for-foobar2000-{VERSION}.fb2k-component"
    manifest_path = DIST / "build-manifest.json"
    if not package.is_file() or not manifest_path.is_file():
        raise RuntimeError("Run tools/build.py first to build Nora for foobar2000 component and build-manifest.json")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("version") != VERSION:
        raise RuntimeError("dist/build-manifest.json version does not match version.h")
    if manifest.get("flavor") != "release":
        raise RuntimeError("dist/build-manifest.json is not a release build; run tools/build.py without --debug")
    if manifest.get("source-sha256") != source_sha256():
        raise RuntimeError("dist build is out of date with current sources; run tools/build.py")
    if sha256_file(package) != manifest.get("package-sha256"):
        raise RuntimeError("Component package SHA256 does not match dist/build-manifest.json")
    expected_checks = manifest.get("checks-dll-sha256")
    checks_dll = ROOT / "build" / "foo_nora_checks.dll"
    if expected_checks and checks_dll.is_file() and sha256_file(checks_dll) != expected_checks:
        raise RuntimeError("build/foo_nora_checks.dll does not match dist/build-manifest.json; run tools/build.py")
    return package


def audit_staging(staging: Path) -> list[str]:
    warnings: list[str] = []
    profile = staging / "profile"
    if profile.is_dir():
        has_eslyric = (profile / "user-components-x64" / "foo_uie_eslyric").is_dir()
        for item in profile.iterdir():
            lower = item.name.lower()
            if lower in FORBIDDEN_PROFILE_NAMES:
                raise RuntimeError(f"Personal or runtime profile entry leaked into staging ({item.name})")
            if lower == "eslyric-data" and not has_eslyric:
                raise RuntimeError("Unexpected eslyric-data without foo_uie_eslyric")
        if has_eslyric and (profile / "eslyric-data").is_dir():
            for p in (profile / "eslyric-data").rglob("*"):
                if p.is_file() and p.suffix.lower() in (".lrc", ".krc", ".qrc", ".srt"):
                    raise RuntimeError(f"Cached lyric file leaked into eslyric-data ({p.name})")
    user_components = profile / "user-components-x64"
    if (user_components / "foo_nora_checks").exists() or (user_components / "foo_amber_checks").exists():
        raise RuntimeError("Test harness must not be included in release bundle")
    for path in staging.rglob("*"):
        if not path.is_file():
            continue
        ext = path.suffix.lower()
        if ext in AUDIO_EXTENSIONS:
            raise RuntimeError(f"Audio media file leaked into staging ({path.relative_to(staging)})")
        if ext in FORBIDDEN_EXTENSIONS:
            raise RuntimeError(f"Debug or temporary file leaked into staging ({path.relative_to(staging)})")
        if path.name.lower() == "汉化说明.txt":
            raise RuntimeError(f"Localization note must not be included in portable bundle ({path.relative_to(staging)})")
        if ext in (".sqlite", ".db") and path.resolve() != (profile / "config.sqlite").resolve():
            raise RuntimeError(f"Unexpected database file leaked into staging ({path.relative_to(staging)})")
        if ext in (".cfg", ".ini", ".json", ".txt", ".js", ".xml") and path.stat().st_size <= 2 * 1024 * 1024:
            content = path.read_text(encoding="utf-8", errors="ignore")
            if re.search(r"(?<![A-Za-z])[A-Za-z]:\\", content):
                raise RuntimeError(f"Hardcoded Windows drive path leaked into staging ({path.relative_to(staging)})")
    if not any(
        (staging / rel).is_file()
        for rel in ("license.txt", "foobar2000_license.txt", "doc/license.html")
    ):
        warnings.append("Source player did not contain official license file; verify foobar2000 redistribution terms before public release")
    return warnings


def build_readme_text(seamless_cui: bool, included_extras: list[str]) -> str:
    mode_line = (
        "- Uses Columns UI in zero-toolbar, zero-status-bar light mode; clicking Close minimizes to the system tray (right-click the tray icon to exit).\n"
        if seamless_cui
        else "- Uses Default UI in light mode with Nora pre-configured as the main window panel.\n"
    )
    extras_lower = {c.lower() for c in included_extras}
    extra_lines: list[str] = []
    if "foo_uie_eslyric" in extras_lower:
        extra_lines.append("- Includes ESLyric with curated NetEase, QQ Music, Kugou, and LRCLIB searchers via the magnifying glass button.\n")
    audio_labels = [
        label
        for comp, label in (
            ("foo_input_sacd", "SACD/DSD"),
            ("foo_input_dvda", "DVD-Audio"),
            ("foo_input_tta", "TTA"),
            ("foo_out_asio+dsd", "ASIO+DSD"),
            ("foo_out_asio", "ASIO"),
            ("foo_playcount", "Playback Statistics"),
        )
        if comp in extras_lower
    ]
    if audio_labels:
        extra_lines.append(f"- Includes audio components ({', '.join(audio_labels)}).\n")
    return (
        "foobar2000 + Nora\n"
        "\n"
        "Usage\n"
        "1. Extract this archive to any writable folder.\n"
        "2. Double-click foobar2000.exe to launch.\n"
        "3. Drag audio folders or files onto the window, or click the + button to add music.\n"
        "4. Press T to switch between Light and Dark themes; open Preferences via the bottom-left gear button or Ctrl+P.\n"
        "\n"
        "Notes\n"
        + mode_line
        + "".join(extra_lines)
        + "- Runs in portable mode via portable_mode_enabled; panel data is stored in profile/nora-native.\n"
        "- When local or embedded lyrics are missing, the Nora panel may query music.163.com, y.qq.com, lyrics.kugou.com, and lrclib.net over HTTPS.\n"
        "- Component license and third-party notices are located in profile/user-components-x64/foo_uie_nora.\n"
    )


def package_portable(
    player_exe: Path,
    output_zip: Path,
    include_components: list[str],
    use_columns_ui: bool,
    include_eslyric: bool,
    include_essentials: bool,
    keep_staging: bool,
) -> dict:
    source_exe = player_exe.resolve()
    if not source_exe.is_file() or source_exe.name.lower() != "foobar2000.exe":
        raise RuntimeError("--player must point to foobar2000.exe")
    if not is_pe_x64(source_exe):
        raise RuntimeError("--player must be an x64 build of foobar2000.exe")

    source_dir = source_exe.parent
    package = verify_component_package()

    staging = DIST / "portable-staging" / "foobar2000"
    if staging.parent.exists():
        shutil.rmtree(staging.parent)
    staging.mkdir(parents=True)

    try:
        shutil.copy2(source_exe, staging / source_exe.name)
        for item in sorted(source_dir.iterdir()):
            lower = item.name.lower()
            if item.is_file():
                if item.suffix.lower() == ".dll" or lower in OFFICIAL_DOC_NAMES:
                    shutil.copy2(item, staging / item.name)
            elif item.is_dir() and lower == "components":
                dst_components = staging / item.name
                dst_components.mkdir(parents=True, exist_ok=True)
                for comp_item in sorted(item.iterdir()):
                    if comp_item.is_file() and comp_item.suffix.lower() == ".dll":
                        shutil.copy2(comp_item, dst_components / comp_item.name)
            elif item.is_dir() and lower in ("runtime", "icons", "doc", "equalizer presets"):
                copy_clean_tree(item, staging / item.name)

        (staging / "portable_mode_enabled").touch()

        profile = staging / "profile"
        user_components = profile / "user-components-x64"
        nora_dir = user_components / "foo_uie_nora"
        nora_dir.mkdir(parents=True)
        with zipfile.ZipFile(package) as archive:
            archive.extractall(nora_dir)

        source_user_components = source_dir / "profile" / "user-components-x64"
        requested = list(include_components)

        def add_if_present(name: str, front: bool = False) -> None:
            if not (source_user_components / name).is_dir():
                return
            if any(c.strip().lower() == name.lower() for c in requested):
                return
            if front:
                requested.insert(0, name)
            else:
                requested.append(name)

        if use_columns_ui:
            add_if_present("foo_ui_columns", front=True)
        if include_eslyric:
            add_if_present("foo_uie_eslyric")
        if include_essentials:
            for comp in DEFAULT_ESSENTIAL_COMPONENTS:
                add_if_present(comp)
            # Prefer foo_out_asio+dsd (supports both PCM ASIO and native DSD); fall back to foo_out_asio
            if (source_user_components / "foo_out_asio+dsd").is_dir():
                add_if_present("foo_out_asio+dsd")
            elif (source_user_components / "foo_out_asio").is_dir():
                add_if_present("foo_out_asio")

        included_extras: list[str] = []
        for name in requested:
            clean_name = name.strip()
            if not clean_name or "/" in clean_name or "\\" in clean_name or clean_name in (".", ".."):
                raise RuntimeError(f"Invalid component folder name {name}")
            if clean_name.lower() in ("foo_uie_nora", "foo_nora_checks", "foo_uie_amber", "foo_amber_checks"):
                continue
            src_comp = source_user_components / clean_name
            if not src_comp.is_dir():
                raise RuntimeError(f"Requested component not found in source player ({clean_name})")
            copy_clean_tree(src_comp, user_components / clean_name)
            included_extras.append(clean_name)

        has_cui = any(c.lower() == "foo_ui_columns" for c in included_extras)
        has_eslyric = any(c.lower() == "foo_uie_eslyric" for c in included_extras)
        seamless_cui = use_columns_ui and has_cui
        bootstrap_info: dict[str, str] = {}

        if seamless_cui:
            write_clean_config_sqlite(profile / "config.sqlite", use_columns_ui=True, has_columns_ui=True)
            bootstrap_info = bootstrap_seamless_columns_ui(staging, has_eslyric)
        else:
            (profile / "theme.fth").write_bytes(build_nora_dui_theme())
            write_clean_config_sqlite(profile / "config.sqlite", use_columns_ui=False, has_columns_ui=has_cui)
            if has_eslyric:
                install_verified_eslyric_searchers(profile)

        license_file = ROOT / "LICENSE"
        if license_file.is_file():
            shutil.copy2(license_file, nora_dir / "LICENSE.txt")
        (staging / "README.txt").write_text(build_readme_text(seamless_cui, included_extras), encoding="utf-8")

        warnings = audit_staging(staging)

        output_zip.parent.mkdir(parents=True, exist_ok=True)
        tmp_zip = output_zip.with_suffix(output_zip.suffix + ".tmp")
        if tmp_zip.exists():
            tmp_zip.unlink()

        file_count = 0
        root_prefix = staging.name
        with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
            for path in sorted(staging.rglob("*")):
                if path.is_file():
                    rel = path.relative_to(staging).as_posix()
                    info = zipfile.ZipInfo(f"{root_prefix}/{rel}", date_time=(2020, 1, 1, 0, 0, 0))
                    info.compress_type = zipfile.ZIP_DEFLATED
                    info.external_attr = 0o644 << 16
                    archive.writestr(info, path.read_bytes())
                    file_count += 1
        os.replace(tmp_zip, output_zip)

        summary = {
            "version": VERSION,
            "output": str(output_zip),
            "files": file_count,
            "size-bytes": output_zip.stat().st_size,
            "sha256": sha256_file(output_zip),
            "included-components": ["foo_uie_nora", *included_extras],
            "ui-host": "Columns UI (seamless)" if seamless_cui else "Default UI",
            "bootstrap": bootstrap_info.get("bootstrap", ""),
            "click-and-play": True,
            "warnings": warnings,
        }
        return summary
    finally:
        if not keep_staging and staging.parent.exists():
            shutil.rmtree(staging.parent, ignore_errors=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", type=Path, required=True, help="Path to local x64 foobar2000.exe")
    parser.add_argument(
        "--output",
        type=Path,
        default=DIST / "foobar2000-Nora.zip",
        help="Destination zip path",
    )
    parser.add_argument(
        "--include-component",
        action="append",
        default=[],
        help="Optional user component directory name under profile/user-components-x64 to include",
    )
    parser.add_argument(
        "--no-columns-ui",
        action="store_true",
        help="Use Default UI instead of auto-configuring seamless zero-chrome Columns UI",
    )
    parser.add_argument(
        "--no-eslyric",
        action="store_true",
        help="Do not auto-include foo_uie_eslyric from the source player",
    )
    parser.add_argument(
        "--minimal",
        action="store_true",
        help="Do not auto-include extra audio decoders/output/statistics components",
    )
    parser.add_argument(
        "--keep-staging",
        action="store_true",
        help="Keep dist/portable-staging after creating the zip archive",
    )
    args = parser.parse_args()

    summary = package_portable(
        args.player,
        args.output,
        args.include_component,
        not args.no_columns_ui,
        not args.no_eslyric,
        not args.minimal,
        args.keep_staging,
    )
    print(json.dumps(summary, ensure_ascii=False, indent=2), flush=True)


if __name__ == "__main__":
    main()
