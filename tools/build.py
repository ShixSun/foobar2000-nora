"""Build Nora for foobar2000 native x64 component, preview executable, and test binaries with MSVC."""

from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import threading
import xml.etree.ElementTree as ET
import zipfile

from release import VERSION, source_sha256

_LOG_LOCK = threading.Lock()

ROOT = Path(__file__).resolve().parents[1]
DEPS = ROOT / ".deps"
BUILD = ROOT / "build"
DIST = ROOT / "dist"
SDK = DEPS / "foobar-sdk"
MSBUILD_NS = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}


def environment() -> tuple[dict, str]:
    env = os.environ.copy()
    temporary = BUILD / "compiler-temp"
    temporary.mkdir(parents=True, exist_ok=True)
    env["TEMP"] = str(temporary)
    env["TMP"] = str(temporary)
    versions_path = DEPS / "toolchain/versions.json"
    if versions_path.exists():
        versions = json.loads(versions_path.read_text(encoding="utf-8"))
        vc = DEPS / "toolchain/VC/Tools/MSVC" / versions["msvc"]
        windows = DEPS / "toolchain/Windows Kits/10"
        sdk_version = versions["windows-sdk"]
        env["PATH"] = str(vc / "bin/Hostx64/x64") + os.pathsep + env.get("PATH", "")
        env["INCLUDE"] = ";".join(
            str(p)
            for p in [
                vc / "include",
                *(windows / "Include" / sdk_version / part for part in ("ucrt", "shared", "um", "winrt")),
            ]
        )
        env["LIB"] = ";".join(
            str(p)
            for p in [
                vc / "lib/x64",
                windows / "Lib" / sdk_version / "ucrt/x64",
                windows / "Lib" / sdk_version / "um/x64",
            ]
        )
    compiler = shutil.which("cl.exe", path=env["PATH"])
    if not compiler:
        raise RuntimeError("Run tools/prepare-deps.py --toolchain or use an x64 Native Tools prompt")
    return env, compiler


def run(args: list[str], env: dict, cwd: Path = ROOT) -> bytes:
    result = subprocess.run(
        args,
        env=env,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        creationflags=subprocess.CREATE_NO_WINDOW,
    )
    if result.returncode:
        try:
            diagnostic = result.stdout.decode("utf-8")
        except UnicodeDecodeError:
            diagnostic = result.stdout.decode("mbcs", errors="replace")
        log = BUILD / ("last-" + Path(args[0]).stem + "-error.txt")
        with _LOG_LOCK:
            log.write_text(diagnostic, encoding="utf-8")
            failures = [
                line
                for line in diagnostic.splitlines()
                if "error " in line or "FAILED" in line or "fatal " in line
            ]
            print("\n".join(failures[:30]) if failures else diagnostic[:2500], flush=True)
            print("Details " + str(log.relative_to(ROOT)), flush=True)
        raise RuntimeError(f"Command failed ({result.returncode}) {Path(args[0]).name}")
    return result.stdout


def flags(debug: bool = False) -> list[str]:
    base = [
        "/nologo",
        "/std:c++20",
        "/EHsc",
        "/FS",
        "/MDd" if debug else "/MD",
        "/Od" if debug else "/O2",
        "/Zi" if debug else "/Gy",
        "/utf-8",
        "/DUNICODE",
        "/D_UNICODE",
        "/DNOMINMAX",
        "/D_WIN32_WINNT=0x0A00",
        "/DWINVER=0x0A00",
        "/D_CRT_SECURE_NO_WARNINGS",
        "/D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR",
        "/I" + str(SDK),
        "/I" + str(SDK / "foobar2000"),
        "/I" + str(ROOT),
    ]
    if not debug:
        base.append("/DNDEBUG")
    return base


def output_is_fresh(output: Path, inputs: list[Path], rebuild: bool, flavor: str = "release", link_sig: str = "") -> bool:
    if rebuild or not output.is_file():
        return False
    flavor_stamp = BUILD / (output.name + ".flavor")
    expected = f"{flavor}:{link_sig}" if link_sig else flavor
    try:
        if not flavor_stamp.is_file() or flavor_stamp.read_text(encoding="ascii").strip() != expected:
            return False
    except OSError:
        return False
    out_mtime = output.stat().st_mtime_ns
    return all(p.is_file() and p.stat().st_mtime_ns <= out_mtime for p in inputs)


def mark_output_flavor(output: Path, flavor: str, link_sig: str = "") -> None:
    stamp = f"{flavor}:{link_sig}" if link_sig else flavor
    (BUILD / (output.name + ".flavor")).write_text(stamp, encoding="ascii")


