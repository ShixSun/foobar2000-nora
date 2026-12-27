#pragma once

#include "../core/model.h"

#include <atomic>
#include <filesystem>
#include <string>
#include <unordered_set>

namespace amber::preferences {

std::filesystem::path profile_dir();
void load(State& state, bool apply_layout = true);
void save(const State& state);
AmberOptions amber_options();
void set_amber_options(const AmberOptions& options);
void sync_host_dark_mode(AmberTheme mode);
int lyric_font_size();
void set_lyric_font_size(int size);
int focus_lyric_font_size();
void set_focus_lyric_font_size(int size);
void flush();
double lyric_offset(const std::string& track_id);
void set_lyric_offset(const std::string& track_id, double seconds);
void save_browse(const State& state);
bool restore_browse(State& state, Rect viewport = {}, bool restore_sidebar = true);
bool is_favorite(const std::string& track_id);
bool has_any_favorites();
std::unordered_set<std::string> favorites_snapshot();
bool matches_favorites_snapshot(const std::unordered_set<std::string>& snapshot, std::string_view track_id);
void set_favorite(const std::string& track_id, bool value);
std::filesystem::path custom_lyric_path(const std::string& track_id);
bool store_custom_lyric(const std::string& track_id, const std::filesystem::path& source);
bool save_lyric_text(const std::string& track_id, const std::wstring& text, const std::filesystem::path& track_path = {});
bool has_cached_thumb(const std::wstring& album_key);
std::vector<uint8_t> load_cached_thumb(const std::wstring& album_key);
void save_cached_thumb(const std::wstring& album_key, std::span<const uint8_t> bytes);
void invalidate_cached_thumb(const std::wstring& album_key);
std::shared_ptr<TrackWaveform> load_cached_waveform(const std::string& track_id, double duration);
void save_cached_waveform(const std::string& track_id, double duration, const TrackWaveform& waveform);
void prune_disk_caches(const std::atomic<bool>* cancel = nullptr);
struct FloatingWindowBounds {
    int x = 80;
    int y = 60;
    int w = 1440;
    int h = 900;
    bool maximized = false;
    bool valid = false;
};

FloatingWindowBounds load_floating_bounds();
void save_floating_bounds(const FloatingWindowBounds& bounds);

uint64_t revision();
uint64_t favorites_revision();
void register_notify_window(void* hwnd);
void unregister_notify_window(void* hwnd);

} // namespace amber::preferences
