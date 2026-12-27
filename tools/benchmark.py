"""Run repeatable synthetic performance checks on a private desktop."""

import argparse
from datetime import datetime, timezone
import hashlib
import importlib.util
import json
from pathlib import Path

from release import ROOT, source_sha256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "previews/reports/performance.json")
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(ROOT):
        raise ValueError("Output must stay inside the native project")
    output.parent.mkdir(parents=True, exist_ok=True)
    spec = importlib.util.spec_from_file_location("native_checks", ROOT / "tools/check-native.py")
    checks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(checks)
    binary = ROOT / "build/benchmark.exe"
    desktop = checks.PrivateDesktop()
    process = None
    try:
        process = checks.DesktopProcess([str(binary), str(output)], ROOT, desktop.name)
        if process.wait(55) != 0:
            raise RuntimeError("Performance benchmark failed")
    finally:
        if process:
            if process.poll() is None:
                process.terminate()
                process.wait(5)
            process.close()
        desktop.close()
    report = json.loads(output.read_text(encoding="utf-8"))
    report.update({
        "time_utc": datetime.now(timezone.utc).isoformat(),
        "source_sha256": source_sha256(),
        "benchmark_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "script_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "render_measurement": "wall time for offscreen submission, including target allocation; not GPU execution time",
        "window_measurement": "private desktop, 1440 x 900 window; does not measure display presentation cadence",
        "fixtures": "synthetic 2000-track compilation, 10000 albums, preview art, 500 lyric lines, sidebar open/close/reversal at 1000 x 900 and 200000-track sidebar at 1440 x 900, 20000-track multi-disc list scrolled past track 18000",
        "sidebar_measurement": "120 offscreen animation steps at 1/60 s, including the first transition after a single initial render; maximum includes startup resource warmup",
    })
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
