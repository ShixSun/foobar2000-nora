#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace amber {

struct OnlineLyricResult {
    std::wstring text;
    std::wstring source;
    bool synced = false;
};

// Thread-safe cancellation token that can immediately abort in-flight WinHTTP calls on panel close/skip.
class OnlineLyricCancel {
public:
    OnlineLyricCancel();
    ~OnlineLyricCancel();
    OnlineLyricCancel(const OnlineLyricCancel&) = delete;
    OnlineLyricCancel& operator=(const OnlineLyricCancel&) = delete;

    void cancel();
    void reset();
    bool is_cancelled() const;

    struct Impl;
    std::shared_ptr<Impl> impl;
};

// Shared lyric text normalization & metadata cleaning (Simplified Chinese + Halfwidth + Lowercase)
std::wstring normalize_lyric_text(std::wstring_view value);
std::wstring lyric_loose_key(std::wstring_view value);
std::wstring clean_lyric_title(std::wstring_view raw);
std::wstring strip_lyric_brackets(std::wstring_view raw);
std::wstring primary_lyric_artist(std::wstring_view raw);
std::vector<std::wstring> split_lyric_artists(std::wstring_view raw);
bool lyric_titles_match(std::wstring_view a, std::wstring_view b);
bool lyric_artists_match(std::wstring_view a, std::wstring_view b);

// Multi-source WinHTTP online lyric fallback (LRCLIB / NetEase / QQ Music / Kugou) with strict scoring & cancellation.
OnlineLyricResult fetch_online_lyrics(
    std::wstring_view title,
    std::wstring_view artist,
    std::wstring_view album,
    double duration_sec,
    const std::function<bool()>& should_abort,
    OnlineLyricCancel* cancel = nullptr);

} // namespace amber
