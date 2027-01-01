# Security Policy

## Reporting a Vulnerability

Please report security issues privately through GitHub Security Advisories instead of opening a public issue.

## Network & Privacy Scope

- foobar2000-shix collects no telemetry, analytics, or crash uploads.
- All runtime state and artwork/lyric caches stay inside your foobar2000 profile under `shix-native`.
- When local `.lrc` files and embedded lyrics are absent, the built-in online lyric lookup queries `music.163.com`, `y.qq.com`, `lyrics.kugou.com`, and `lrclib.net` over HTTPS using WinHTTP with only track title, artist, album, and duration metadata.
