"""Verify foobar2000-shix build artifacts, static rules, preview renders, and isolated portable foobar2000 x64 host."""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time
import zipfile

from release import VERSION, source_sha256

ROOT = Path(__file__).resolve().parents[1]
PREVIEWS = ROOT / "previews"
SNAPSHOTS = PREVIEWS / "snapshots"
HOST_PREVIEWS = PREVIEWS / "host"
REPORTS = PREVIEWS / "reports"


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


class DesktopProcess:
    def __init__(self, args: list[str], cwd: Path, desktop: str):
        self.api = ctypes.WinDLL("kernel32", use_last_error=True)
        self.api.CreateProcessW.argtypes = [
            wintypes.LPCWSTR, wintypes.LPWSTR, ctypes.c_void_p, ctypes.c_void_p,
            wintypes.BOOL, wintypes.DWORD, ctypes.c_void_p, wintypes.LPCWSTR,
            ctypes.POINTER(StartupInfo), ctypes.POINTER(ProcessInfo),
        ]
        self.api.CreateProcessW.restype = wintypes.BOOL
        self.api.CloseHandle.argtypes = [wintypes.HANDLE]
        self.api.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        self.api.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        self.api.WaitForSingleObject.restype = wintypes.DWORD
        self.api.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]

        startup = StartupInfo()
        startup.cb = ctypes.sizeof(startup)
        startup.lpDesktop = desktop
        startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 1
        info = ProcessInfo()
        command = ctypes.create_unicode_buffer(subprocess.list2cmdline(args))
        if not self.api.CreateProcessW(
            args[0], command, None, None, False, 0, None, str(cwd),
            ctypes.byref(startup), ctypes.byref(info),
        ):
            raise ctypes.WinError(ctypes.get_last_error())
        self.handle = info.hProcess
        self.pid = info.dwProcessId
        self.api.CloseHandle(info.hThread)

    def poll(self):
        code = wintypes.DWORD()
        if not self.api.GetExitCodeProcess(self.handle, ctypes.byref(code)):
            raise ctypes.WinError(ctypes.get_last_error())
        return None if code.value == 259 else code.value

    def terminate(self):
        self.api.TerminateProcess(self.handle, 1)

    def wait(self, timeout: float):
        result = self.api.WaitForSingleObject(self.handle, int(timeout * 1000))
        if result == 258:
            raise TimeoutError("Isolated process did not exit")
        if result != 0:
            raise ctypes.WinError(ctypes.get_last_error())
        return self.poll()

    def close(self):
        self.api.CloseHandle(self.handle)


class PrivateDesktop:
    def __init__(self):
        self.api = ctypes.WinDLL("user32", use_last_error=True)
        self.api.CreateDesktopW.argtypes = [
            wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_void_p,
            wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
        ]
        self.api.CreateDesktopW.restype = wintypes.HANDLE
        self.api.CloseDesktop.argtypes = [wintypes.HANDLE]
        self.cb_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        self.api.EnumDesktopWindows.argtypes = [wintypes.HANDLE, self.cb_type, wintypes.LPARAM]
        self.api.EnumChildWindows.argtypes = [wintypes.HWND, self.cb_type, wintypes.LPARAM]
        self.api.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        self.api.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        self.api.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
        self.api.GetDlgItem.argtypes = [wintypes.HWND, ctypes.c_int]
        self.api.GetDlgItem.restype = wintypes.HWND
        self.api.IsWindowVisible.argtypes = [wintypes.HWND]
        self.api.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self.api.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.name = "ShixNativeCheck" + str(time.time_ns())
        self.handle = self.api.CreateDesktopW(self.name, None, None, 0, 0x10000000, None)
        if not self.handle:
            raise ctypes.WinError(ctypes.get_last_error())

    def close(self):
        self.api.CloseDesktop(self.handle)

    def windows(self, pid: int) -> list[dict]:
        result = []

        def describe(window):
            title = ctypes.create_unicode_buffer(1024)
            klass = ctypes.create_unicode_buffer(256)
            self.api.GetWindowTextW(window, title, len(title))
            self.api.GetClassNameW(window, klass, len(klass))
            return {
                "handle": int(window),
                "title": title.value,
                "class": klass.value,
                "visible": bool(self.api.IsWindowVisible(window)),
            }

        @self.cb_type
        def root(window, _):
            owner = wintypes.DWORD()
            self.api.GetWindowThreadProcessId(window, ctypes.byref(owner))
            if owner.value == pid:
                item = describe(window)
                children = []

                @self.cb_type
                def child(ctrl, _):
                    children.append(describe(ctrl))
                    return True

                self.api.EnumChildWindows(window, child, 0)
                item["children"] = children
                result.append(item)
            return True

        ctypes.set_last_error(0)
        if not self.api.EnumDesktopWindows(self.handle, root, 0) and ctypes.get_last_error():
            raise ctypes.WinError(ctypes.get_last_error())
        return result

    def complete_first_run(self, pid: int) -> None:
        for item in self.windows(pid):
            text = (item["title"] + " " + " ".join(c["title"] for c in item["children"])).lower()
            setup = (
                (("default user interface" in text or "默认用户界面" in text) and "columns ui" in text)
                or any(
                    label in text
                    for label in (
                        "quick appearance", "快速外观", "choose user interface", "选择用户界面",
                        "发现新的用户界面模块", "选择要使用的用户界面模块", "new user interface modules",
                    )
                )
            )
            if item["class"] == "#32770" and setup:
                btn = self.api.GetDlgItem(item["handle"], 1)
                if btn:
                    self.api.PostMessageW(btn, 0x00F5, 0, 0)