def write_reproducible_zip(path: Path, entries: list[tuple[str, bytes | Path]]) -> None:
    tmp = path.with_suffix(path.suffix + ".tmp")
    with zipfile.ZipFile(tmp, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for arcname, payload in entries:
            info = zipfile.ZipInfo(arcname, date_time=(2020, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            data = payload.read_bytes() if isinstance(payload, Path) else payload
            archive.writestr(info, data)
    os.replace(tmp, path)


def compile_sources(
    sources: list[Path],
    name: str,
    env: dict,
    compiler: str,
    jobs: int,
    rebuild: bool,
    extra_flags: list[str] | None = None,
    c: bool = False,
    debug: bool = False,
) -> list[Path]:
    folder = BUILD / (name + ("-debug" if debug else ""))
    folder.mkdir(parents=True, exist_ok=True)
    compile_flags = flags(debug)
    if c:
        compile_flags = [flag for flag in compile_flags if flag not in ("/std:c++20", "/EHsc")]
        compile_flags.extend(["/std:c17", "/TC"])
    compile_flags.extend(extra_flags or [])
    compiler_stat = Path(compiler).stat()
    signature = hashlib.sha256(
        json.dumps(
            [compiler, compiler_stat.st_size, compiler_stat.st_mtime_ns, compile_flags, env.get("INCLUDE", "")]
        ).encode()
    ).hexdigest()

    def compile_one(source: Path) -> Path:
        source_flags = compile_flags + (["/arch:AVX2"] if source.name.endswith("_avx2.c") else [])
        source_signature = (
            signature
            if source_flags == compile_flags
            else hashlib.sha256((signature + str(source_flags)).encode()).hexdigest()
        )
        suffix = hashlib.sha256(str(source).encode()).hexdigest()[:8]
        obj = folder / (source.stem + "-" + suffix + ".obj")
        dependency_file = obj.with_suffix(".dependencies.json")
        signature_file = obj.with_suffix(".signature")
        current = False
        if not rebuild and obj.exists() and dependency_file.exists() and signature_file.exists():
            try:
                dependencies = json.loads(dependency_file.read_text(encoding="utf-8-sig"))["Data"]
                inputs = [source, *(Path(path) for path in dependencies.get("Includes", []))]
                current = signature_file.read_text(encoding="ascii") == source_signature and all(
                    path.is_file() and path.stat().st_mtime_ns <= obj.stat().st_mtime_ns for path in inputs
                )
            except (OSError, KeyError, ValueError):
                current = False
        if not current:
            output = run(
                [
                    compiler,
                    *source_flags,
                    "/sourceDependencies",
                    str(dependency_file),
                    "/c",
                    str(source),
                    "/Fo" + str(obj),
                    "/Fd" + str(obj.with_suffix(".pdb")),
                ],
                env,
                source.parent,
            )
            if name not in ("pfc", "foobar-sdk", "webpdecoder"):
                text = output.decode("utf-8", errors="replace").strip()
                warnings = [line for line in text.splitlines() if "warning " in line]
                if warnings:
                    print("\n".join(warnings), flush=True)
            signature_file.write_text(source_signature, encoding="ascii")
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_one, sources))
    print(f"Compiled {name} ({len(objects)} files)", flush=True)
    return objects


def sdk_sources(project: Path) -> list[Path]:
    tree = ET.parse(project)
    sources = []
    for item in tree.findall(".//m:ClCompile", MSBUILD_NS):
        if "Include" not in item.attrib:
            continue
        source = project.parent / item.attrib["Include"].replace("\\", "/")
        excluded = any(
            x.text == "true" and "Release|x64" in x.attrib.get("Condition", "")
            for x in item.findall("m:ExcludedFromBuild", MSBUILD_NS)
        )
        if not excluded and source.suffix == ".cpp" and source.name != "stdafx.cpp":
            sources.append(source)
    return sources


def webp_sources() -> list[Path]:
    root = DEPS / "libwebp"
    if not (root / ".complete").is_file():
        raise RuntimeError("Run tools/prepare-deps.py to prepare the pinned WebP decoder")
    sources = set()
    for folder in ("dec", "dsp", "utils"):
        directory = root / "src" / folder
        for variable, filename in re.findall(
            r"^\s*(\w+)\s*\+=\s*(\S+\.c)\s*$",
            (directory / "Makefile.am").read_text(encoding="utf-8"),
            re.M,
        ):
            if (
                folder == "dec"
                or variable == "COMMON_SOURCES"
                or re.fullmatch(r"libwebpdspdecode_(?:sse2|sse41|avx2)_la_SOURCES", variable)
            ):
                sources.add(directory / filename)
    return sorted(sources)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=min(6, os.cpu_count() or 2))
    parser.add_argument("--rebuild", action="store_true")
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--core-only", action="store_true")
    parser.add_argument("--preview-only", action="store_true")
    parser.add_argument("--defer-view-tests", action="store_true",
                        help="Build the view test executable for a separate desktop test run")
    args = parser.parse_args()

    BUILD.mkdir(exist_ok=True)
    DIST.mkdir(exist_ok=True)
    env, compiler = environment()
    linker = str(Path(compiler).with_name("link.exe"))
    librarian = str(Path(compiler).with_name("lib.exe"))

    own_warn = ["/W3"]
    flavor = "debug" if args.debug else "release"
    core = compile_sources([ROOT / "core/model.cpp"], "core", env, compiler, args.jobs, args.rebuild, own_warn, debug=args.debug)
    tests = compile_sources([ROOT / "tests/core_tests.cpp"], "tests", env, compiler, args.jobs, args.rebuild, own_warn, debug=args.debug)
    test_exe = BUILD / "core-tests.exe"
    if not output_is_fresh(test_exe, core + tests, args.rebuild, flavor):
        run(
            [linker, "/nologo", "/MACHINE:X64", "/SUBSYSTEM:CONSOLE", "/OUT:" + str(test_exe), *map(str, core + tests)],
            env,
        )
        mark_output_flavor(test_exe, flavor)
    test_output = run([str(test_exe)], env)
    (BUILD / "core-checks.txt").write_bytes(test_output)
    print(test_output.decode("utf-8", errors="replace").strip(), flush=True)
    if args.core_only:
        return

    webp = compile_sources(
        webp_sources(),
        "webpdecoder",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        ["/I" + str(DEPS / "libwebp"), "/DWEBP_USE_THREAD", "/DWEBP_STATIC"],
        c=True,
        debug=args.debug,
    )
    webp_library = BUILD / ("webpdecoder-debug.lib" if args.debug else "webpdecoder.lib")
    if not output_is_fresh(webp_library, webp, args.rebuild, flavor):
        run([librarian, "/nologo", "/MACHINE:X64", "/OUT:" + str(webp_library), *map(str, webp)], env)
        mark_output_flavor(webp_library, flavor)

    render_sources = [
        ROOT / "render/renderer.cpp",
        ROOT / "render/primitives.cpp",
        ROOT / "render/scene.cpp",
        ROOT / "render/panels.cpp",
        ROOT / "render/dashboard.cpp",
        ROOT / "render/instruments.cpp",
        ROOT / "render/overlays.cpp",
        ROOT / "views/native_view.cpp",
    ]
    render = compile_sources(
        render_sources,
        "render",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        ["/I" + str(DEPS / "libwebp"), "/I" + str(DEPS / "libwebp" / "src"), *own_warn],
        debug=args.debug,
    )
    preview_host_objs = compile_sources(
        [ROOT / "host/preview_host.cpp"],
        "preview-host",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        own_warn,
        debug=args.debug,
    )
    preview_main_objs = compile_sources(
        [ROOT / "tools/preview.cpp"],
        "preview-main",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        own_warn,
        debug=args.debug,
    )
    system = [
        "user32.lib",
        "gdi32.lib",
        "ole32.lib",
        "oleaut32.lib",
        "shell32.lib",
        "shlwapi.lib",
        "comctl32.lib",
        "imm32.lib",
        "d2d1.lib",
        "d3d11.lib",
        "dxgi.lib",
        "dxguid.lib",
        "dwrite.lib",
        "windowscodecs.lib",
        "uuid.lib",
        "advapi32.lib",
        "comdlg32.lib",
        "winhttp.lib",
    ]
    common = [
        "/nologo",
        "/MACHINE:X64",
        "/SUBSYSTEM:WINDOWS",
        "/DYNAMICBASE",
        "/HIGHENTROPYVA",
        "/OPT:REF",
        "/OPT:ICF",
        "/DEBUG:FULL",
        "/PDBALTPATH:%_PDB%",
        "/BREPRO",
        "/INCREMENTAL:NO",
    ]
    link_sig = hashlib.sha256("\n".join(common + system).encode("utf-8")).hexdigest()[:16]
    preview_exe = DIST / "nora_native_preview.exe"
    preview_inputs = [*core, *render, *preview_host_objs, *preview_main_objs, webp_library]
    if not output_is_fresh(preview_exe, preview_inputs, args.rebuild, flavor, link_sig):
        run(
            [
                linker,
                *common,
                "/PDB:" + str(BUILD / "nora_native_preview.pdb"),
                "/OUT:" + str(preview_exe),
                *map(str, core + render + preview_host_objs + preview_main_objs),
                str(webp_library),
                *system,
            ],
            env,
        )
        mark_output_flavor(preview_exe, flavor, link_sig)
    print(str(preview_exe.relative_to(ROOT)), flush=True)

    if (ROOT / "tests/view_tests.cpp").is_file():
        view_tests = compile_sources(
            [ROOT / "tests/view_tests.cpp"],
            "view-tests",
            env,
            compiler,
            args.jobs,
            args.rebuild,
            own_warn,
            debug=args.debug,
        )
        view_exe = BUILD / "view-tests.exe"
        view_inputs = [*core, *render, *preview_host_objs, *view_tests, webp_library]
        if not output_is_fresh(view_exe, view_inputs, args.rebuild, flavor):
            run(
                [
                    linker,
                    *common,
                    "/SUBSYSTEM:CONSOLE",
                    "/OUT:" + str(view_exe),
                    *map(str, core + render + preview_host_objs + view_tests),
                    str(webp_library),
                    *system,
                ],
                env,
            )
            mark_output_flavor(view_exe, flavor)
        view_report = BUILD / "view-checks.txt"
        if args.defer_view_tests:
            view_report.write_text("Native view tests pending\n", encoding="utf-8")
            print("Built build/view-tests.exe for a separate desktop test run", flush=True)
        else:
            view_output = run([str(view_exe)], env)
            view_report.write_bytes(view_output)
            print(view_output.decode("utf-8", errors="replace").strip(), flush=True)

    benchmark = compile_sources(
        [ROOT / "tools/benchmark.cpp"], "benchmark", env, compiler, args.jobs, args.rebuild, own_warn, debug=args.debug,
    )
    benchmark_exe = BUILD / "benchmark.exe"
    if not output_is_fresh(benchmark_exe, [*core, *render, *preview_host_objs, *benchmark, webp_library], args.rebuild, flavor):
        run(
            [linker, *common, "/SUBSYSTEM:CONSOLE", "/OUT:" + str(benchmark_exe),
             *map(str, core + render + preview_host_objs + benchmark), str(webp_library), *system],
            env,
        )
        mark_output_flavor(benchmark_exe, flavor)

    if args.preview_only:
        return

    libraries = []
    for name, project in [
        ("pfc", SDK / "pfc/pfc.vcxproj"),
        ("foobar-sdk", SDK / "foobar2000/SDK/foobar2000_SDK.vcxproj"),
    ]:
        objects = compile_sources(sdk_sources(project), name, env, compiler, args.jobs, args.rebuild, debug=args.debug)
        output = BUILD / (name + ("-debug.lib" if args.debug else ".lib"))
        if not output_is_fresh(output, objects, args.rebuild, flavor):
            run([librarian, "/nologo", "/MACHINE:X64", "/OUT:" + str(output), *map(str, objects)], env)
            mark_output_flavor(output, flavor)
        libraries.append(str(output))
    libraries.append(str(webp_library))

    component_sources = [
        ROOT / "component/component.cpp",
        ROOT / "component/preferences.cpp",
        ROOT / "host/foobar_adapter.cpp",
        ROOT / "host/eslyric.cpp",
        ROOT / "host/online_lyrics.cpp",
        ROOT / "host/persistence.cpp",
    ]
    component_own = compile_sources(
        component_sources,
        "component",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        own_warn,
        debug=args.debug,
    )
    component_sdk = compile_sources(
        [
            SDK / "columns_ui-sdk/ui_extension.cpp",
            SDK / "columns_ui-sdk/colours.cpp",
            SDK / "foobar2000/foobar2000_component_client/component_client.cpp",
        ],
        "component-sdk",
        env,
        compiler,
        args.jobs,
        args.rebuild,
        debug=args.debug,
    )
    dll = DIST / "foo_uie_nora.dll"
    shared = SDK / "foobar2000/shared/shared-x64.lib"
    dll_inputs = [*core, *render, *component_own, *component_sdk, *(Path(p) for p in libraries), shared]
    if not output_is_fresh(dll, dll_inputs, args.rebuild, flavor, link_sig):
        run(
            [
                linker,
                *common,
                "/DLL",
                "/PDB:" + str(BUILD / "foo_uie_nora.pdb"),
                "/IMPLIB:" + str(BUILD / "foo_uie_nora.lib"),
                "/OUT:" + str(dll),
                *map(str, core + render + component_own + component_sdk),
                *libraries,
                str(shared),
                *system,
            ],
            env,
        )
        mark_output_flavor(dll, flavor, link_sig)
    print(str(dll.relative_to(ROOT)), flush=True)

    checks_dll: Path | None = None
    if (ROOT / "tests/host_checks.cpp").is_file():
        host_checks = compile_sources(
            [ROOT / "tests/host_checks.cpp", SDK / "columns_ui-sdk/columns_ui.cpp"],
            "host-checks",
            env,
            compiler,
            args.jobs,
            args.rebuild,
            own_warn,
            debug=args.debug,
        )
        checks_component_objs = [
            obj for src, obj in zip(component_sources, component_own) if src.name != "component.cpp"
        ]
        checks_dll = BUILD / "foo_nora_checks.dll"
        checks_inputs = [*core, *render, *checks_component_objs, *host_checks, *component_sdk, *(Path(p) for p in libraries), shared]
        if not output_is_fresh(checks_dll, checks_inputs, args.rebuild, flavor, link_sig):
            run(
                [
                    linker,
                    *common,
                    "/DLL",
                    "/PDB:" + str(BUILD / "foo_nora_checks.pdb"),
                    "/IMPLIB:" + str(BUILD / "foo_nora_checks.lib"),
                    "/OUT:" + str(checks_dll),
                    *map(str, core + render + checks_component_objs + host_checks + component_sdk),
                    *libraries,
                    str(shared),
                    *system,
                ],
                env,
            )
            mark_output_flavor(checks_dll, flavor, link_sig)

    for stray_ext in (".pdb", ".exp", ".lib"):
        for stray in DIST.glob(f"*{stray_ext}"):
            stray.unlink(missing_ok=True)

    if args.debug:
        print("Debug build complete; skipping release package and build-manifest.json update.", flush=True)
        return

    package = DIST / f"Nora-for-foobar2000-{VERSION}.fb2k-component"
    for old_pkg in DIST.glob("Nora-for-foobar2000-*.fb2k-component"):
        if old_pkg != package:
            old_pkg.unlink(missing_ok=True)
    notice_sections = [
        ("foobar2000 2.x SDK", (SDK / "sdk-license.txt").read_text(encoding="utf-8").strip()),
        ("PFC (foobar2000 SDK)", (SDK / "pfc/pfc-license.txt").read_text(encoding="utf-8").strip()),
        ("Columns UI SDK", (SDK / "columns_ui-sdk/LICENCE").read_text(encoding="utf-8").strip()),
        (
            "libwebp",
            (DEPS / "libwebp/COPYING").read_text(encoding="utf-8").strip()
            + "\n\n"
            + (DEPS / "libwebp/PATENTS").read_text(encoding="utf-8").strip(),
        ),
    ]
    notices = "\n\n".join(
        text if text.startswith(title) else f"{title}\n\n{text}"
        for title, text in notice_sections
    )
    (DIST / "third-party-notices.txt").write_text(notices + "\n", encoding="utf-8")
    license_file = ROOT / "LICENSE"
    entries: list[tuple[str, bytes | Path]] = [(dll.name, dll)]
    if license_file.is_file():
        entries.append(("LICENSE.txt", license_file))
    entries.append(("third-party-notices.txt", (notices + "\n").encode("utf-8")))
    write_reproducible_zip(package, entries)

    dependencies = json.loads((ROOT / "dependencies.lock.json").read_text(encoding="utf-8"))
    manifest = {
        "version": VERSION,
        "flavor": flavor,
        "architecture": "x64",
        "minimum-foobar": "2.0",
        "hosts": ["Columns UI", "Default UI"],
        "rendering": "D3D11 + DXGI + Direct2D 1.1 + DirectWrite + WIC + libwebp",
        "package-sha256": hashlib.sha256(package.read_bytes()).hexdigest(),
        "component-sha256": hashlib.sha256(dll.read_bytes()).hexdigest(),
        "preview-sha256": hashlib.sha256(preview_exe.read_bytes()).hexdigest(),
        "source-sha256": source_sha256(),
        "dependencies": dependencies,
    }
    if checks_dll and checks_dll.is_file():
        manifest["checks-dll-sha256"] = hashlib.sha256(checks_dll.read_bytes()).hexdigest()
    (DIST / "build-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(str(package.relative_to(ROOT)), flush=True)


if __name__ == "__main__":
    main()
