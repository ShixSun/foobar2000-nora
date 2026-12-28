# Contributing

Contributions, bug reports, and pull requests are welcome.

## Build & Verify

On Windows x64 with Python 3.12+ and MSVC x64 (or pass `--toolchain` to fetch a verified project-local MSVC toolchain alongside the pinned SDKs)

```powershell
python -m pip install -r tools/requirements.txt
python -B -X utf8 tools/prepare-deps.py --toolchain
python -B -X utf8 tools/build.py
python -B -X utf8 tools/check-native.py
```

Outputs are written to `dist/Nora-for-foobar2000-<version>.fb2k-component` and `dist/nora_native_preview.exe`.

## Isolated Host Checks

To verify component loading, UI interactions, and portable relocation inside a disposable `.runtime` copy without touching your player installation

```powershell
python -B -X utf8 tools/check-native.py --player "path/to/foobar2000.exe"
```

## Guidelines

- Keep paths portable (never hardcode local drive letters).
- Run `tools/build.py` and `tools/check-native.py` before opening a pull request.