def generate_test_wav(path: Path, seconds: float = 2.0, freq: float = 440.0) -> None:
    import math
    rate = 44100
    frames = int(rate * seconds)
    data = bytearray()
    for i in range(frames):
        val = int(12000 * math.sin(2.0 * math.pi * freq * i / rate))
        data.extend(struct.pack("<hh", val, val))
    byte_rate = rate * 4
    header = struct.pack(
        "<4sI4s4sIHHIIHH4sI",
        b"RIFF", 36 + len(data), b"WAVE", b"fmt ", 16, 1, 2, rate, byte_rate, 4, 16, b"data", len(data),
    )
    path.write_bytes(header + data)


def run_host_session(runtime: Path, arguments: list[str], report: dict, keep_frames: bool = False) -> None:
    profile = runtime / "profile"
    desktop = PrivateDesktop()
    process: DesktopProcess | None = None
    receipt = profile / "shix-native/component-status.json"
    eslyric_dialog_closed = False
    try:
        process = DesktopProcess([str(runtime / "foobar2000.exe"), *arguments], runtime, desktop.name)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline and process.poll() is None and not receipt.exists():
            desktop.complete_first_run(process.pid)
            time.sleep(0.2)
        if not receipt.is_file():
            report.update({"loaded": False, "exit-code": process.poll(), "windows": desktop.windows(process.pid)})
            raise RuntimeError("Native host did not acknowledge component loading")
        report.update({"loaded": True, "receipt": json.loads(receipt.read_text(encoding="utf-8"))})
        if report["receipt"].get("version") != VERSION:
            raise RuntimeError("Isolated player loaded a different component version")
        print("Isolated foobar component load passed", flush=True)
        if (profile / "shix-native/check-eslyric").exists():
            # ESLyric creates its bundled scripts on startup. Replace only the
            # disposable player's sources so search/selection needs no network.
            for script in (profile / "eslyric-data/scripts/searcher").glob("*.js"):
                shutil.copy2(ROOT / "tests/eslyric_source.js", script)

        result_path = profile / "shix-native/host-check-results.json"
        deadline = time.monotonic() + 90
        progress = -1
        completed = False
        while time.monotonic() < deadline:
            desktop.complete_first_run(process.pid)
            marker = profile / "shix-native/eslyric-search-opening"
            verified = profile / "shix-native/eslyric-search-verified"
            if marker.exists() and not verified.exists():
                for window in desktop.windows(process.pid):
                    title = window["title"].lower()
                    if window["visible"] and window["class"] == "#32770" and (
                        "search" in title or "搜索" in title
                    ):
                        report["eslyric-search-dialog"] = window
                        (profile / "shix-native/eslyric-search-dialog.json").write_text(
                            json.dumps(window, ensure_ascii=False, indent=2), encoding="utf-8")
                        lists = [child for child in window["children"] if child["class"] == "libPPUI:CListControl"]
                        if lists and time.time() - marker.stat().st_mtime > 3:
                            control = lists[0]["handle"]
                            rect = wintypes.RECT()
                            desktop.api.GetClientRect(control, ctypes.byref(rect))
                            point = (42 << 16) | min(160, rect.right // 2)
                            desktop.api.PostMessageW(control, 0x0201, 1, point)
                            desktop.api.PostMessageW(control, 0x0202, 0, point)
                            desktop.api.PostMessageW(control, 0x0203, 1, point)
                            desktop.api.PostMessageW(control, 0x0202, 0, point)
                            desktop.api.PostMessageW(control, 0x0100, 0x23, 0)
                            desktop.api.PostMessageW(control, 0x0101, 0x23, 0)
                            desktop.api.PostMessageW(control, 0x0100, 0x0D, 0)
                            desktop.api.PostMessageW(control, 0x0101, 0x0D, 0)
                            verified.write_text(window["title"], encoding="utf-8")
                        break
            if not eslyric_dialog_closed and verified.exists() and (profile / "shix-native/eslyric-selection-verified").exists():
                dialog = report.get("eslyric-search-dialog")
                if dialog:
                    desktop.api.PostMessageW(dialog["handle"], 0x0010, 0, 0)
                    eslyric_dialog_closed = True
            if result_path.exists():
                try:
                    results = json.loads(result_path.read_text(encoding="utf-8"))
                except json.JSONDecodeError:
                    time.sleep(0.1)
                    continue
                report["integration"] = results
                if results.get("error"):
                    raise RuntimeError(results["error"])
                phase = results.get("phase", 0)
                if phase != progress:
                    print(f"Real host checks phase {phase}", flush=True)
                    progress = phase
                if results.get("completed"):
                    metrics = profile / "shix-native/window-performance.json"
                    if metrics.is_file():
                        report["window-performance"] = json.loads(metrics.read_text(encoding="utf-8"))
                    HOST_PREVIEWS.mkdir(parents=True, exist_ok=True)
                    REPORTS.mkdir(parents=True, exist_ok=True)
                    for name in ("spectrum-levels.json", "playlist-menu.json"):
                        src = profile / "shix-native" / name
                        if src.is_file():
                            shutil.copy2(src, REPORTS / name)
                    for name in (
                        "native-host-coverflow.png",
                        "native-host-coverflow-playing.png",
                        "native-host-gallery-tracks.png",
                        "reference-layout-dpi125.png",
                        "reference-coverflow-dpi125.png",
                        "reference-wall-dpi125.png",
                        "native-host-detail.png",
                        "native-host-restored.png",
                        "native-host-album-wall.png",
                        "native-host-playlist-art.png",
                        "native-host-embedded-art.png",
                        "native-host-eslyric.png",
                    ):
                        src = profile / "shix-native" / name
                        if src.is_file():
                            shutil.copy2(src, HOST_PREVIEWS / name)
                    preferences_image = profile / "shix-native/native-preferences.bmp"
                    motion = profile / "shix-native/audio-motion"
                    if keep_frames and motion.is_dir():
                        shutil.copytree(motion, HOST_PREVIEWS / "audio-motion", dirs_exist_ok=True)
                    if preferences_image.is_file():
                        from PIL import Image
                        with Image.open(preferences_image) as image:
                            image.save(HOST_PREVIEWS / "native-preferences.png")
                    print(f"{len(results['checks'])} real foobar host checks passed", flush=True)
                    completed = True
                    break
            if process.poll() is not None:
                break
            time.sleep(0.15)
        if not completed:
            report["windows"] = desktop.windows(process.pid)
            raise RuntimeError("Real host integration checks did not complete")
    finally:
        try:
            if process is not None:
                if process.poll() is None:
                    for item in desktop.windows(process.pid):
                        if item["visible"] and item["class"] != "#32770" and "foobar2000" in item["title"].lower():
                            desktop.api.PostMessageW(item["handle"], 0x0010, 0, 0)
                    try:
                        process.wait(timeout=6)
                        report["normal-shutdown"] = process.poll() == 0
                    except TimeoutError:
                        report["normal-shutdown"] = False
                        process.terminate()
                else:
                    report["normal-shutdown"] = process.poll() == 0
                try:
                    process.wait(timeout=15)
                finally:
                    process.close()
        finally:
            desktop.close()
    if not report.get("normal-shutdown"):
        raise RuntimeError("Isolated native host did not shut down normally")


def isolated_host(source: Path, package: Path, report: dict, eslyric: Path | None = None, keep_frames: bool = False) -> None:
    source = source.resolve()
    if not source.is_file() or source.name.lower() != "foobar2000.exe":
        raise RuntimeError("--player must point to foobar2000.exe")
    runtime = ROOT / ".runtime" / ("host-check-" + str(time.time_ns()))
    runtime.mkdir(parents=True)
    for path in source.parent.iterdir():
        if path.is_file() and (path.suffix.lower() == ".dll" or path.name.lower() == "foobar2000.exe"):
            shutil.copy2(path, runtime / path.name)
    for folder in ("components", "runtime"):
        if (source.parent / folder).is_dir():
            shutil.copytree(source.parent / folder, runtime / folder)
    (runtime / "portable_mode_enabled").touch()

    profile = runtime / "profile"
    components = profile / "user-components-x64"
    dest = components / "foo_uie_shix"
    dest.mkdir(parents=True)
    with zipfile.ZipFile(package) as archive:
        archive.extractall(dest)

    harness = ROOT / "build/foo_shix_checks.dll"
    if not harness.is_file():
        raise RuntimeError("Run tools/build.py to build foo_shix_checks.dll")
    h_dest = components / "foo_shix_checks"
    h_dest.mkdir(parents=True)
    shutil.copy2(harness, h_dest / harness.name)

    state_dir = profile / "shix-native"
    state_dir.mkdir(parents=True)
    (state_dir / "run-host-checks").touch()
    if eslyric:
        provider = components / "foo_uie_eslyric"
        provider.mkdir()
        shutil.copy2(eslyric, provider / "foo_uie_eslyric.dll")
        (state_dir / "check-eslyric").touch()
        report["eslyric-validation"] = "Isolated deterministic source through the installed ESLyric component and native search UI"

    music_dir = runtime / "music"
    music_dir.mkdir()
    tag_fixtures = music_dir / "tag-checks"
    tag_fixtures.mkdir()
    for name in ("first.wav", "second.wav", "third.wav"):
        generate_test_wav(tag_fixtures / name, 0.25)
    fixtures_src = ROOT / "fixtures"
    if fixtures_src.is_dir():
        shutil.copytree(fixtures_src, music_dir / "fixtures")
        fixtures = sorted(
            path for path in (music_dir / "fixtures").rglob("*")
            if path.is_file() and path.suffix.lower() in {".wav", ".flac"}
        )
    else:
        from PIL import Image, ImageDraw
        fixtures = []
        palettes = [
            ((38, 62, 94), (218, 166, 92)),
            ((86, 46, 52), (228, 194, 134)),
            ((42, 74, 62), (196, 172, 118)),
        ]
        for idx, (freq, (bg, fg)) in enumerate(zip((261.6, 329.6, 392.0), palettes), start=1):
            album_dir = music_dir / "fixtures" / f"0{idx}-sample"
            album_dir.mkdir(parents=True, exist_ok=True)
            img = Image.new("RGB", (512, 512), bg)
            draw = ImageDraw.Draw(img)
            for step in range(0, 512, 16):
                blend = step / 512.0
                color = tuple(int(bg[c] * (1.0 - blend) + fg[c] * blend) for c in range(3))
                draw.rectangle((0, step, 512, step + 16), fill=color)
            draw.ellipse((96, 96, 416, 416), fill=bg, outline=fg, width=10)
            img.save(album_dir / "cover.jpg", quality=92)
            wav = album_dir / f"01-sample-{idx}.wav"
            generate_test_wav(wav, 3.0, freq)
            fixtures.append(wav)
    report["has-flac-fixture"] = any(path.suffix.lower() == ".flac" for path in fixtures)
    # Attach bilingual LRC next to the first synthetic WAV fixture
    first_lrc_audio = next((path for path in fixtures if path.suffix.lower() == ".wav"), fixtures[0])
    first_lrc = first_lrc_audio.with_suffix(".lrc")
    first_lrc.write_text(
        "[00:00.00]细雨把十字路口磨成一面暗镜\n"
        "[00:00.00]Fine rain polishes the crossing into a dark mirror\n"
        "[00:06.00]红蓝霓虹在湿润柏油路面拉长\n"
        "[00:06.00]Crimson and cyan stretch across wet asphalt\n"
        "[00:12.00]木吉他拨动雨滴间克制的和弦\n"
        "[00:12.00]Acoustic chords breathe softly through the rain\n"
        "[00:18.00]朱红印记在墨色雾气中微亮\n"
        "[00:18.00]A vermilion moon glows against charcoal mist\n"
        "[00:24.00]一切都在水墨留白里安静生长\n"
        "[00:24.00]Everything rests in calm negative space\n"
        "[00:30.00]夜色把归途折进最后一段副歌\n"
        "[00:30.00]The night folds our way home into the final refrain\n",
        encoding="utf-8",
    )

    report["host"] = {"loaded": False, "runtime": str(runtime.relative_to(ROOT))}
    run_host_session(runtime, ["/add", *map(str, fixtures)], report["host"], keep_frames)

    state_dir = runtime / "profile/shix-native"
    saved_state = json.loads((state_dir / "state.json").read_text(encoding="utf-8"))
    active_browse = saved_state.get("browsing", {}).get(saved_state.get("last_playlist", ""), {})
    saved_anchor = active_browse.get("detail_track", "")
    shutdown_anchor = (state_dir / "shutdown-browse-anchor").read_text(encoding="utf-8")
    if not saved_anchor or saved_anchor != shutdown_anchor:
        raise RuntimeError("Native panel did not persist the final album browsing anchor during shutdown")
    (state_dir / "expected-browse-anchor").write_text(saved_anchor, encoding="utf-8")

    # Portable relocation test: copy entire portable folder to a fresh path and re-launch
    relocated = ROOT / ".runtime" / ("host-relocated-" + str(time.time_ns()))
    shutil.copytree(runtime, relocated)
    for name in ("component-status.json", "host-check-results.json"):
        (relocated / "profile/shix-native" / name).unlink(missing_ok=True)
    relocated_state = relocated / "profile/shix-native"
    shutil.copy2(relocated_state / "state.json", relocated_state / "state.json.bak")
    (relocated_state / "state.json.corrupt").unlink(missing_ok=True)
    (relocated_state / "state.json").write_text('{"browsing": {"interrupted": {}', encoding="utf-8")
    report["host"]["relocation"] = {"loaded": False, "runtime": str(relocated.relative_to(ROOT))}
    run_host_session(relocated, [], report["host"]["relocation"], keep_frames)
    repaired = json.loads((relocated_state / "state.json").read_text(encoding="utf-8"))
    if repaired.get("last_playlist") != saved_state.get("last_playlist") or not (relocated_state / "state.json.corrupt").is_file():
        raise RuntimeError("The relocated host did not repair its interrupted settings file from backup")
    report["host"]["relocation"]["settings-recovered"] = True

    # Keep only the latest isolated copies to prevent unbounded .runtime growth
    runtime_root = ROOT / ".runtime"
    if runtime_root.is_dir():
        old_dirs = sorted(
            (p for p in runtime_root.iterdir() if p.is_dir() and p not in (runtime, relocated)),
            key=lambda p: p.stat().st_mtime_ns,
        )
        for stale in old_dirs:
            shutil.rmtree(stale, ignore_errors=True)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--player", type=Path, help="Optional path to portable foobar2000.exe for isolated host checks")
    parser.add_argument("--eslyric", type=Path, help="Optional ESLyric DLL to validate in the isolated player")
    parser.add_argument("--keep-frames", action="store_true", help="Keep intermediate motion PNG frame sequences after verification")
    args = parser.parse_args()

    report = {"completed": False, "checks": [], "host": {"loaded": False}}
    REPORTS.mkdir(parents=True, exist_ok=True)
    SNAPSHOTS.mkdir(parents=True, exist_ok=True)
    output = REPORTS / "native-checks.json"

    def check(condition: bool, name: str) -> None:
        report["checks"].append({"name": name, "passed": bool(condition)})
        if not condition:
            raise RuntimeError(name)

    try:
        manifest = json.loads((ROOT / "dist/build-manifest.json").read_text(encoding="utf-8"))
        package = ROOT / f"dist/foobar2000-shix-{VERSION}.fb2k-component"
        report["version"] = VERSION

        check(manifest["version"] == VERSION, "release version matches version.h")
        check(manifest["source-sha256"] == source_sha256(), "build manifest matches current native sources")
        check(
            manifest["preview-sha256"] == hashlib.sha256((ROOT / "dist/shix_native_preview.exe").read_bytes()).hexdigest(),
            "preview executable matches build manifest",
        )
        check(hashlib.sha256(package.read_bytes()).hexdigest() == manifest["package-sha256"], "package SHA256 matches manifest")

        with zipfile.ZipFile(package) as archive:
            check("foo_uie_shix.dll" in archive.namelist(), "package contains foo_uie_shix.dll")
            dll = archive.read("foo_uie_shix.dll")
            check(hashlib.sha256(dll).hexdigest() == manifest["component-sha256"], "packaged DLL matches dist binary")
            pe_off = struct.unpack_from("<I", dll, 0x3C)[0]
            check(dll[pe_off : pe_off + 4] == b"PE\0\0" and struct.unpack_from("<H", dll, pe_off + 4)[0] == 0x8664, "component DLL is x64")
            check(b"foobar2000_get_interface" in dll, "foobar2000_get_interface export present")

        view_report = ROOT / "build/view-checks.txt"
        if view_report.read_text(encoding="utf-8").strip() == "Native view tests pending":
            result = subprocess.run(
                [str(ROOT / "build/view-tests.exe")], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                timeout=120, creationflags=subprocess.CREATE_NO_WINDOW,
            )
            print(result.stdout.decode("utf-8", errors="replace").strip(), flush=True)
            result.check_returncode()
            view_report.write_bytes(result.stdout)

        for name in ("core", "view"):
            text = (ROOT / "build" / (name + "-checks.txt")).read_text(encoding="utf-8")
            count = int(re.search(r"(\d+) native", text)[1])
            report[name] = {"passed": count}
            check(count > 0, name + " checks passed")

        subprocess.run(
            [str(ROOT / "dist/shix_native_preview.exe"), "--snapshot", str(SNAPSHOTS)],
            check=True,
            timeout=45,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        metrics_src = SNAPSHOTS / "render-metrics.json"
        if metrics_src.is_file():
            metrics_src.replace(REPORTS / "render-metrics.json")

        from PIL import Image, ImageChops, ImageStat
        expected_images = [
            ("shix-01-coverflow.png", (1440, 900)),
            ("shix-07-coverflow-tracks.png", (1440, 900)),
            ("shix-gallery-tracks-dpi125.png", (1920, 1125)),
            ("shix-coverflow-dpi125.png", (1920, 1125)),
            ("shix-wall-dpi125.png", (1920, 1125)),
            ("shix-lyrics-single.png", (1440, 900)),
            ("shix-02-album-wall.png", (1440, 900)),
            ("shix-03-detail-editorial.png", (1440, 900)),
            ("shix-04-queue-popover.png", (1440, 900)),
            ("shix-05-immersive-lyrics.png", (1440, 900)),
            ("shix-lyrics-compact.png", (640, 480)),
            ("shix-lyrics-search.png", (1000, 700)),
            ("shix-06-detail-sleeve-vol.png", (1440, 900)),
            ("shix-1600x1000.png", (1600, 1000)),
            ("shix-1000x700.png", (1000, 700)),
            ("shix-640x480.png", (640, 480)),
            ("shix-dock-seek.png", (1440, 900)),
            ("shix-dock-volume.png", (640, 480)),
            ("shix-1440x900-dpi150.png", (2160, 1350)),
            ("shix-theme-graphite.png", (1440, 900)),
            ("shix-08-list-mode.png", (1440, 900)),
            ("shix-theme-silver.png", (1440, 900)),
            ("shix-theme-silver-wall.png", (1440, 900)),
            ("shix-theme-silver-list.png", (1440, 900)),
            ("shix-theme-silver-detail.png", (1440, 900)),
            ("shix-theme-silver-lyrics.png", (1440, 900)),
            ("shix-compact-lyrics.png", (640, 480)),
            ("shix-compact-detail.png", (640, 480)),
            ("shix-320-detail.png", (320, 600)),
            ("shix-320-short.png", (320, 300)),
            ("shix-long-title.png", (640, 480)),
            ("shix-compact-queue.png", (640, 480)),
            ("shix-scrolled-overview.png", (1000, 700)),
            ("shix-empty-light.png", (1440, 900)),
            ("shix-empty-coverflow.png", (1440, 900)),
            ("shix-empty-dark.png", (1440, 900)),
        ]
        for fname, size in expected_images:
            with Image.open(SNAPSHOTS / fname) as img:
                check(img.size == size, f"{fname} size {size[0]}x{size[1]}")
                check(len(img.getcolors(img.width * img.height) or []) > 200, f"{fname} renders rich visual content")

        # Check continuity when leaving a scrolled wall, reversing, and changing to a third page.
        motion = SNAPSHOTS / "browse-motion"
        for start, following, settled in ((20, 24, 30), (42, 46, 52), (64, 68, 74), (77, 78, 89), (79, 82, 89)):
            frames = []
            for frame in (start - 1, start, following, settled):
                with Image.open(motion / f"frame-{frame}.png") as image:
                    frames.append(image.convert("RGB"))
            page = (214, 58, 1176, 828)
            check(all(ImageChops.difference(frames[a], frames[b]).crop(page).getbbox() is not None
                      for a, b in ((0, 1), (1, 2), (2, 3))),
                  f"browse transition {start} renders smooth intermediate frames before settling")
            delta = ImageChops.difference(frames[0], frames[3])
            check(all(max(hi for lo, hi in delta.crop(rect).getextrema()) <= 4 for rect in
                      ((0, 0, 214, 900), (1176, 0, 1440, 900))),
                  f"browse transition {start} leaves full-height library, lyrics and instruments unchanged")

        if not args.keep_frames:
            for frames_dir in (SNAPSHOTS / "browse-motion", SNAPSHOTS / "coverflow-motion"):
                shutil.rmtree(frames_dir, ignore_errors=True)

        with Image.open(SNAPSHOTS / "shix-01-coverflow.png") as image:
            waveform = image.convert("RGB").crop((470, 848, 1165, 880))
            colored = sum(r > g * 1.08 and g > b * 1.08 and r > 110 for r, g, b in waveform.getdata())
            remaining = sum(45 < r < 165 and abs(r - g) < 18 and abs(g - b) < 22
                            for r, g, b in waveform.getdata())
            check(colored > 80 and remaining > 800,
                  "resting playback bar shows persistent played and remaining waveform envelopes")

        # Static audit across foobar2000-shix sources and docs
        project_root = ROOT
        for path in project_root.rglob("*"):
            if not path.is_file():
                continue
            rel_parts = path.relative_to(project_root).parts
            if any(part in (".git", ".deps", ".runtime", "build", "dist", "previews", "fixtures", "__pycache__", "prototype") for part in rel_parts):
                continue
            if path.suffix in (".cpp", ".h", ".py", ".js", ".md", ".json", ".yml", ".yaml"):
                data = path.read_text(encoding="utf-8")
                check("\u00b7" not in data and "\uff1a" not in data, "punctuation rule " + str(path.relative_to(project_root)))
                check(re.search(r"(?<![A-Za-z0-9])[A-Za-z]:(?:\\|/(?!/))", data) is None, "portable path rule " + str(path.relative_to(project_root)))

        if args.player:
            isolated_host(args.player, package, report, args.eslyric, args.keep_frames)
            host_snapshots = [
                "native-host-coverflow-playing.png",
                "native-host-album-wall.png",
                "native-host-playlist-art.png",
            ]
            if report.get("has-flac-fixture"):
                host_snapshots.append("native-host-embedded-art.png")
            for fname in host_snapshots:
                with Image.open(HOST_PREVIEWS / fname) as img:
                    check(img.size == (1440, 900), fname + " size 1440x900")
                    check(len(img.getcolors(img.width * img.height) or []) > 200,
                          fname + " renders live host artwork")

        report["completed"] = True
        print(f"{len(report['checks'])} artifact and rule checks passed", flush=True)
    except Exception as error:
        report["error"] = str(error)
        raise
    finally:
        output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
