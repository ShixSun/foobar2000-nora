#include <foobar2000/SDK/foobar2000.h>

#include "host.h"
#include "context_menu.h"
#include "persistence.h"
#include "eslyric.h"
#include "online_lyrics.h"
#include "../render/renderer.h"
#include "../views/native_view.h"

#include <ole2.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cwctype>
#include <deque>
#include <fstream>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace amber {
namespace {

constexpr size_t kHostArtCacheLimit = 1024;
constexpr GUID kAmberPreferencesGuid = {0xd514c366, 0xf4f9, 0x41af, {0x99, 0xa8, 0xf5, 0x57, 0xbf, 0xd3, 0x63, 0xd1}};

std::wstring wide_from_utf8(std::string_view input, DWORD flags = 0) {
    if (input.empty() || input.size() > INT_MAX) return {};
    int len = MultiByteToWideChar(CP_UTF8, flags, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    if (MultiByteToWideChar(CP_UTF8, flags, input.data(), static_cast<int>(input.size()), out.data(), len) != len) return {};
    return out;
}

std::string utf8_from_wide(std::wstring_view input) {
    if (input.empty() || input.size() > INT_MAX) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), len, nullptr, nullptr) != len) return {};
    return out;
}

std::wstring meta_field(const file_info& info, const char* name) {
    const char* val = info.meta_get(name, 0);
    return val ? wide_from_utf8(val) : L"";
}

bool convert_chinese_tags(file_info& info, DWORD mapping) {
    bool changed = false;
    for (const char* name : {"TITLE", "ARTIST", "ALBUM", "GENRE"}) {
        const auto field = info.meta_find(name);
        if (field == pfc::infinite_size) continue;
        const auto count = info.meta_enum_value_count(field);
        for (size_t i = 0; i < count; ++i) {
            const char* value = info.meta_enum_value(field, i);
            if (!*value) continue;
            const auto source = wide_from_utf8(value, MB_ERR_INVALID_CHARS);
            if (source.empty()) exception_io_from_win32(ERROR_NO_UNICODE_TRANSLATION);
            const auto map = [&](wchar_t* buffer, int size) {
                return LCMapStringEx(L"zh-CN", mapping, source.data(), static_cast<int>(source.size()),
                                     buffer, size, nullptr, nullptr, 0);
            };
            const int length = map(nullptr, 0);
            if (!length) exception_io_from_win32(GetLastError());
            std::wstring converted(static_cast<size_t>(length), L'\0');
            if (!map(converted.data(), length)) exception_io_from_win32(GetLastError());
            if (converted == source) continue;
            const auto utf8 = utf8_from_wide(converted);
            if (utf8.empty()) exception_io_from_win32(ERROR_NO_UNICODE_TRANSLATION);
            info.meta_modify_value_ex(field, i, utf8.data(), utf8.size());
            changed = true;
        }
    }
    return changed;
}

std::string guid_to_string(const GUID& guid) {
    return pfc::print_guid(guid).c_str();
}

GUID string_to_guid(std::string_view text) {
    GUID g{};
    if (text.empty()) return g;
    auto w = wide_from_utf8(text);
    if (w.empty()) return g;
    if (w.front() != L'{') w = L"{" + w + L"}";
    if (FAILED(CLSIDFromString(w.c_str(), &g))) return {};
    return g;
}

std::wstring lower_ws(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::wstring sanitize_filename(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t c : input) {
        if (c < 0x20 || wcschr(L"<>:\"/\\|?*", c)) out.push_back(L'_');
        else out.push_back(c);
    }
    while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
    while (!out.empty() && out.front() == L' ') out.erase(out.begin());
    return out;
}

std::wstring resolve_playback_album_key(const State& state, std::string_view track_id, const Track& t) {
    if (!track_id.empty()) {
        if (state.playback.playing_item_index != SIZE_MAX &&
            !state.catalog_playlist_id.empty() &&
            state.catalog_playlist_id == state.playback.playing_playlist_id) {
            for (const auto& alb : state.albums) {
                for (const auto& trk : alb.tracks) {
                    if (trk.source_index == state.playback.playing_item_index && trk.id == track_id) return alb.key;
                }
            }
        }
        for (const auto& alb : state.albums) {
            for (const auto& trk : alb.tracks) {
                if (trk.id == track_id) return alb.key;
            }
        }
    }
    return album_key_for_track(t);
}

unsigned parse_ascii_uint(const char* s, unsigned fallback = 0) {
    if (!s || !*s) return fallback;
    while (*s == ' ' || *s == '\t') ++s;
    if (*s < '0' || *s > '9') return fallback;
    unsigned v = 0;
    size_t digits = 0;
    while (*s >= '0' && *s <= '9' && digits < 9) {
        v = v * 10u + static_cast<unsigned>(*s - '0');
        ++s;
        ++digits;
    }
    return v;
}

unsigned parse_ascii_disc_tag(const char* s) {
    if (!s || !*s) return 1;
    while (*s && (*s < '0' || *s > '9')) ++s;
    if (!*s) return 1;
    unsigned v = 0;
    size_t digits = 0;
    while (*s >= '0' && *s <= '9' && digits < 3) {
        v = v * 10u + static_cast<unsigned>(*s - '0');
        ++s;
        ++digits;
    }
    if (*s >= '0' && *s <= '9') return 1;
    return (v > 0 && v <= 99) ? v : 1;
}

Track describe_handle(metadb_handle_ptr handle, size_t index = 0,
                      const std::unordered_set<std::string>* fav_snap = nullptr,
                      bool check_favorite = true) {
    Track t;
    if (!handle.is_valid()) return t;
    t.id = media_id(handle->get_path(), handle->get_subsong_index());
    t.subsong = handle->get_subsong_index();
    t.source_index = index;
    pfc::string8 local;
    if (filesystem::g_get_native_path(handle->get_path(), local)) t.path = wide_from_utf8(local.c_str());
    else t.path = wide_from_utf8(handle->get_path());

    auto info_ref = handle->get_info_ref();
    if (info_ref.is_valid()) {
        const auto& info = info_ref->info();
        t.title = meta_field(info, "TITLE");
        t.artist = meta_field(info, "ARTIST");
        if (info.meta_get_count_by_name("ARTIST") > 1) {
            pfc::string8 credit;
            info.meta_format("ARTIST", credit, " / ");
            t.artist_credit = wide_from_utf8(credit.c_str());
        }
        t.album_artist = meta_field(info, "ALBUM ARTIST");
        t.album = meta_field(info, "ALBUM");
        t.year = meta_field(info, "DATE");
        t.genre = meta_field(info, "GENRE");
        t.composer = meta_field(info, "COMPOSER");
        t.disc = parse_ascii_disc_tag(info.meta_get("DISCNUMBER", 0));
        t.number = parse_ascii_uint(info.meta_get("TRACKNUMBER", 0), 0);
        t.duration = info.get_length();
        const t_filesize fs = handle->get_filesize();
        if (fs != filesize_invalid) t.file_size = static_cast<uint64_t>(fs);
        if (const char* codec = info.info_get("codec")) t.codec = wide_from_utf8(codec);
        if (const char* bps = info.info_get("bitspersample")) t.bits = parse_ascii_uint(bps, 0);
        if (const char* sr = info.info_get("samplerate")) t.rate = parse_ascii_uint(sr, 0);
        if (const char* br = info.info_get("bitrate")) t.bitrate = parse_ascii_uint(br, 0);
        if (t.bitrate == 0) {
            const t_int64 br_vbr = info.info_get_bitrate_vbr();
            if (br_vbr > 0) t.bitrate = static_cast<unsigned>(br_vbr);
        }
        if (const char* ch = info.info_get("channels")) t.channels = parse_ascii_uint(ch, 2);
        t.spec = format_spec(t);
    }
    if (t.title.empty()) t.title = std::filesystem::path(t.path).stem().wstring();
    if (check_favorite) {
        t.favorite = fav_snap ? preferences::matches_favorites_snapshot(*fav_snap, t.id)
                              : preferences::is_favorite(t.id);
    }
    return t;
}

std::wstring read_text_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    file.seekg(0, std::ios::end);
    auto size = file.tellg();
    if (size <= 0 || size > 4 * 1024 * 1024) return {};
    std::string bytes(static_cast<size_t>(size), '\0');
    file.seekg(0);
    if (!file.read(bytes.data(), size)) return {};
    return decode_text_bytes(bytes);
}

std::vector<uint8_t> read_binary_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    file.seekg(0, std::ios::end);
    auto size = file.tellg();
    if (size <= 0 || size > 24 * 1024 * 1024) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
    return bytes;
}

struct LyricBundle {
    std::vector<LyricLine> lines;
    std::wstring raw_text;
    std::wstring source;
    bool synced = true;
};

LyricBundle discover_local_or_embedded_lyrics(const Track& track, metadb_handle_ptr handle, const std::filesystem::path& profile_root) {
    LyricBundle out;
    auto try_text = [&](std::wstring text, std::wstring src) -> bool {
        if (text.empty()) return false;
        bool synced = false;
        auto parsed = parse_lrc(text, &synced);
        if (parsed.empty()) return false;
        out.lines = std::move(parsed);
        out.raw_text = std::move(text);
        out.source = std::move(src);
        out.synced = synced;
        return true;
    };

    // 1. Custom manually attached lyric
    if (auto custom = preferences::custom_lyric_path(track.id); !custom.empty()) {
        if (try_text(read_text_file(custom), L"本地歌词")) return out;
    }

    std::error_code ec;
    // 2. Exact sidecar file right next to the audio file (<track>.lrc / <track>.txt)
    if (!track.path.empty() && track.subsong == 0) {
        std::filesystem::path p(track.path);
        for (const wchar_t* ext : {L".lrc", L".txt"}) {
            auto sidecar = p;
            sidecar.replace_extension(ext);
            if (std::filesystem::is_regular_file(sidecar, ec)) {
                if (try_text(read_text_file(sidecar), L"本地歌词")) return out;
            }
        }
    }

    // 3. Embedded audio tags (always authentic to this exact track)
    if (handle.is_valid()) {
        auto info_ref = handle->get_info_ref();
        if (info_ref.is_valid()) {
            const auto& info = info_ref->info();
            for (const char* field : {"SYNCED LYRICS", "SYNCEDLYRICS", "SYNCED_LYRICS", "LYRICS", "LYRIC", "UNSYNCED LYRICS", "UNSYNCEDLYRICS"}) {
                auto val = meta_field(info, field);
                if (!val.empty() && try_text(std::move(val), L"内嵌歌词")) return out;
            }
        }
    }

    // 4. Sibling Lyrics folders and profile/ESLyric lyric folders (supports raw & cleaned titles/artists)
    std::vector<std::filesystem::path> candidates;
    std::vector<std::wstring> names;
    auto push_name = [&](std::wstring n) {
        if (!n.empty() && std::find(names.begin(), names.end(), n) == names.end()) names.push_back(std::move(n));
    };
    const std::wstring clean_t = clean_lyric_title(track.title);
    const std::wstring prim_a = primary_lyric_artist(track.artist);
    auto add_pair_names = [&](const std::wstring& a, const std::wstring& t) {
        if (!a.empty() && !t.empty()) {
            push_name(sanitize_filename(a + L" - " + t));
            push_name(sanitize_filename(a + L"-" + t));
            push_name(sanitize_filename(t + L" - " + a));
        }
        if (!t.empty()) push_name(sanitize_filename(t));
    };
    add_pair_names(track.artist, track.title);
    if (prim_a != track.artist || clean_t != track.title) {
        add_pair_names(prim_a, clean_t);
        if (clean_t != track.title) add_pair_names(track.artist, clean_t);
    }

    auto append_folder_candidates = [&](const std::filesystem::path& folder) {
        if (folder.empty() || !std::filesystem::is_directory(folder, ec)) return;
        for (const auto& name : names) {
            candidates.push_back(folder / (name + L".lrc"));
            candidates.push_back(folder / (name + L".txt"));
        }
    };
    std::filesystem::path track_dir;
    if (!track.path.empty()) {
        track_dir = std::filesystem::path(track.path).parent_path();
        if (!track_dir.empty()) {
            append_folder_candidates(track_dir);
            append_folder_candidates(track_dir / L"Lyrics");
        }
    }
    if (!profile_root.empty()) {
        for (const wchar_t* rel : {L"lyrics", L"cache\\lyrics", L"shix\\lyrics", L"eslyric-data", L"eslyric-data\\lyrics"}) {
            append_folder_candidates(profile_root / rel);
        }
    }

    for (const auto& cand : candidates) {
        if (std::filesystem::is_regular_file(cand, ec)) {
            if (try_text(read_text_file(cand), L"本地歌词")) return out;
        }
    }

    // 5. Bounded fuzzy scan inside the track's folder & Lyrics subfolder (handles "01. Title.lrc", CUE subsongs, Trad/Simp)
    if (!track_dir.empty() && !track.title.empty()) {
        std::filesystem::path best_path;
        int best_score = 0;
        auto scan_folder = [&](const std::filesystem::path& folder) {
            if (folder.empty() || !std::filesystem::is_directory(folder, ec)) return;
            int scanned = 0;
            std::filesystem::directory_iterator it(folder, ec), end;
            for (; !ec && it != end; it.increment(ec)) {
                if (++scanned > 160) break;
                std::error_code iec;
                if (!it->is_regular_file(iec) || iec) continue;
                const auto& p = it->path();
                const auto ext = lower_ws(p.extension().wstring());
                if (ext != L".lrc" && ext != L".txt") continue;
                const std::wstring stem = p.stem().wstring();
                if (!lyric_titles_match(stem, track.title)) continue;
                int score = (ext == L".lrc") ? 30 : 15;
                if (!track.artist.empty() && lyric_artists_match(stem, track.artist)) score += 25;
                if (lyric_loose_key(clean_lyric_title(stem)) == lyric_loose_key(clean_t)) score += 20;
                if (score > best_score) {
                    best_score = score;
                    best_path = p;
                }
            }
        };
        scan_folder(track_dir);
        scan_folder(track_dir / L"Lyrics");
        if (!best_path.empty()) {
            if (try_text(read_text_file(best_path), L"本地歌词")) return out;
        }
    }
    return out;
}

std::filesystem::path find_folder_cover(const std::wstring& track_path) {
    if (track_path.empty()) return {};
    std::error_code ec;
    auto dir = std::filesystem::path(track_path).parent_path();
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return {};

    // Single directory enumeration pass replaces 20 individual stat syscalls (10x-20x faster on NAS/SMB/HDD)
    std::filesystem::path best_named;
    int best_rank = 100;
    std::filesystem::path first_fallback;
    int scanned = 0;
    std::filesystem::directory_iterator it(dir, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        if (++scanned > 80) break;
        std::error_code item_ec;
        if (!it->is_regular_file(item_ec) || item_ec) continue;
        const auto& p = it->path();
        auto ext = lower_ws(p.extension().wstring());
        int ext_rank = -1;
        if (ext == L".jpg") ext_rank = 0;
        else if (ext == L".jpeg") ext_rank = 1;
        else if (ext == L".png") ext_rank = 2;
        else if (ext == L".webp") ext_rank = 3;
        if (ext_rank < 0) continue;

        auto stem = lower_ws(p.stem().wstring());
        int name_rank = -1;
        if (stem == L"cover") name_rank = 0;
        else if (stem == L"folder") name_rank = 1;
        else if (stem == L"front") name_rank = 2;
        else if (stem == L"album") name_rank = 3;
        else if (stem == L"scan") name_rank = 4;

        if (name_rank >= 0) {
            const int rank = name_rank * 4 + ext_rank;
            if (rank < best_rank) {
                best_rank = rank;
                best_named = p;
                if (rank == 0) return best_named; // Exact cover.jpg immediate win
            }
        } else if (first_fallback.empty()) {
            first_fallback = p;
        }
    }
    return !best_named.empty() ? best_named : first_fallback;
}

// ---------------------------------------------------------------------------
class ImportNotify : public process_locations_notify {
public:
    explicit ImportNotify(std::function<void(metadb_handle_list_cref, bool)> fn) : fn_(std::move(fn)) {}
    void on_completion(metadb_handle_list_cref items) override { fn_(items, false); }
    void on_aborted() override {
        metadb_handle_list empty;
        fn_(empty, true);
    }
private:
    std::function<void(metadb_handle_list_cref, bool)> fn_;
};

struct PlaylistScanInfo {
    std::string id;
    size_t album_count = 0;
    std::vector<std::wstring> mosaic_keys;
    std::vector<std::pair<std::wstring, metadb_handle_ptr>> mosaic_handles;
};

struct PlaylistScanSnapshot {
    std::string id;
    std::vector<metadb_handle_ptr> handles;
};

std::wstring quick_playlist_mosaic_key(const metadb_handle_ptr& handle) {
    if (!handle.is_valid()) return {};
    Track t;
    t.subsong = handle->get_subsong_index();
    pfc::string8 local;
    if (filesystem::g_get_native_path(handle->get_path(), local)) t.path = wide_from_utf8(local.c_str());
    else t.path = wide_from_utf8(handle->get_path());

    if (auto info_ref = handle->get_info_ref(); info_ref.is_valid()) {
        const auto& info = info_ref->info();
        t.album = meta_field(info, "ALBUM");
        if (!t.album.empty()) {
            t.album_artist = meta_field(info, "ALBUM ARTIST");
            if (t.album_artist.empty()) t.artist = meta_field(info, "ARTIST");
            t.year = meta_field(info, "DATE");
            if (!t.album_artist.empty() || !t.artist.empty()) {
                return album_key_for_track(t);
            }
        }
    }

    if (!t.path.empty()) {
        auto folder = std::filesystem::path(t.path).parent_path().lexically_normal().wstring();
        if (!folder.empty()) return L"folder-art:" + lower_ws(std::move(folder));
    }

    return L"track-art:" + wide_from_utf8(media_id(handle->get_path(), t.subsong));
}

struct WorkerResult {
    enum class Kind { albums, playlists_scan, artwork, lyrics, online_lyrics, waveform, imported, lightbox_gallery } kind = Kind::albums;
    uint64_t generation = 0;
    uint64_t playlist_revision = 0;
    std::string playlist_id;
    std::wstring key;
    std::string track_id;
    std::vector<Album> albums;
    std::unordered_map<std::string, metadb_handle_ptr> handles;
    std::vector<PlaylistScanInfo> pl_scans;
    Pixels pixels;
    std::vector<Pixels> gallery;
    bool high_res = false;
    bool pin_art = false;
    bool force_refresh = false;
    bool gallery_replace_primary = false;
    LyricBundle lyric;
    std::shared_ptr<TrackWaveform> waveform;
    std::vector<metadb_handle_ptr> imported;
    GUID target_playlist_guid = {};
    bool aborted = false;
};

struct ArtJob {
    int priority = 2; // 0 = now playing, 1 = visible viewport, 2 = sidebar mosaic
    uint64_t seq = 0;
    uint64_t generation = 0;
    std::wstring key;
    std::vector<metadb_handle_ptr> handles;
    bool want_high_res = false;
    bool force_refresh = false;

    bool operator<(const ArtJob& other) const {
        if (priority != other.priority) return priority > other.priority; // lower priority int first
        return seq > other.seq;
    }
};

struct WaveformJob {
    uint64_t generation = 0;
    Track track;
    metadb_handle_ptr handle;
    std::shared_ptr<abort_callback_impl> job_abort;
};

class WaveformAbort final : public abort_callback {
public:
    WaveformAbort(std::stop_token stop, const abort_callback& host_abort,
                  std::shared_ptr<abort_callback_impl> local_abort,
                  const std::atomic<uint64_t>& current_gen, uint64_t job_gen)
        : stop_(std::move(stop)), host_abort_(host_abort), local_abort_(std::move(local_abort)),
          current_gen_(current_gen), job_gen_(job_gen) {}
    bool is_aborting() const override {
        return stop_.stop_requested() || host_abort_.is_aborting() ||
               (local_abort_ && local_abort_->is_aborting()) ||
               current_gen_.load(std::memory_order_relaxed) != job_gen_;
    }
    abort_callback_event get_abort_event() const override {
        return local_abort_ ? local_abort_->get_abort_event() : host_abort_.get_abort_event();
    }
private:
    std::stop_token stop_;
    const abort_callback& host_abort_;
    std::shared_ptr<abort_callback_impl> local_abort_;
    const std::atomic<uint64_t>& current_gen_;
    uint64_t job_gen_;
};

struct CachedArtEntry {
    Pixels pixels;
    bool high_res = false;
    uint64_t content_hash = 0;
    std::list<std::wstring>::iterator lru_it;
};

uint64_t hash_pixels_content(const Pixels& px) {
    uint64_t h = 14695981039346656037ull;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    mix(px.width);
    mix(px.height);
    const size_t n = px.bgra.size();
    mix(n);
    const size_t stride = std::max<size_t>(4, (n / 1024) & ~size_t(3));
    for (size_t i = 0; i + 3 < n; i += stride) {
        const uint32_t pix = uint32_t(px.bgra[i]) | (uint32_t(px.bgra[i + 1]) << 8) |
                             (uint32_t(px.bgra[i + 2]) << 16) | (uint32_t(px.bgra[i + 3]) << 24);
        mix(pix);
    }
    return h;
}

class FoobarHost;
static std::mutex g_active_hosts_mutex;
static std::vector<FoobarHost*> g_active_hosts;
struct CachedWaveformEntry {
    double duration = 0.0;
    std::shared_ptr<const TrackWaveform> waveform;
};
static std::mutex g_waveform_cache_mutex;
static std::map<std::string, CachedWaveformEntry> g_waveform_cache;
static std::deque<std::string> g_waveform_cache_lru;

// Shared UI-thread decoded artwork pool across all FoobarHost panel instances (CUI/DUI/floating)
struct SharedArtworkPool {
    std::unordered_map<std::wstring, CachedArtEntry> entries;
    std::list<std::wstring> lru;
    size_t bytes = 0;
    uint64_t revision = 0;

    void clear() {
        entries.clear();
        lru.clear();
        bytes = 0;
    }
};
static SharedArtworkPool g_shared_art;

struct TrackedQueueEntry {
    t_playback_queue_item item;
    size_t id;
};

enum QueueChange : unsigned { queue_appended = 1, queue_removed = 2, queue_sources_changed = 4 };

class AmberQueueCallback : public playback_queue_callback {
public:
    void on_changed(t_change_origin) override;
};
static service_factory_single_t<AmberQueueCallback> g_amber_queue_cb;

class FoobarHost : public Host,
                   private play_callback_impl_base,
                   private playlist_callback_impl_base {
public:
    FoobarHost()
        : play_callback_impl_base(play_callback::flag_on_playback_new_track |
                                  play_callback::flag_on_playback_stop |
                                  play_callback::flag_on_playback_pause |
                                  play_callback::flag_on_playback_seek |
                                  play_callback::flag_on_playback_edited |
                                  play_callback::flag_on_playback_dynamic_info |
                                  play_callback::flag_on_playback_dynamic_info_track |
                                  play_callback::flag_on_volume_change),
          playlist_callback_impl_base(static_cast<t_uint32>(playlist_callback::flag_all)) {
        pc_ = playback_control::tryGet();
        pc3_ = playback_control_v3::tryGet();
        pm_ = playlist_manager::tryGet();
        pm5_ = playlist_manager_v5::tryGet();
        pfc::string8 prof;
        if (filesystem::g_get_native_path(core_api::get_profile_path(), prof)) {
            profile_root_ = std::filesystem::path(reinterpret_cast<const char8_t*>(prof.c_str()));
        }
        // Pre-warm cached portable profile directory on the main UI thread so background workers never touch SDK core_api
        (void)preferences::profile_dir();
        meta_worker_ = std::jthread([this](std::stop_token stop) { meta_loop(stop); });
        waveform_worker_ = std::jthread([this](std::stop_token stop) { waveform_loop(stop); });
        online_lyric_worker_ = std::jthread([this](std::stop_token stop) { online_lyric_loop(stop); });
        for (auto& w : art_workers_) {
            w = std::jthread([this](std::stop_token stop) { art_loop(stop); });
        }
        static std::once_flag cache_prune_once;
        std::call_once(cache_prune_once, [this] {
            auto cancel = prune_cancel_;
            enqueue_meta([cancel] { preferences::prune_disk_caches(cancel.get()); }, false);
        });
        // Register in g_active_hosts only after all throwing initialization succeeds so no dangling pointer can leak.
        {
            std::lock_guard lock(g_active_hosts_mutex);
            g_active_hosts.push_back(this);
        }
    }

    ~FoobarHost() override {
        eslyric_.disconnect();
        preferences::flush();
        if (prune_cancel_) prune_cancel_->store(true, std::memory_order_relaxed);
        {
            std::lock_guard lock(g_active_hosts_mutex);
            std::erase(g_active_hosts, this);
        }
        if (HWND old = window_.exchange(nullptr, std::memory_order_acq_rel)) {
            KillTimer(old, 0x4E52);
            preferences::unregister_notify_window(old);
        }
        lifetime_.reset();
        abort_.set();
        ++waveform_gen_;
        cancel_online_lyrics();
        if (active_waveform_abort_) active_waveform_abort_->set();
        meta_worker_.request_stop();
        meta_wake_.notify_all();
        waveform_worker_.request_stop();
        waveform_wake_.notify_all();
        online_lyric_worker_.request_stop();
        online_lyric_wake_.notify_all();
        for (auto& w : art_workers_) w.request_stop();
        art_wake_.notify_all();
        if (meta_worker_.joinable()) meta_worker_.join();
        if (waveform_worker_.joinable()) waveform_worker_.join();
        if (online_lyric_worker_.joinable()) online_lyric_worker_.join();
        for (auto& w : art_workers_) {
            if (w.joinable()) w.join();
        }
        pc_.release();
        pc3_.release();
        pm_.release();
        pm5_.release();
        bool last_host = false;
        {
            std::lock_guard lock(g_active_hosts_mutex);
            last_host = g_active_hosts.empty();
        }
        if (last_host) g_shared_art.clear();
    }

    bool is_real_host() const override { return true; }
    AmberOptions amber_options() const override { return preferences::amber_options(); }

    bool ensure_core_services() {
        if (!core_api::are_services_available()) return false;
        if (!pc_.is_valid()) pc_ = playback_control::tryGet();
        if (!pc3_.is_valid()) pc3_ = playback_control_v3::tryGet();
        if (!pm_.is_valid()) pm_ = playlist_manager::tryGet();
        if (!pm5_.is_valid()) pm5_ = playlist_manager_v5::tryGet();
        return pc_.is_valid() && pm_.is_valid() && pm5_.is_valid();
    }

    void update_ui_selection(const State* state) override {
        if (!state) {
            ui_selection_.release();
            published_track_selection_.reset();
            return;
        }
        if (!core_api::are_services_available()) return;
        if (!ui_selection_.is_valid()) {
            if (auto mgr = ui_selection_manager::tryGet(); mgr.is_valid()) {
                ui_selection_ = mgr->acquire();
            }
        }
        if (!ui_selection_.is_valid()) return;
        const bool has_tracks = state->track_list_focused() && state->focused_track_index >= 0 &&
            catalog_edit_revision_ == playlist_edit_revision_ && state->catalog_playlist_id == state->active_playlist_id;
        const uint64_t revision = has_tracks ? state->track_selection_revision : 0;
        if (published_track_selection_ == revision) return;
        auto items = has_tracks ? track_handles(*state, state->track_action_rows(state->focused_track_index)) : metadb_handle_list{};
        published_track_selection_ = revision;
        const auto holder = ui_selection_;
        if (holder.is_valid()) holder->set_selection_ex(items, contextmenu_item::caller_undefined);
    }

    void mark_queue_dirty(playback_queue_callback::t_change_origin origin) {
        const bool already_dirty = queue_changes_ != 0;
        if (origin == playback_queue_callback::changed_playback_advance) ++queue_advance_revision_;
        queue_changes_ |= origin == playback_queue_callback::changed_user_added ? queue_appended : queue_removed;
        if (!already_dirty) post_notify();
    }

    void bind(HWND window) override {
        if (HWND prev = window_.exchange(window, std::memory_order_acq_rel); prev && prev != window) {
            preferences::unregister_notify_window(prev);
        }
        if (!window) {
            eslyric_.disconnect();
            visual_stream_.release();
            ++waveform_gen_;
            if (active_waveform_abort_) active_waveform_abort_->set();
            return;
        }
        preferences::register_notify_window(window);
        eslyric_.connect(window);
        try {
            auto vm = visualisation_manager::tryGet();
            if (vm.is_valid()) {
                vm->create_stream(visual_stream_, visualisation_manager::KStreamFlagNewFFT);
                service_ptr_t<visualisation_stream_v2> vs2;
                if (visual_stream_.is_valid() && visual_stream_->service_query_t(vs2)) {
                    vs2->request_backlog(0.1);
                }
            }
        } catch (...) {
            visual_stream_.release();
        }
    }

    void load_settings(State& state) override {
        preferences::load(state, true);
        if (state.amber_options.theme == AmberTheme::light ||
            (state.amber_options.theme == AmberTheme::system && state.system_light_theme) ||
            (state.amber_options.theme == AmberTheme::panel && state.host_light_theme_known && state.host_light_theme)) {
            state.theme = ThemeId::silver_fog;
        } else if (state.amber_options.theme == AmberTheme::dark ||
                   (state.amber_options.theme == AmberTheme::system && !state.system_light_theme) ||
                   (state.amber_options.theme == AmberTheme::panel && state.host_light_theme_known && !state.host_light_theme)) {
            state.theme = ThemeId::graphite_silver;
        }
        state.show_lyric_trans = state.amber_options.translated_lyrics;
        state.show_lyric_romaji = state.amber_options.romaji_lyrics;
        state.reduced_motion = state.system_reduced_motion || state.amber_options.reduce_motion;
        state.lyrics_visible = state.lyrics_visible && state.amber_options.lyrics;
        state.lyrics_panel_progress = state.lyrics_visible ? 1.f : 0.f;
        apply_amber_start_view(state);
        state.amber_dashboard = true;
        pref_rev_ = preferences::revision();
        fav_rev_ = preferences::favorites_revision();
    }

    void save_browse(const State& state) override { preferences::save_browse(state); }

    void save_settings(const State& state) override {
        preferences::save(state);
        pref_rev_ = preferences::revision();
    }

    const Pixels* artwork(const std::wstring& album_key) const override {
        auto it = g_shared_art.entries.find(album_key);
        if (it == g_shared_art.entries.end()) return nullptr;
        // True LRU promotion on read
        g_shared_art.lru.splice(g_shared_art.lru.end(), g_shared_art.lru, it->second.lru_it);
        return &it->second.pixels;
    }

    const Pixels* artwork_at(const std::wstring& album_key, size_t index, size_t* out_count = nullptr) const override {
        if (album_key.empty()) {
            if (out_count) *out_count = 0;
            return nullptr;
        }
        if (lightbox_gallery_key_ != album_key) {
            lightbox_gallery_key_ = album_key;
            lightbox_gallery_.clear();
            uint64_t primary_hash = 0;
            bool has_primary_hash = false;
            bool primary_is_low_res = false;
            if (const Pixels* primary = artwork(album_key); primary && primary->width > 0) {
                primary_hash = hash_pixels_content(*primary);
                has_primary_hash = true;
                primary_is_low_res = (primary->width <= 320u && primary->height <= 320u);
                lightbox_gallery_.push_back(*primary);
            }
            metadb_handle_ptr sample;
            if (auto ait = album_handles_.find(album_key); ait != album_handles_.end() && !ait->second.empty()) {
                sample = ait->second.front();
            } else if (auto mit = mosaic_handles_.find(album_key); mit != mosaic_handles_.end() && !mit->second.empty()) {
                sample = mit->second.front();
            } else if (now_handle_.is_valid() && !now_album_key_.empty() && now_album_key_ == album_key) {
                sample = now_handle_;
            }
            if (sample.is_valid()) {
                std::wstring folder_path;
                pfc::string8 local;
                if (filesystem::g_get_native_path(sample->get_path(), local)) {
                    folder_path = std::filesystem::path(wide_from_utf8(local.c_str())).parent_path().wstring();
                }
                const uint64_t gen = ++lightbox_gen_;
                std::weak_ptr<int> alive = lifetime_;
                auto* self = const_cast<FoobarHost*>(this);
                self->enqueue_meta([self, alive, gen, key = album_key, sample, folder_path, primary_hash, has_primary_hash, primary_is_low_res] {
                    if (alive.expired() || self->abort_.is_aborting() || self->lightbox_gen_.load() != gen) return;
                    Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
                    (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
                    std::vector<Pixels> extras;
                    std::set<uint64_t> seen_hashes;
                    bool replace_primary = false;
                    if (has_primary_hash && !primary_is_low_res) seen_hashes.insert(primary_hash);
                    try {
                        class LightboxAbort : public abort_callback {
                        public:
                            LightboxAbort(const abort_callback& base, const std::atomic<uint64_t>& cur_gen, uint64_t expected)
                                : base_(base), cur_gen_(cur_gen), expected_(expected) {}
                            bool is_aborting() const override {
                                return base_.is_aborting() || cur_gen_.load(std::memory_order_relaxed) != expected_;
                            }
                            abort_callback_event get_abort_event() const override { return base_.get_abort_event(); }
                        private:
                            const abort_callback& base_;
                            const std::atomic<uint64_t>& cur_gen_;
                            uint64_t expected_;
                        };
                        LightboxAbort lb_abort(self->abort_, self->lightbox_gen_, gen);
                        static const GUID kGalleryIds[4] = {
                            album_art_ids::cover_front,
                            album_art_ids::cover_back,
                            album_art_ids::disc,
                            album_art_ids::artist,
                        };
                        metadb_handle_list list;
                        list.add_item(sample);
                        pfc::list_t<GUID> ids;
                        for (const auto& id : kGalleryIds) ids.add_item(id);
                        auto art_mgr = album_art_manager_v2::tryGet();
                        if (!art_mgr.is_valid()) return;
                        auto extractor = art_mgr->open(list, ids, lb_abort);
                        if (!extractor.is_valid()) return;
                        for (size_t gi = 0; gi < 4; ++gi) {
                            const auto& id = kGalleryIds[gi];
                            if (lb_abort.is_aborting()) return;
                            try {
                                auto data = extractor->query(id, lb_abort);
                                if (data.is_valid() && data->get_size() > 0) {
                                    auto px = Renderer::decode_image(
                                        {static_cast<const uint8_t*>(data->get_ptr()), data->get_size()}, 1024, wic.Get());
                                    if (px.width && px.height && seen_hashes.insert(hash_pixels_content(px)).second) {
                                        if (gi == 0 && primary_is_low_res && extras.empty()) replace_primary = true;
                                        extras.push_back(std::move(px));
                                    }
                                }
                            } catch (const exception_album_art_not_found&) {
                            }
                        }
                    } catch (...) {
                    }
                    if (!folder_path.empty() && !self->abort_.is_aborting() && self->lightbox_gen_.load() == gen) {
                        try {
                            const std::filesystem::path dir(folder_path);
                            std::error_code ec;
                            if (std::filesystem::is_directory(dir, ec)) {
                                std::vector<std::filesystem::path> imgs;
                                int scanned = 0;
                                std::filesystem::directory_iterator dit(dir, ec), dend;
                                for (; !ec && dit != dend; dit.increment(ec)) {
                                    if (++scanned > 256 || self->abort_.is_aborting() || self->lightbox_gen_.load() != gen) break;
                                    std::error_code item_ec;
                                    if (!dit->is_regular_file(item_ec) || item_ec) continue;
                                    auto ext = dit->path().extension().wstring();
                                    for (auto& ch : ext) if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch + (L'a' - L'A'));
                                    if (ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".webp") {
                                        imgs.push_back(dit->path());
                                    }
                                }
                                std::sort(imgs.begin(), imgs.end());
                                const size_t base_count = (has_primary_hash && !replace_primary) ? 1u : 0u;
                                for (const auto& img : imgs) {
                                    if (extras.size() + base_count >= 8u) break;
                                    if (self->abort_.is_aborting() || self->lightbox_gen_.load() != gen) return;
                                    auto bytes = read_binary_file(img);
                                    if (bytes.empty()) continue;
                                    auto px = Renderer::decode_image(bytes, 1024, wic.Get());
                                    if (!px.width || !px.height) continue;
                                    const uint64_t h = hash_pixels_content(px);
                                    if (primary_is_low_res && !replace_primary && extras.empty()) {
                                        if (has_primary_hash && h == primary_hash && px.width <= 320u && px.height <= 320u) {
                                            seen_hashes.insert(h);
                                            continue;
                                        }
                                        if (px.width > 320u || px.height > 320u) {
                                            replace_primary = true;
                                            seen_hashes.insert(h);
                                            extras.push_back(std::move(px));
                                            continue;
                                        }
                                    }
                                    if (has_primary_hash && !replace_primary && h == primary_hash) {
                                        seen_hashes.insert(h);
                                        continue;
                                    }
                                    if (seen_hashes.insert(h).second) {
                                        extras.push_back(std::move(px));
                                    }
                                }
                            }
                        } catch (...) {
                        }
                    }
                    if (alive.expired() || self->abort_.is_aborting() || self->lightbox_gen_.load() != gen) return;
                    if (!extras.empty()) {
                        WorkerResult r;
                        r.kind = WorkerResult::Kind::lightbox_gallery;
                        r.generation = gen;
                        r.key = key;
                        r.gallery_replace_primary = replace_primary;
                        r.gallery = std::move(extras);
                        self->deliver(std::move(r));
                    }
                }, true);
            }
        }
        if (out_count) *out_count = lightbox_gallery_.size();
        if (index < lightbox_gallery_.size()) return &lightbox_gallery_[index];
        return index == 0 ? artwork(album_key) : nullptr;
    }

    void refresh(State& state) override {
        if (!ensure_core_services()) return;
        playlists_dirty_ = true;
        update_playlists(state);
        catalog_dirty_ = false;

        auto pm = playlist_manager::get();
        auto pm5 = playlist_manager_v5::get();
        size_t count = pm->get_playlist_count();
        if (count == 0) {
            ++generation_;
            const uint64_t next_art_gen = ++art_generation_;
            last_art_pl_guid_.clear();
            prune_stale_art_jobs(next_art_gen);
            active_pl_index_ = pfc::infinite_size;
            state.playlist_index = 0;
            state.active_playlist_id.clear();
            state.catalog_playlist_id.clear();
            state.detail_album_key.clear();
            state.detail_album_index = 0;
            state.focus_track(-1);
            state.busy = false;
            catalog_edit_revision_ = playlist_edit_revision_;
            state.albums.clear();
            state.albums_changed();
            handles_.clear();
            album_handles_.clear();
            return;
        }
        size_t pl_idx = pm5->find_playlist_by_guid(string_to_guid(state.active_playlist_id));
        if (pl_idx >= count) {
            pl_idx = pm->get_active_playlist();
            if (pl_idx >= count) pl_idx = 0;
        }
        state.playlist_index = pl_idx;
        state.active_playlist_id = guid_to_string(pm5->playlist_get_guid(pl_idx));
        active_pl_index_ = pl_idx;

        metadb_handle_list items;
        pm->playlist_get_all_items(pl_idx, items);
        std::vector<metadb_handle_ptr> snapshot;
        snapshot.reserve(items.get_count());
        for (size_t i = 0; i < items.get_count(); ++i) {
            snapshot.push_back(items[i]);
        }

        if (!metadata_load_pending_.load()) {
            metadb_handle_list missing_metadata;
            std::vector<std::string> requested_metadata_ids;
            for (const auto& handle : snapshot) {
                if (!handle.is_valid()) continue;
                const auto id = media_id(handle->get_path(), handle->get_subsong_index());
                if (metadata_load_attempted_.contains(id)) continue;
                auto info = handle->get_info_ref();
                if (!info.is_valid() || info->info().get_length() <= 0.0) {
                    missing_metadata.add_item(handle);
                    requested_metadata_ids.push_back(id);
                }
            }
            bool expected = false;
            if (missing_metadata.get_count() > 0 && metadata_load_pending_.compare_exchange_strong(expected, true)) {
                if (metadata_load_attempted_.size() > 32768) metadata_load_attempted_.clear();
                metadata_load_attempted_.insert(requested_metadata_ids.begin(), requested_metadata_ids.end());
                std::weak_ptr<int> alive = lifetime_;
                auto completion = fb2k::makeCompletionNotify([this, alive](unsigned) {
                    if (alive.expired()) return;
                    metadata_load_pending_.store(false);
                    catalog_dirty_ = true;
                    playlists_dirty_ = true;
                    playlist_scan_signature_.clear();
                    post_notify();
                });
                try {
                    metadb_io_v2::get()->load_info_async(
                        missing_metadata, metadb_io::load_info_force, window_.load(std::memory_order_acquire),
                        metadb_io_v2::op_flag_background | metadb_io_v2::op_flag_silent, completion);
                } catch (...) {
                    metadata_load_pending_.store(false);
                }
            }
        }

        const std::string prev_art_pl = last_art_pl_guid_;
        last_art_pl_guid_ = state.active_playlist_id;
        const uint64_t gen = ++generation_;
        if (prev_art_pl != last_art_pl_guid_) {
            prune_stale_art_jobs(++art_generation_);
        }
        std::string pl_guid = state.active_playlist_id;
        state.busy = true;
        enqueue_meta([this, gen, revision = playlist_edit_revision_, pl_guid = std::move(pl_guid), snapshot = std::move(snapshot)] {
            WorkerResult r;
            const auto fav_snap = preferences::favorites_snapshot();
            std::vector<Track> tracks;
            tracks.reserve(snapshot.size());
            r.handles.reserve(snapshot.size());
            for (size_t i = 0; i < snapshot.size(); ++i) {
                if (gen != generation_.load() || abort_.is_aborting()) return;
                if (!snapshot[i].is_valid()) continue;
                tracks.push_back(describe_handle(snapshot[i], i, &fav_snap, true));
                r.handles.emplace(tracks.back().id, snapshot[i]);
            }
            r.kind = WorkerResult::Kind::albums;
            r.generation = gen;
            r.playlist_revision = revision;
            r.playlist_id = pl_guid;
            r.albums = group_albums(std::move(tracks));
            deliver(std::move(r));
        }, true);
    }

    bool update_audio_visuals(State& state, bool playing, double elapsed) {
        auto& pcm = pcm_chunk_;
        auto& spectrum = spectrum_chunk_;
        bool window_visible = true;
        float dip_w = 1440.f;
        float dip_h = 900.f;
        if (HWND w = window_.load(std::memory_order_acquire)) {
            window_visible = IsWindowVisible(w) != FALSE;
            if (window_visible) {
                RECT cr{};
                GetClientRect(w, &cr);
                const UINT d = GetDpiForWindow(w);
                const float sc = d >= 48 ? 96.f / d : 1.f;
                dip_w = (cr.right - cr.left) * sc;
                dip_h = (cr.bottom - cr.top) * sc;
            }
        }
        bool vu_visible = window_visible && !state.amber_focus_lyrics &&
                          state.lyrics_visible && state.amber_options.lyrics &&
                          dip_w >= 1050.f && dip_h >= 372.f;
        bool spectrum_visible = window_visible && state.amber_options.spectrum &&
            (state.amber_focus_lyrics
                ? (dip_w >= 900.f && dip_h >= 612.f)
                : (vu_visible && dip_h >= 432.f));
        if (!state.amber_dashboard) {
            vu_visible = false;
            spectrum_visible = false;
        }
        const bool need_live_rate = playing && (state.playback.live_sample_rate == 0 || state.signal_path_open);
        if (!vu_visible && !spectrum_visible && !need_live_rate) {
            return false;
        }

        double absolute_time = 0.0;
        const bool have_time = playing && visual_stream_.is_valid() && visual_stream_->get_absolute_time(absolute_time);
        const bool have_pcm = have_time && (vu_visible || need_live_rate) &&
                              visual_stream_->get_chunk_absolute(pcm, std::max(0.0, absolute_time - 0.06), 0.05);
        const bool have_spectrum = have_time &&
                                   spectrum_visible &&
                                   visual_stream_->get_spectrum_absolute(spectrum, absolute_time, 4096);

        float left_rms = 0.f;
        float right_rms = 0.f;
        if (have_pcm && !pcm.is_empty() && pcm.get_data()) {
            state.playback.live_sample_rate = pcm.get_srate();
            state.playback.live_channels = pcm.get_channels();
            if (vu_visible) {
                const unsigned channels = pcm.get_channels();
                const size_t samples = pcm.get_sample_count();
                const audio_sample* data = pcm.get_data();
                if (channels > 0 && samples > 0) {
                    double left_sum = 0.0;
                    double right_sum = 0.0;
                    size_t valid_samples = 0;
                    for (size_t i = 0; i < samples; ++i) {
                        const double left = data[i * channels];
                        const double right = data[i * channels + (channels > 1 ? 1 : 0)];
                        if (!std::isfinite(left) || !std::isfinite(right)) continue;
                        left_sum += left * left;
                        right_sum += right * right;
                        ++valid_samples;
                    }
                    if (valid_samples > 0) {
                        left_rms = static_cast<float>(std::sqrt(left_sum / valid_samples));
                        right_rms = static_cast<float>(std::sqrt(right_sum / valid_samples));
                    }
                }
            }
        }

        if (vu_visible) {
            update_level_meter(state.audio, left_rms, right_rms, elapsed);
        }
        if (spectrum_visible) {
            const bool valid_spectrum = have_spectrum && !spectrum.is_empty() && spectrum.get_data() != nullptr;
            const audio_sample* bins = valid_spectrum ? spectrum.get_data() : nullptr;
            const size_t bin_count = valid_spectrum ? spectrum.get_sample_count() : 0;
            const unsigned channels = valid_spectrum ? spectrum.get_channels() : 0;
            update_spectrum(state.audio, {bins, bin_count * channels}, channels,
                            valid_spectrum ? spectrum.get_srate() : 0, elapsed);
        }
        return vu_visible || spectrum_visible;
    }

    void tick(State& state, double dt) override {
        if (!ensure_core_services()) return;
        if (state.removal_revision != playlist_edit_revision_) state.removal_playlist_id.clear();
        if (artwork_refresh_pending_) {
            // Preserve currently displayed covers in artwork_ so covers NEVER vanish or flicker
            // when foobar plugins (e.g. playcount/tags/ReplayGain) fire item-modified notifications.
            // Mark active keys for silent background re-verification; store_artwork_lru keeps the
            // existing revision untouched whenever pixel content is unchanged.
            if (!state.playback.album_key.empty()) {
                force_art_refresh_keys_.insert(state.playback.album_key);
                preferences::invalidate_cached_thumb(state.playback.album_key);
                missing_art_.erase(state.playback.album_key);
            }
            if (const auto* active = state.depth == Depth::tracks ? state.detail_album() : state.focused_cf_album()) {
                force_art_refresh_keys_.insert(active->key);
                preferences::invalidate_cached_thumb(active->key);
                missing_art_.erase(active->key);
            }
            artwork_refresh_pending_ = false;
        }
        // Invalidate older worker generations before accepting results after edits.
        if (catalog_dirty_) refresh(state);

        std::deque<WorkerResult> ready;
        bool has_more_results = false;
        {
            std::lock_guard lock(result_mutex_);
            // Keep a burst of decoded covers from monopolizing the UI thread,
            // while never starving albums/lyrics/waveform/imported or queued results.
            size_t decoded_art_budget = 0;
            while (!results_.empty() && decoded_art_budget < 4) {
                auto& front = results_.front();
                const bool is_live_art = front.kind == WorkerResult::Kind::artwork &&
                    !front.aborted && (front.pin_art || front.generation == art_generation_.load());
                ready.push_back(std::move(front));
                results_.pop_front();
                if (is_live_art) ++decoded_art_budget;
            }
            has_more_results = !results_.empty();
        }
        if (has_more_results) post_notify();

        bool any_visual_update = false;
        for (auto& r : ready) {
            if (r.kind == WorkerResult::Kind::albums && r.generation == generation_.load() &&
                r.playlist_revision >= catalog_edit_revision_ &&
                (r.playlist_id.empty() || r.playlist_id == state.active_playlist_id)) {
                const bool same_playlist = !state.catalog_playlist_id.empty() && state.catalog_playlist_id == r.playlist_id;
                const std::wstring prev_detail = state.detail_album_key;
                std::string prev_detail_track_id;
                if (const Album* da = state.detail_album(); da && !da->tracks.empty()) {
                    prev_detail_track_id = da->tracks.front().id;
                }
                std::wstring prev_cf_key;
                std::string prev_cf_track_id;
                if (!state.albums.empty()) {
                    const size_t target_idx = static_cast<size_t>(mod_int(
                        static_cast<int>(std::llround(state.cf.target)), static_cast<int>(state.albums.size())));
                    const Album& cfa = state.albums[target_idx];
                    prev_cf_key = cfa.key;
                    if (!cfa.tracks.empty()) prev_cf_track_id = cfa.tracks.front().id;
                }
                const double cf_rel_offset = state.albums.empty()
                    ? 0.0
                    : std::clamp(state.cf.pos - state.cf.target,
                                 -static_cast<double>(state.albums.size()),
                                 static_cast<double>(state.albums.size()));

                if (clear_sort_on_albums_ || !same_playlist) {
                    state.active_sort_mode = -1;
                    state.active_sort_desc = false;
                    clear_sort_on_albums_ = false;
                    if (!same_playlist) {
                        manual_track_order_albums_.clear();
                        state.list_scroll = 0.f;
                    }
                }
                // Preserve user's active sort order across background metadata/tag refreshes on the same playlist
                if (same_playlist && !state.is_list_view() && state.active_sort_mode >= 0 && r.albums.size() > 1) {
                    const auto mode = static_cast<SortMode>(std::clamp(state.active_sort_mode, 0, static_cast<int>(SortMode::shuffle)));
                    if (mode != SortMode::shuffle) {
                        sort_albums(r.albums, mode, state.active_sort_desc ? SortDirection::descending : SortDirection::ascending, 0);
                    }
                }
                if (same_playlist && !manual_track_order_albums_.empty()) {
                    for (auto& alb : r.albums) {
                        if (manual_track_order_albums_.contains(alb.key) && alb.tracks.size() > 1) {
                            std::stable_sort(alb.tracks.begin(), alb.tracks.end(), [](const Track& a, const Track& b) {
                                return a.source_index < b.source_index;
                            });
                            alb.invalidate_track_layout();
                        }
                    }
                }

                handles_ = std::move(r.handles);
                album_handles_.clear();
                if (track_album_key_cache_.size() > 16384) track_album_key_cache_.clear();
                for (auto& alb : r.albums) {
                    auto& vec = album_handles_[alb.key];
                    for (size_t ti = 0; ti < alb.tracks.size(); ++ti) {
                        track_album_key_cache_[alb.tracks[ti].id] = alb.key;
                        if (vec.size() < 3) {
                            if (auto hit = handles_.find(alb.tracks[ti].id); hit != handles_.end()) {
                                vec.push_back(hit->second);
                            }
                        }
                    }
                    if (auto it = g_shared_art.entries.find(alb.key); it != g_shared_art.entries.end() && it->second.pixels.has_mesh) {
                        alb.mesh_colors = it->second.pixels.mesh_colors;
                        alb.has_custom_mesh = true;
                    }
                }
                if (state.is_list_view()) {
                    if (catalog_edit_revision_ != r.playlist_revision || state.catalog_playlist_id != r.playlist_id) {
                        state.focus_track(-1);
                    }
                } else {
                    const Album* old_album = state.detail_album();
                    const auto replacement = state.focused_track_index < 0 ? r.albums.end() :
                        std::find_if(r.albums.begin(), r.albums.end(), [&](const auto& album) { return album.key == prev_detail; });
                    auto same_row = [&](size_t row) {
                        return old_album && replacement != r.albums.end() && row < old_album->tracks.size() &&
                            row < replacement->tracks.size() && old_album->tracks[row].id == replacement->tracks[row].id &&
                            old_album->tracks[row].source_index == replacement->tracks[row].source_index;
                    };
                    if (catalog_edit_revision_ != r.playlist_revision || state.catalog_playlist_id != r.playlist_id ||
                        (state.focused_track_index >= 0 && !same_row(state.focused_track_index)) ||
                        (state.track_selection_anchor >= 0 && !same_row(state.track_selection_anchor)) ||
                        !std::all_of(state.selected_track_rows.begin(), state.selected_track_rows.end(), same_row)) {
                        state.focus_track(-1);
                    }
                }
                state.albums = std::move(r.albums);
                state.catalog_playlist_id = r.playlist_id;
                state.albums_changed();
                catalog_edit_revision_ = r.playlist_revision;
                state.busy = false;
                if (!state.playback.track_id.empty()) {
                    std::wstring resolved_key;
                    if (const size_t playing_alb = find_playing_album_index(state); playing_alb < state.albums.size()) {
                        resolved_key = state.albums[playing_alb].key;
                    } else if (auto hit = track_album_key_cache_.find(state.playback.track_id); hit != track_album_key_cache_.end()) {
                        resolved_key = hit->second;
                    }
                    if (!resolved_key.empty() && state.playback.album_key != resolved_key) {
                        state.playback.album_key = resolved_key;
                        if (now_handle_.is_valid() && !has_art(resolved_key, true)) {
                            queue_art_request(resolved_key, {now_handle_}, 0, true);
                        }
                    }
                }
                auto find_album_by_key_or_track = [&](const std::wstring& key, const std::string& track_id) -> size_t {
                    if (!key.empty()) {
                        for (size_t i = 0; i < state.albums.size(); ++i) {
                            if (state.albums[i].key == key) return i;
                        }
                    }
                    if (!track_id.empty()) {
                        for (size_t i = 0; i < state.albums.size(); ++i) {
                            for (const auto& t : state.albums[i].tracks) {
                                if (t.id == track_id) return i;
                            }
                        }
                    }
                    return SIZE_MAX;
                };
                if (const size_t found_detail = find_album_by_key_or_track(prev_detail, prev_detail_track_id);
                    found_detail != SIZE_MAX) {
                    state.detail_album_index = found_detail;
                }
                if (state.detail_album_index >= state.albums.size()) state.detail_album_index = 0;
                if (const auto* album = state.detail_album()) {
                    const bool same_detail = (album->key == prev_detail) ||
                        (!prev_detail_track_id.empty() && album->match_playback_track(prev_detail_track_id).first_row != SIZE_MAX);
                    state.detail_album_key = album->key;
                    if (state.is_list_view()) {
                        const size_t flat_n = flat_playlist_tracks(state).size();
                        const bool oob_sel = std::any_of(state.selected_track_rows.begin(), state.selected_track_rows.end(),
                            [flat_n](size_t r) { return r >= flat_n; });
                        if ((state.focused_track_index >= 0 && static_cast<size_t>(state.focused_track_index) >= flat_n) || oob_sel) {
                            state.focus_track(-1);
                        }
                    } else if (!same_detail || static_cast<size_t>(state.focused_track_index) >= album->tracks.size()) {
                        state.focus_track(-1);
                        if (!same_detail) state.detail_scroll = 0.f;
                    }
                } else {
                    state.detail_album_key.clear();
                    state.detail_scroll = 0.f;
                    state.list_scroll = 0.f;
                    state.focus_track(-1);
                }
                const bool user_navigated = state.user_browse_revision != browse_rev_at_switch_;
                if (!state.albums.empty()) {
                    const size_t n = state.albums.size();
                    const size_t found_cf = same_playlist ? find_album_by_key_or_track(prev_cf_key, prev_cf_track_id) : SIZE_MAX;
                    if (found_cf != SIZE_MAX) {
                        // Keep the user anchored on the exact same album (never clamp wrapped circular indices back to 0!)
                        const double target_d = static_cast<double>(found_cf);
                        state.cf.target = target_d;
                        state.cf.pos = target_d + cf_rel_offset;
                    } else if (!initial_cf_centered_ && !user_navigated &&
                               (!state.playback.album_key.empty() || !state.playback.track_id.empty()) &&
                               state.cf.target == 0.0) {
                        if (const size_t playing_alb = find_playing_album_index(state); playing_alb < n) {
                            state.cf.target = static_cast<double>(playing_alb);
                            state.cf.pos = static_cast<double>(playing_alb);
                            state.cf.vel = 0.0;
                            initial_cf_centered_ = true;
                        }
                    } else if (n < 5) {
                        state.cf.target = std::clamp(state.cf.target, 0.0, double(n - 1));
                        state.cf.pos = std::clamp(state.cf.pos, 0.0, double(n - 1));
                    } else {
                        // Circular wrap normalization (never snap -1 back to 0!)
                        const double nd = static_cast<double>(n);
                        double t = std::fmod(state.cf.target, nd);
                        if (t < 0.0) t += nd;
                        state.cf.target = t;
                        state.cf.pos = t + cf_rel_offset;
                    }
                }
                if (restore_browse_pending_ && !user_navigated && preferences::restore_browse(state,
                    panel_client_bounds(window_.load(std::memory_order_acquire)), restore_sidebar_pending_)) initial_cf_centered_ = true;
                if (startup_view_pending_ && !user_navigated && state.amber_options.view != AmberStartView::panel) apply_amber_start_view(state);
                if (pending_cf_playback_sync_) {
                    if (state.user_browse_revision == pending_cf_sync_browse_rev_) {
                        sync_coverflow_to_playback(state);
                    }
                    pending_cf_playback_sync_ = false;
                }
                finish_locate(state);
                pending_locate_.clear();
                startup_view_pending_ = restore_browse_pending_ = restore_sidebar_pending_ = false;
                clamp_browse(state);
                if (state.favorites_view || favorites_dirty_) sync_favorites_list(state, false);
                update_fluid_target(state);
                any_visual_update = true;
            } else if (r.kind == WorkerResult::Kind::playlists_scan && r.generation == pl_scan_gen_.load()) {
                mosaic_handles_.clear();
                for (auto& scan : r.pl_scans) {
                    for (auto& pl : state.playlists) {
                        if (pl.id == scan.id) {
                            pl.album_count = scan.album_count;
                            pl.mosaic_keys = std::move(scan.mosaic_keys);
                            break;
                        }
                    }
                    for (auto& [k, h] : scan.mosaic_handles) {
                        missing_art_.erase(k);
                        if (mosaic_handles_[k].empty()) mosaic_handles_[k].push_back(h);
                    }
                }
                ++mosaic_scan_rev_;
                any_visual_update = true;
            } else if (r.kind == WorkerResult::Kind::artwork) {
                if (auto pit = pending_art_.find(r.key); pit != pending_art_.end() && (!pit->second || r.high_res)) {
                    pending_art_.erase(pit);
                    if (r.aborted || (!r.pin_art && r.generation != art_generation_.load())) {
                        ++art_completed_rev_;
                    }
                }
                if (r.aborted || (!r.pin_art && r.generation != art_generation_.load())) continue;
                if (r.force_refresh) force_art_refresh_keys_.erase(r.key);
                if (r.pixels.width && r.pixels.height) {
                    missing_art_.erase(r.key);
                    store_artwork_lru(r.key, std::move(r.pixels), r.high_res, r.force_refresh);
                    auto sit = g_shared_art.entries.find(r.key);
                    if (sit != g_shared_art.entries.end() && sit->second.pixels.has_mesh) {
                        const auto& stored = sit->second.pixels;
                        for (auto& alb : state.albums) {
                            if (alb.key == r.key) {
                                alb.mesh_colors = stored.mesh_colors;
                                alb.has_custom_mesh = true;
                            }
                        }
                    }
                    ++art_completed_rev_;
                    if (r.key == state.playback.album_key || r.key == state.detail_album_key || state.playback.album_key.empty()) {
                        update_fluid_target(state);
                    }
                    any_visual_update = true;
                } else {
                    if (r.force_refresh) {
                        preferences::invalidate_cached_thumb(r.key);
                        if (auto sit = g_shared_art.entries.find(r.key); sit != g_shared_art.entries.end()) {
                            g_shared_art.bytes -= std::min(g_shared_art.bytes, sit->second.pixels.bgra.size());
                            g_shared_art.lru.erase(sit->second.lru_it);
                            g_shared_art.entries.erase(sit);
                            any_visual_update = true;
                        }
                    }
                    if (missing_art_.size() > 4096) missing_art_.clear();
                    missing_art_.insert(r.key);
                    ++art_completed_rev_;
                }
            } else if (r.kind == WorkerResult::Kind::lyrics && r.track_id == state.playback.track_id &&
                       r.generation == lyric_gen_.load()) {
                lyric_local_pending_ = false;
                if (!lyric_manual_ && !r.lyric.lines.empty()) {
                    lyric_from_eslyric_ = false;
                    lyric_online_fallback_delay_ = 0.0;
                    cancel_online_lyrics();
                    ++state.lyrics_revision;
                    state.lyrics = std::move(r.lyric.lines);
                    state.lyrics_synced = r.lyric.synced;
                    state.lyrics_source = std::move(r.lyric.source);
                    state.lyrics_raw = std::move(r.lyric.raw_text);
                    state.last_lyric_index = -1;
                    state.lyrics_scroll = 0.f;
                    state.lyrics_searching = false;
                    lyric_search_remaining_ = 0.0;
                    any_visual_update = true;
                } else if (!lyric_manual_ && state.lyrics.empty() && state.amber_options.lyrics) {
                    const std::wstring clean_t = clean_lyric_title(state.playback.title);
                    const std::wstring prim_a = primary_lyric_artist(!now_primary_artist_.empty() ? now_primary_artist_ : state.playback.artist);
                    if (eslyric_.request(clean_t, prim_a)) {
                        state.lyrics_searching = true;
                        lyric_search_remaining_ = 20.0;
                        lyric_online_fallback_delay_ = 3.2;
                        any_visual_update = true;
                    } else if (request_online_lyrics(state)) {
                        state.lyrics_searching = true;
                        lyric_search_remaining_ = 16.0;
                        any_visual_update = true;
                    }
                }
            } else if (r.kind == WorkerResult::Kind::online_lyrics && r.track_id == state.playback.track_id &&
                       r.generation == online_lyric_gen_.load()) {
                const bool notify = std::exchange(online_lyric_manual_notice_, false);
                if (!r.lyric.lines.empty() && (lyric_manual_ || state.lyrics.empty())) {
                    lyric_manual_ = false;
                    eslyric_.set_manual(false);
                    lyric_from_eslyric_ = false;
                    lyric_local_pending_ = false;
                    lyric_online_fallback_delay_ = 0.0;
                    ++state.lyrics_revision;
                    state.lyrics = std::move(r.lyric.lines);
                    state.lyrics_synced = r.lyric.synced;
                    state.lyrics_source = std::move(r.lyric.source);
                    state.lyrics_raw = std::move(r.lyric.raw_text);
                    state.last_lyric_index = -1;
                    state.lyrics_scroll = 0.f;
                    state.lyrics_searching = false;
                    lyric_search_remaining_ = 0.0;
                    if (notify) state.show_notice(ui_text(state, L"已获取在线歌词", L"Lyrics found"), 2.0);
                    any_visual_update = true;
                } else if (r.lyric.lines.empty() && (lyric_manual_ || (state.lyrics.empty() && !state.eslyric_available))) {
                    if (!state.eslyric_available) lyric_manual_ = false;
                    state.lyrics_searching = false;
                    lyric_search_remaining_ = 0.0;
                    if (notify && !state.eslyric_available) state.show_notice(ui_text(state, L"未找到匹配歌词", L"No matching lyrics"), 2.4);
                    any_visual_update = true;
                }
            } else if (r.kind == WorkerResult::Kind::waveform && r.track_id == state.playback.track_id &&
                       r.generation == waveform_gen_.load(std::memory_order_relaxed) &&
                       state.amber_options.waveform && r.waveform) {
                state.waveform = std::move(r.waveform);
                any_visual_update = true;
            } else if (r.kind == WorkerResult::Kind::lightbox_gallery && r.generation == lightbox_gen_.load() &&
                       r.key == lightbox_gallery_key_) {
                size_t start_idx = 0;
                if (r.gallery_replace_primary && !r.gallery.empty()) {
                    r.gallery[0].revision = ++g_shared_art.revision;
                    if (lightbox_gallery_.empty()) lightbox_gallery_.push_back(std::move(r.gallery[0]));
                    else lightbox_gallery_[0] = std::move(r.gallery[0]);
                    start_idx = 1;
                }
                for (size_t gi = start_idx; gi < r.gallery.size(); ++gi) {
                    if (lightbox_gallery_.size() >= 8u) break;
                    r.gallery[gi].revision = ++g_shared_art.revision;
                    lightbox_gallery_.push_back(std::move(r.gallery[gi]));
                }
                if (state.cover_lightbox_open && state.cover_lightbox_key == lightbox_gallery_key_) {
                    state.cover_lightbox_count = std::max<size_t>(1u, lightbox_gallery_.size());
                    any_visual_update = true;
                }
            } else if (r.kind == WorkerResult::Kind::imported && !r.aborted && !r.imported.empty()) {
                auto pm = playlist_manager::get();
                auto pm5 = playlist_manager_v5::get();
                size_t target_pl = pm5->find_playlist_by_guid(r.target_playlist_guid);
                if (target_pl != pfc::infinite_size && target_pl < pm->get_playlist_count()) {
                    if (pm->playlist_lock_get_filter_mask(target_pl) & playlist_lock::filter_add) {
                        state.show_notice(ui_text(state, L"当前播放列表已锁定", L"Playlist is locked"));
                    } else {
                        metadb_handle_list list;
                        for (const auto& h : r.imported) list.add_item(h);
                        pm->playlist_undo_backup(target_pl);
                        if (pm->playlist_add_items(target_pl, list, pfc::bit_array_false())) {
                            catalog_dirty_ = true;
                        } else {
                            state.show_notice(ui_text(state, L"无法添加到当前播放列表", L"Unable to add to playlist"));
                        }
                    }
                }
            }
        }

        if (!state.cover_lightbox_open && (!lightbox_gallery_.empty() || !lightbox_gallery_key_.empty())) {
            // Release up to ~32 MB of high-res lightbox slides once the lightbox closes and cancel any pending scan.
            ++lightbox_gen_;
            lightbox_gallery_.clear();
            lightbox_gallery_.shrink_to_fit();
            lightbox_gallery_key_.clear();
        }
        now_album_key_ = state.playback.album_key;
        if (catalog_dirty_) {
            const ULONGLONG now_tick = GetTickCount64();
            if (catalog_debounce_until_ != 0 && now_tick < catalog_debounce_until_) {
                if (HWND w = window_.load(std::memory_order_acquire)) {
                    const UINT wait_ms = static_cast<UINT>(std::clamp<ULONGLONG>(catalog_debounce_until_ - now_tick, 20, 250));
                    SetTimer(w, 0x4E52, wait_ms, &FoobarHost::debounce_timer_proc);
                }
            } else {
                catalog_debounce_until_ = 0;
                if (HWND w = window_.load(std::memory_order_acquire)) KillTimer(w, 0x4E52);
                refresh(state);
            }
        }
        if (playlists_dirty_) update_playlists(state);

        const bool options_changed = pref_rev_ != preferences::revision();
        const bool favs_changed = fav_rev_ != preferences::favorites_revision();
        if (options_changed) {
            const auto previous_start_view = state.amber_options.view;
            const bool previous_opt_lyrics = state.amber_options.lyrics;
            // Global preferences edit always takes effect even if a previous layout config set mask bits
            state.amber_options_mask = 0;
            preferences::load(state, false);
            if (state.amber_options.theme == AmberTheme::light ||
                (state.amber_options.theme == AmberTheme::system && state.system_light_theme) ||
                (state.amber_options.theme == AmberTheme::panel && state.host_light_theme_known && state.host_light_theme)) state.theme = ThemeId::silver_fog;
            else if (state.amber_options.theme == AmberTheme::dark ||
                (state.amber_options.theme == AmberTheme::system && !state.system_light_theme) ||
                (state.amber_options.theme == AmberTheme::panel && state.host_light_theme_known && !state.host_light_theme)) state.theme = ThemeId::graphite_silver;
            if (!state.amber_options.lyrics) {
                state.lyrics_visible = false;
                state.lyrics_panel_progress = 0.f;
                state.lyrics_panel_animating = false;
            } else if (!previous_opt_lyrics) {
                state.lyrics_visible = true;
                state.lyrics_panel_progress = 1.f;
                state.lyrics_panel_animating = false;
                if (state.lyrics.empty() && !state.playback.track_id.empty() && now_handle_.is_valid() && !lyric_local_pending_) {
                    request_lyrics(describe_handle(now_handle_), now_handle_);
                }
            }
            if (previous_start_view != state.amber_options.view) {
                cancel_pending_navigation();
                apply_amber_start_view(state);
            }
            pref_rev_ = preferences::revision();
            update_fluid_target(state);
            any_visual_update = true;
        }
        if (favs_changed) {
            fav_rev_ = preferences::favorites_revision();
            preferences::load(state, false);
            const auto fav_snap = preferences::favorites_snapshot();
            for (auto& alb : state.albums) {
                for (auto& t : alb.tracks) {
                    t.favorite = !fav_snap.empty() && preferences::matches_favorites_snapshot(fav_snap, t.id);
                }
            }
            favorites_dirty_ = true;
            if (state.favorites_view) sync_favorites_list(state, false);
            any_visual_update = true;
        }
        if (favorites_dirty_ && state.favorites_view) {
            sync_favorites_list(state, false);
            any_visual_update = true;
        }

        // Sync real playback_control state using cached SDK singletons (zero per-frame global service lookups)
        if (!pc_.is_valid()) pc_ = playback_control::tryGet();
        if (!pc3_.is_valid()) pc3_ = playback_control_v3::tryGet();
        if (!pm_.is_valid()) pm_ = playlist_manager::tryGet();
        if (!pm5_.is_valid()) pm5_ = playlist_manager_v5::tryGet();
        if (!pc_.is_valid() || !pm_.is_valid() || !pm5_.is_valid()) return;
        auto& pc = pc_;
        state.playback.playing = pc->is_playing();
        state.playback.paused = pc->is_paused();
        state.playback.stop_after_current = pc->get_stop_after_current();
        config_poll_elapsed_ += dt;
        bool rg_refreshed = false;
        if (config_poll_elapsed_ >= 0.5 || playback_dirty_ || playlists_dirty_ || !config_polled_once_) {
            config_poll_elapsed_ = 0.0;
            config_polled_once_ = true;
            state.playback.cursor_follows = config_object::g_get_data_bool_simple(
                standard_config_objects::bool_cursor_follows_playback, state.playback.cursor_follows);
            state.playback.playback_follows = config_object::g_get_data_bool_simple(
                standard_config_objects::bool_playback_follows_cursor, state.playback.playback_follows);
            if (!playback_dirty_) {
                refresh_replaygain_and_output(state, now_handle_);
                rg_refreshed = true;
            }
        }
        state.playback.seekable = pc->playback_can_seek();
        state.playback.muted = pc->is_muted();
        state.playback.volume_db = pc->get_volume();
        state.playback.custom_volume = pc3_.is_valid() && pc3_->custom_volume_is_active();
        if (!state.playback.muted) {
            state.playback.volume = db_to_volume(state.playback.volume_db);
        }
        state.playback.duration = pc->playback_get_length();
        double pos = pc->playback_get_position();
        if (state.playback.paused) {
            if (paused_pos_ < 0.0) paused_pos_ = pos;
            state.playback.elapsed = paused_pos_;
        } else {
            paused_pos_ = -1.0;
            state.playback.elapsed = pos;
        }

        auto& pm = pm_;
        const size_t order = pm->playback_order_get_active();
        if (state.playback.playing) {
            size_t playing_pl = 0, playing_item = 0;
            if (pm->get_playing_item_location(&playing_pl, &playing_item) && playing_pl < pm->get_playlist_count()) {
                if (playing_pl != cached_playing_pl_ || cached_playing_pl_guid_.empty()) {
                    cached_playing_pl_ = playing_pl;
                    cached_playing_pl_guid_ = guid_to_string(pm5_->playlist_get_guid(playing_pl));
                }
                if (state.playback.playing_playlist_id != cached_playing_pl_guid_)
                    state.playback.playing_playlist_id = cached_playing_pl_guid_;
                state.playback.playing_item_index = playing_item;
            } else {
                cached_playing_pl_ = SIZE_MAX;
                cached_playing_pl_guid_.clear();
                state.playback.playing_playlist_id.clear();
                state.playback.playing_item_index = SIZE_MAX;
            }
        } else if (cached_playing_pl_ != SIZE_MAX || !state.playback.playing_playlist_id.empty()) {
            cached_playing_pl_ = SIZE_MAX;
            cached_playing_pl_guid_.clear();
            state.playback.playing_playlist_id.clear();
            state.playback.playing_item_index = SIZE_MAX;
        }
        if (order != cached_order_index_ || state.playback.order_name.empty()) {
            cached_order_index_ = order;
            cached_order_name_ = order < pm->playback_order_get_count() ? wide_from_utf8(pm->playback_order_get_name(order)) : L"Default";
            state.playback.order_name = cached_order_name_;
        }
        state.playback.order_index = static_cast<unsigned>(order);
        state.playback.repeat = order == 1 ? RepeatMode::all : (order == 2 ? RepeatMode::one : RepeatMode::off);
        state.playback.shuffle = (order >= 3 && order <= 6);

        const bool waveform_just_enabled = state.amber_options.waveform && !waveform_enabled_;
        const bool waveform_just_disabled = !state.amber_options.waveform && waveform_enabled_;
        waveform_enabled_ = state.amber_options.waveform;
        if (waveform_just_disabled) {
            ++waveform_gen_;
            if (active_waveform_abort_) active_waveform_abort_->set();
            waveform_requested_id_.clear();
            if (state.waveform) {
                state.waveform.reset();
                any_visual_update = true;
            }
        }
        metadb_handle_ptr now;
        if (pc->get_now_playing(now)) {
            if (play_history_.current.empty()) {
                play_history_.on_track_started(current_playing_history_item(now));
            }
            const bool same_handle = now == now_handle_ && !last_now_id_.empty();
            const bool occurrence_changed =
                state.playback.playing_item_index != last_now_item_index_ ||
                state.playback.playing_playlist_id != last_now_playlist_id_;
            if (!same_handle || playback_dirty_ || occurrence_changed || new_track_event_) {
                std::string now_id = media_id(now->get_path(), now->get_subsong_index());
                now_handle_ = now;
                const bool had_previous_track = !last_now_id_.empty();
                const bool new_track = now_id != last_now_id_;
                const bool track_event = std::exchange(new_track_event_, false);
                const bool switched_track = new_track || (had_previous_track && track_event);
                const bool started_after_startup = new_track && !had_previous_track && !restore_browse_pending_;
                if (new_track) {
                    dynamic_stream_title_.clear();
                    dynamic_stream_artist_.clear();
                    dynamic_stream_album_.clear();
                }
                Track t = describe_handle(now);
                if (!dynamic_stream_title_.empty()) t.title = dynamic_stream_title_;
                if (!dynamic_stream_artist_.empty()) {
                    t.artist = dynamic_stream_artist_;
                    t.artist_credit.clear();
                }
                if (!dynamic_stream_album_.empty()) t.album = dynamic_stream_album_;
                const bool lyric_identity_changed = new_track ||
                    state.playback.title != t.title || state.playback.artist != t.credited_artists();
                std::wstring key;
                // Prefer exact match in current catalog (respecting playing_item_index for duplicates)
                // before falling back to cross-playlist cache or raw track metadata.
                if (!state.albums.empty()) {
                    if (state.playback.playing_item_index != SIZE_MAX &&
                        !state.catalog_playlist_id.empty() &&
                        state.catalog_playlist_id == state.playback.playing_playlist_id) {
                        for (const auto& alb : state.albums) {
                            for (const auto& trk : alb.tracks) {
                                if (trk.source_index == state.playback.playing_item_index && trk.id == now_id) {
                                    key = alb.key;
                                    break;
                                }
                            }
                            if (!key.empty()) break;
                        }
                    }
                    if (key.empty()) {
                        for (const auto& alb : state.albums) {
                            if (alb.match_playback_track(now_id).first_row != SIZE_MAX) {
                                key = alb.key;
                                break;
                            }
                        }
                    }
                }
                if (key.empty()) {
                    if (auto kit = track_album_key_cache_.find(now_id); kit != track_album_key_cache_.end() && !kit->second.empty()) {
                        key = kit->second;
                    } else {
                        key = resolve_playback_album_key(state, now_id, t);
                    }
                }
                state.playback.track_id = now_id;
                state.playback.title = t.title;
                state.playback.artist = t.credited_artists();
                state.playback.album_title = t.album;
                state.playback.spec = t.spec;
                state.playback.codec = t.codec;
                state.playback.sample_rate = t.rate;
                state.playback.bits = t.bits;
                state.playback.channels = t.channels;
                state.playback.bitrate = (!new_track && dynamic_bitrate_ > 0) ? dynamic_bitrate_ : t.bitrate;
                if (new_track) {
                    state.playback.live_sample_rate = 0;
                    state.playback.live_channels = 0;
                    dynamic_bitrate_ = 0;
                    dynamic_bitrate_dirty_ = false;
                }
                if (!rg_refreshed || new_track) {
                    refresh_replaygain_and_output(state, now);
                }
                if (new_track && !now_id.empty()) {
                    std::erase_if(state.recent_tracks, [&](const RecentTrack& rt) { return rt.track_id == now_id; });
                    state.recent_tracks.insert(state.recent_tracks.begin(),
                        {now_id, t.title, t.credited_artists(), key, t.album});
                    if (state.recent_tracks.size() > 24) state.recent_tracks.resize(24);
                }
                state.playback.album_key = key;
                state.playback.favorite = preferences::is_favorite(now_id);
                now_track_path_ = t.path;
                now_primary_artist_ = t.artist;
                last_now_id_ = now_id;
                last_now_item_index_ = state.playback.playing_item_index;
                last_now_playlist_id_ = state.playback.playing_playlist_id;
                playback_dirty_ = false;
                if (switched_track || started_after_startup) {
                    const bool synced = sync_coverflow_to_playback(state);
                    if (state.busy || catalog_dirty_ || (!synced && state.albums.empty())) {
                        pending_cf_playback_sync_ = true;
                        pending_cf_sync_browse_rev_ = state.user_browse_revision;
                    } else {
                        pending_cf_playback_sync_ = false;
                    }
                }
                state.user_lyric_offset = preferences::lyric_offset(now_id);
                if (lyric_identity_changed) {
                    ++state.lyrics_revision;
                    state.lyrics.clear();
                    state.lyrics_raw.clear();
                    state.lyrics_source.clear();
                    state.lyrics_synced = true;
                    state.lyrics_searching = false;
                    state.lyrics_scroll = 0.f;
                    lyric_manual_ = false;
                    lyric_from_eslyric_ = false;
                    lyric_local_pending_ = true;
                    online_lyric_manual_notice_ = false;
                    lyric_search_remaining_ = 0.0;
                    lyric_online_fallback_delay_ = 0.0;
                    cancel_online_lyrics();
                    eslyric_.track(now_id, t.title, t.artist, t.path);
                    request_lyrics(t, now);
                }
                if (new_track) {
                    ++waveform_gen_;
                    if (active_waveform_abort_) active_waveform_abort_->set();
                    state.waveform.reset();
                    waveform_requested_id_.clear();
                }
                if (!state.waveform && waveform_requested_id_ != now_id) {
                    request_waveform(t, now, state);
                }
                queue_art_request(key, {now}, 0, true);
                update_fluid_target(state);
                any_visual_update = true;
            } else {
                if (dynamic_bitrate_dirty_) {
                    dynamic_bitrate_dirty_ = false;
                    if (dynamic_bitrate_ > 0 && state.playback.bitrate != dynamic_bitrate_) {
                        state.playback.bitrate = dynamic_bitrate_;
                        any_visual_update = true;
                    }
                }
                if (waveform_just_enabled && !state.waveform) {
                    waveform_requested_id_.clear();
                    request_waveform(describe_handle(now), now, state);
                }
                if (favs_changed) state.playback.favorite = preferences::is_favorite(last_now_id_);
                // Guarantee now-playing dock/lyrics artwork is NEVER dropped
                if (!state.playback.album_key.empty() && !has_art(state.playback.album_key, true)) {
                    queue_art_request(state.playback.album_key, {now}, 0, true);
                }
            }
        } else if (!last_now_id_.empty()) {
            now_handle_.release();
            now_track_path_.clear();
            now_primary_artist_.clear();
            dynamic_stream_title_.clear();
            dynamic_stream_artist_.clear();
            dynamic_stream_album_.clear();
            last_now_id_.clear();
            last_now_item_index_ = SIZE_MAX;
            last_now_playlist_id_.clear();
            new_track_event_ = false;
            pending_cf_playback_sync_ = false;
            waveform_requested_id_.clear();
            ++waveform_gen_;
            if (active_waveform_abort_) active_waveform_abort_->set();
            state.waveform.reset();
            state.playback.track_id.clear();
            state.playback.album_key.clear();
            state.playback.title.clear();
            state.playback.artist.clear();
            state.playback.album_title.clear();
            state.playback.spec.clear();
            state.playback.codec.clear();
            state.playback.sample_rate = 0;
            state.playback.bits = 0;
            state.playback.channels = 0;
            state.playback.bitrate = 0;
            state.playback.live_sample_rate = 0;
            state.playback.live_channels = 0;
            state.playback.has_replaygain = false;
            state.playback.replaygain_db = 0.f;
            state.playback.favorite = false;
            ++state.lyrics_revision;
            state.lyrics.clear();
            state.lyrics_raw.clear();
            state.lyrics_source.clear();
            state.lyrics_searching = false;
            lyric_local_pending_ = false;
            online_lyric_manual_notice_ = false;
            lyric_online_fallback_delay_ = 0.0;
            cancel_online_lyrics();
            eslyric_.track({}, {}, {}, {});
            any_visual_update = true;
        }

        state.eslyric_available = eslyric_.connected();
        if (!lyric_local_pending_ || lyric_manual_) {
            if (auto lyric = eslyric_.take(); lyric && lyric->track_id == state.playback.track_id &&
                (lyric->manual || lyric_manual_ || state.lyrics_raw.empty() || lyric_from_eslyric_)) {
                bool synced = true;
                auto lines = parse_lrc(lyric->text, &synced);
                if (!lines.empty()) {
                    const auto source = lyric->source.empty() ? L"ESLyric" : L"ESLyric / " + lyric->source;
                    const bool text_changed = state.lyrics_raw != lyric->text;
                    if (text_changed) {
                        ++state.lyrics_revision;
                        state.lyrics = std::move(lines);
                        state.lyrics_raw = std::move(lyric->text);
                        state.lyrics_synced = synced;
                        state.lyrics_scroll = 0.f;
                        state.last_lyric_index = -1;
                    }
                    if (text_changed || !lyric->local || state.lyrics_source.empty() || !lyric_from_eslyric_) state.lyrics_source = source;
                    lyric_from_eslyric_ = true;
                    lyric_local_pending_ = false;
                    lyric_online_fallback_delay_ = 0.0;
                    cancel_online_lyrics();
                    state.lyrics_searching = false;
                    lyric_search_remaining_ = 0.0;
                    any_visual_update = true;
                }
            }
        }
        if (lyric_online_fallback_delay_ > 0.0 && !state.playback.track_id.empty()) {
            lyric_online_fallback_delay_ -= dt;
            if (lyric_online_fallback_delay_ <= 0.0) {
                lyric_online_fallback_delay_ = 0.0;
                if (state.lyrics.empty() || lyric_manual_) {
                    if (request_online_lyrics(state)) {
                        state.lyrics_searching = true;
                        lyric_search_remaining_ = std::max(lyric_search_remaining_, 14.0);
                        any_visual_update = true;
                    }
                }
            }
        }
        if (state.lyrics_searching && (lyric_search_remaining_ -= dt) <= 0.0) {
            state.lyrics_searching = false;
            any_visual_update = true;
        }
        sync_queue(state);
        request_visible_art(state);
        const bool actively_playing = pc->is_playing() && !pc->is_paused();
        const bool paused_hold = pc->is_playing() && pc->is_paused();
        bool audio_active = actively_playing;
        if (!audio_active && !paused_hold) {
            audio_active = state.audio.rms_left > 0.0005f || state.audio.rms_right > 0.0005f ||
                           state.audio.peak_left > 0.0005f || state.audio.peak_right > 0.0005f;
            if (!audio_active) {
                for (size_t i = 0; i < AudioVisualState::band_count; ++i) {
                    if (state.audio.spectrum[i] > 0.0005f || state.audio.spectrum_peaks[i] > 0.0005f) {
                        audio_active = true;
                        break;
                    }
                }
            }
        }
        audio_sample_elapsed_ += dt;
        bool audio_updated = false;
        if (audio_active && audio_sample_elapsed_ >= 0.015) {
            const double elapsed = audio_sample_elapsed_;
            audio_sample_elapsed_ = 0.0;
            audio_updated = update_audio_visuals(state, actively_playing, elapsed);
        } else if (!audio_active) {
            audio_sample_elapsed_ = 0.0;
        }
        if (any_visual_update || audio_updated) {
            if (HWND w = window_.load(std::memory_order_acquire)) InvalidateRect(w, nullptr, FALSE);
        }
    }

    void execute(Command command, size_t index, float value, State& state, HWND parent, POINT screen_anchor) override {
        if (!ensure_core_services()) return;
        auto pc = pc_;
        auto pm = pm_;
        auto pm5 = pm5_;

        switch (command) {
        case Command::open_native_menu:
            run_native_mainmenu(parent, screen_anchor, is_english_ui(state));
            break;
        case Command::amber_preferences:
            if (auto uic = ui_control::tryGet(); uic.is_valid()) {
                uic->show_preferences(kAmberPreferencesGuid);
            }
            break;
        case Command::amber_order_cycle: {
            const size_t count = pm->playback_order_get_count();
            if (count == 0) break;
            const size_t active = pm->playback_order_get_active();
            size_t next = 0;
            if (active == 0 && count > 1) next = 1;
            else if (active == 1 && count > 2) next = 2;
            else if (active == 2 && count > 4) next = 4;
            else if (active == 2 && count > 3) next = 3;
            else next = 0;
            pm->playback_order_set_active(next);
            state.playback.order_index = static_cast<unsigned>(next);
            state.playback.order_name = next < count ? wide_from_utf8(pm->playback_order_get_name(next)) : L"Default";
            state.playback.repeat = next == 1 ? RepeatMode::all : (next == 2 ? RepeatMode::one : RepeatMode::off);
            state.playback.shuffle = (next >= 3 && next <= 6);
            break;
        }
        case Command::amber_order: {
            if (!parent || !IsWindow(parent)) break;
            HMENU menu = CreatePopupMenu();
            if (!menu) break;
            const size_t active = pm->playback_order_get_active();
            const size_t count = pm->playback_order_get_count();
            for (size_t i = 0; i < count; ++i) {
                std::wstring name = menu_label(wide_from_utf8(pm->playback_order_get_name(i)));
                AppendMenuW(menu, MF_STRING | (i == active ? MF_CHECKED : 0),
                            static_cast<UINT_PTR>(i + 1), name.c_str());
            }
            std::weak_ptr<int> alive = lifetime_;
            HWND fg = GetAncestor(parent, GA_ROOT);
            SetForegroundWindow(fg ? fg : parent);
            const int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN |
                                                (state.amber_dashboard ? TPM_BOTTOMALIGN : TPM_TOPALIGN),
                                                screen_anchor.x, screen_anchor.y, parent, nullptr);
            DestroyMenu(menu);
            if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
            if (alive.expired()) return;
            if (choice > 0 && static_cast<size_t>(choice) <= count) {
                const size_t next = static_cast<size_t>(choice - 1);
                pm->playback_order_set_active(next);
                state.playback.order_index = static_cast<unsigned>(next);
                state.playback.order_name = next < count ? wide_from_utf8(pm->playback_order_get_name(next)) : L"Default";
                state.playback.repeat = next == 1 ? RepeatMode::all : (next == 2 ? RepeatMode::one : RepeatMode::off);
                state.playback.shuffle = (next >= 3 && next <= 6);
            }
            break;
        }
        case Command::amber_output: {
            if (!parent || !IsWindow(parent)) break;
            auto manager = output_manager_v2::tryGet();
            if (!manager.is_valid()) break;
            struct DeviceChoice { std::wstring name; GUID output{}; GUID device{}; };
            std::vector<DeviceChoice> devices;
            manager->listDevices([&](const char* name, const GUID& output, const GUID& device) {
                devices.push_back({wide_from_utf8(name ? name : ""), output, device});
            });
            HMENU menu = CreatePopupMenu();
            if (!menu) break;
            const auto current = manager->getCoreConfig();
            for (size_t i = 0; i < devices.size(); ++i) {
                const bool selected = IsEqualGUID(current.m_output, devices[i].output) &&
                                      IsEqualGUID(current.m_device, devices[i].device);
                AppendMenuW(menu, MF_STRING | (selected ? MF_CHECKED : 0),
                            static_cast<UINT_PTR>(i + 1), menu_label(devices[i].name).c_str());
            }
            if (devices.empty()) {
                AppendMenuW(menu, MF_STRING | MF_GRAYED, 1, ui_text(state, L"无可用输出设备", L"No output devices"));
            }
            std::weak_ptr<int> alive = lifetime_;
            HWND fg = GetAncestor(parent, GA_ROOT);
            SetForegroundWindow(fg ? fg : parent);
            const int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                                screen_anchor.x, screen_anchor.y, parent, nullptr);
            DestroyMenu(menu);
            if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
            if (alive.expired()) return;
            if (choice > 0 && static_cast<size_t>(choice) <= devices.size()) {
                try {
                    manager->setCoreConfigDevice(devices[choice - 1].output, devices[choice - 1].device);
                    cached_output_guid_ = devices[choice - 1].output;
                    cached_device_guid_ = devices[choice - 1].device;
                    cached_output_device_name_ = devices[choice - 1].name;
                    cached_output_valid_ = true;
                    state.playback.output_device = devices[choice - 1].name;
                    playback_dirty_ = true;
                } catch (...) {
                    state.show_notice(ui_text(state, L"无法切换音频输出设备", L"Unable to switch output"), 2.2);
                }
            }
            break;
        }
        case Command::lyrics_context:
            lyric_menu::show(*this, parent, screen_anchor, state, lifetime_);
            break;
        case Command::lyrics_search: {
            if (state.playback.track_id.empty()) break;
            state.eslyric_available = eslyric_.connect(window_.load(std::memory_order_acquire));
            if (!state.eslyric_available) {
                lyric_manual_ = true;
                lyric_local_pending_ = false;
                lyric_online_fallback_delay_ = 0.0;
                ++lyric_gen_;
                if (request_online_lyrics(state)) {
                    online_lyric_manual_notice_ = true;
                    state.lyrics_searching = true;
                    lyric_search_remaining_ = 16.0;
                    state.show_notice(ui_text(state, L"正在在线搜索歌词", L"Searching lyrics online"), 2.2);
                } else {
                    state.show_notice(ui_text(state, L"当前曲目缺少标题信息", L"Track has no title"), 2.2);
                }
                break;
            }
            const auto& eslyric_artist = !now_primary_artist_.empty() ? now_primary_artist_ : state.playback.artist;
            eslyric_.track(state.playback.track_id, state.playback.title, eslyric_artist, now_track_path_);
            const bool previous = lyric_manual_;
            const bool local_pending = lyric_local_pending_;
            lyric_manual_ = true;
            lyric_local_pending_ = false;
            online_lyric_manual_notice_ = false;
            lyric_online_fallback_delay_ = 0.0;
            eslyric_.set_manual(true);
            ++lyric_gen_;
            if (!open_eslyric_search()) {
                // Fallback: trigger ESLyric COM request (with cleaned metadata) + built-in online fallback
                const std::wstring clean_t = clean_lyric_title(state.playback.title);
                const std::wstring prim_a = primary_lyric_artist(eslyric_artist);
                if (eslyric_.request(clean_t, prim_a)) {
                    state.lyrics_searching = true;
                    lyric_search_remaining_ = 20.0;
                    lyric_online_fallback_delay_ = 1.8;
                } else if (request_online_lyrics(state)) {
                    online_lyric_manual_notice_ = true;
                    state.lyrics_searching = true;
                    lyric_search_remaining_ = 16.0;
                    state.show_notice(ui_text(state, L"正在在线搜索歌词", L"Searching lyrics online"), 2.2);
                } else {
                    lyric_manual_ = previous;
                    eslyric_.set_manual(previous);
                    if (local_pending && now_handle_.is_valid()) {
                        lyric_local_pending_ = true;
                        request_lyrics(describe_handle(now_handle_), now_handle_);
                    }
                    state.show_notice(ui_text(state, L"搜索歌词暂不可用", L"Lyrics search unavailable"), 3.0);
                }
            }
            break;
        }
        case Command::lyrics_reload:
            if (now_handle_.is_valid()) {
                state.eslyric_available = eslyric_.connect(window_.load(std::memory_order_acquire));
                const auto& eslyric_artist = !now_primary_artist_.empty() ? now_primary_artist_ : state.playback.artist;
                if (state.eslyric_available && !state.playback.track_id.empty()) {
                    eslyric_.track(state.playback.track_id, state.playback.title, eslyric_artist, now_track_path_);
                }
                lyric_manual_ = true;
                lyric_local_pending_ = false;
                online_lyric_manual_notice_ = false;
                lyric_online_fallback_delay_ = 0.0;
                eslyric_.set_manual(state.eslyric_available);
                ++lyric_gen_;
                if (state.eslyric_available) {
                    const std::wstring clean_t = clean_lyric_title(state.playback.title);
                    const std::wstring prim_a = primary_lyric_artist(eslyric_artist);
                    if (eslyric_.request(clean_t, prim_a)) {
                        state.lyrics_searching = true;
                        lyric_search_remaining_ = 20.0;
                        lyric_online_fallback_delay_ = 1.8;
                    } else if (request_online_lyrics(state)) {
                        online_lyric_manual_notice_ = true;
                        state.lyrics_searching = true;
                        lyric_search_remaining_ = 16.0;
                        state.show_notice(ui_text(state, L"正在重新获取歌词", L"Reloading lyrics"), 2.2);
                    }
                } else if (request_online_lyrics(state)) {
                    online_lyric_manual_notice_ = true;
                    state.lyrics_searching = true;
                    lyric_search_remaining_ = 16.0;
                    state.show_notice(ui_text(state, L"正在重新获取歌词", L"Reloading lyrics"), 2.2);
                } else {
                    lyric_manual_ = false;
                    lyric_local_pending_ = true;
                    request_lyrics(describe_handle(now_handle_), now_handle_);
                }
            }
            break;
        case Command::lyrics_save_local:
            if (!state.playback.track_id.empty() && !state.lyrics_raw.empty()) {
                const bool is_subsong = now_handle_.is_valid() && now_handle_->get_subsong_index() != 0;
                const bool ok = preferences::save_lyric_text(state.playback.track_id, state.lyrics_raw,
                    is_subsong ? std::filesystem::path{} : std::filesystem::path(now_track_path_));
                state.show_notice(ok ? ui_text(state, L"已保存歌词到本地", L"Lyrics saved locally") : ui_text(state, L"保存歌词失败", L"Failed to save lyrics"), 2.0);
            }
            break;
        case Command::select_playlist:
        case Command::play_playlist:
            if (index < pm->get_playlist_count()) {
                const std::string target_id = guid_to_string(pm5->playlist_get_guid(index));
                const bool need_refresh = target_id != state.active_playlist_id ||
                    state.catalog_playlist_id != target_id || state.busy || catalog_dirty_;
                activate_playlist(state, index);
                preferences::save_browse(state);
                if (need_refresh) refresh(state);
                if (command == Command::play_playlist && pm->playlist_get_item_count(index) > 0) {
                    pm->set_playing_playlist(index);
                    pm->playlist_execute_default_action(index, 0);
                }
            }
            break;
        case Command::reorder_playlist: {
            size_t count = pm->get_playlist_count();
            size_t from = index;
            size_t to = static_cast<size_t>(std::lround(value));
            if (from < count && to < count && from != to) {
                std::vector<t_size> order(count);
                for (size_t i = 0; i < count; ++i) order[i] = i;
                t_size moved = order[from];
                order.erase(order.begin() + static_cast<ptrdiff_t>(from));
                order.insert(order.begin() + static_cast<ptrdiff_t>(to), moved);
                if (pm->reorder(order.data(), count)) {
                    size_t resolved = pfc::infinite_size;
                    if (!state.active_playlist_id.empty()) {
                        resolved = pm5->find_playlist_by_guid(string_to_guid(state.active_playlist_id));
                    }
                    if (resolved >= count) resolved = pm->get_active_playlist();
                    if (resolved < count) {
                        active_pl_index_ = resolved;
                        state.playlist_index = resolved;
                        state.active_playlist_id = guid_to_string(pm5->playlist_get_guid(resolved));
                    }
                    cached_playing_pl_ = SIZE_MAX;
                    cached_playing_pl_guid_.clear();
                    playlists_dirty_ = true;
                    update_playlists(state);
                }
            }
            break;
        }
        case Command::lyrics_import_lrc: {
            const std::string target_track_id = state.playback.track_id;
            if (target_track_id.empty()) break;
            std::vector<wchar_t> file_buf(4096, L'\0');
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = parent;
            ofn.lpstrFilter = is_english_ui(state)
                ? L"Lyric Files (*.lrc;*.txt)\0*.lrc;*.txt\0All Files (*.*)\0*.*\0"
                : L"歌词文件 (*.lrc;*.txt)\0*.lrc;*.txt\0所有文件 (*.*)\0*.*\0";
            ofn.lpstrFile = file_buf.data();
            ofn.nMaxFile = static_cast<DWORD>(file_buf.size());
            ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
            std::weak_ptr<int> alive = lifetime_;
            if (GetOpenFileNameW(&ofn)) {
                if (alive.expired()) return;
                import_lrc_for_track(std::filesystem::path(file_buf.data()), target_track_id, state);
            }
            break;
        }
        case Command::commit_rename_playlist: {
            size_t idx = state.rename_playlist_id.empty() ? state.rename_playlist_index :
                pm5->find_playlist_by_guid(string_to_guid(state.rename_playlist_id));
            std::wstring name = state.rename_playlist_text;
            while (!name.empty() && std::iswspace(name.front())) name.erase(name.begin());
            while (!name.empty() && std::iswspace(name.back())) name.pop_back();
            state.renaming_playlist = false;
            state.rename_playlist_text.clear();
            state.rename_playlist_id.clear();
            if (!name.empty() && idx < pm->get_playlist_count()) {
                std::string u8 = utf8_from_wide(name);
                const bool renamed = pm->playlist_rename(idx, u8.c_str(), u8.size());
                playlists_dirty_ = true;
                refresh(state);
                state.show_notice(renamed ? ui_text(state, L"已重命名列表", L"Playlist renamed") : ui_text(state, L"无法重命名此列表", L"Unable to rename playlist"));
            }
            break;
        }
        case Command::delete_playlist:
            if (pm->get_playlist_count() > 1 && index < pm->get_playlist_count()) {
                const bool removing_active = guid_to_string(pm5->playlist_get_guid(index)) == state.active_playlist_id;
                if (!pm->remove_playlist_switch(index)) {
                    state.show_notice(ui_text(state, L"无法删除此列表", L"Unable to delete playlist"));
                    break;
                }
                if (removing_active) {
                    size_t next_idx = pm->get_active_playlist();
                    if (next_idx < pm->get_playlist_count()) {
                        activate_playlist(state, next_idx);
                    }
                    state.favorites_view = false;
                    state.depth = Depth::albums;
                }
                playlists_dirty_ = true;
                catalog_dirty_ = true;
                refresh(state);
                state.show_notice(ui_text(state, L"已删除播放列表", L"Playlist deleted"));
            }
            break;
        case Command::playlist_context: {
            if (!parent || !IsWindow(parent)) break;
            const bool target = index < state.playlists.size();
            const std::string target_id = target ? state.playlists[index].id : std::string{};
            const GUID target_guid = string_to_guid(target_id);
            index = target ? pm5->find_playlist_by_guid(target_guid) : pfc::infinite_size;
            if (target && index >= pm->get_playlist_count()) break;
            const auto locks = target ? pm->playlist_lock_get_filter_mask(index) : 0;
            HMENU menu = create_playlist_menu({target, target && pm->playlist_get_item_count(index) > 0,
                !(locks & playlist_lock::filter_rename), !(locks & playlist_lock::filter_add),
                pm->get_playlist_count() > 1 && !(locks & playlist_lock::filter_remove_playlist),
                is_english_ui(state)});
            if (!menu) break;
            std::weak_ptr<int> alive = lifetime_;
            HWND fg = GetAncestor(parent, GA_ROOT);
            SetForegroundWindow(fg ? fg : parent);
            int choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                          screen_anchor.x, screen_anchor.y, parent, nullptr);
            DestroyMenu(menu);
            if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
            if (alive.expired()) return;
            if (choice == 6) {
                state.renaming_playlist = false;
                state.creating_playlist = true;
                state.create_playlist_text.clear();
                break;
            }
            if (choice == 5) {
                execute(Command::refresh_artwork, 0, 0.f, state, parent, screen_anchor);
                break;
            }
            index = target ? pm5->find_playlist_by_guid(target_guid) : pfc::infinite_size;
            if (!choice || index >= pm->get_playlist_count()) break;
            if (choice == 1) {
                execute(Command::play_playlist, index, 0.f, state, parent, screen_anchor);
            } else if (choice == 2) {
                update_playlists(state);
                state.renaming_playlist = true;
                state.creating_playlist = false;
                state.rename_playlist_index = index;
                state.rename_playlist_id = target_id;
                pfc::string8 name;
                pm->playlist_get_name(index, name);
                state.rename_playlist_text = wide_from_utf8(name.c_str());
            } else if (choice == 3) {
                activate_playlist(state, index);
                refresh(state);
                execute(Command::browse_add_files, 0, 0.f, state, parent, screen_anchor);
            } else if (choice == 4) {
                execute(Command::delete_playlist, index, 0.f, state, parent, screen_anchor);
            }
            break;
        }
        case Command::refresh_artwork: {
            force_art_refresh_keys_.clear();
            missing_art_.clear();
            for (const auto& album : state.albums) force_art_refresh_keys_.insert(album.key);
            for (const auto& playlist : state.playlists)
                force_art_refresh_keys_.insert(playlist.mosaic_keys.begin(), playlist.mosaic_keys.end());
            for (const auto& item : g_shared_art.entries) force_art_refresh_keys_.insert(item.first);
            lightbox_gallery_key_.clear();
            lightbox_gallery_.clear();
            ++lightbox_gen_;
            artwork_refresh_pending_ = true;
            playlist_scan_signature_.clear();
            catalog_dirty_ = true;
            playlists_dirty_ = true;
            {
                std::lock_guard lock(g_active_hosts_mutex);
                for (auto* peer : g_active_hosts) {
                    if (peer && peer != this) {
                        peer->missing_art_.clear();
                        peer->force_art_refresh_keys_.insert(force_art_refresh_keys_.begin(), force_art_refresh_keys_.end());
                        peer->lightbox_gallery_key_.clear();
                        peer->lightbox_gallery_.clear();
                        ++peer->lightbox_gen_;
                        peer->artwork_refresh_pending_ = true;
                        peer->catalog_dirty_ = true;
                        peer->playlists_dirty_ = true;
                        peer->post_notify();
                    }
                }
            }
            state.show_notice(ui_text(state, L"正在刷新封面", L"Refreshing artwork"));
            post_notify();
            break;
        }
        case Command::toggle_favorites_view:
            sync_favorites_list(state, false);
            break;
        case Command::fav_track_play: {
            if (favorite_handles_.empty() && preferences::has_any_favorites()) {
                sync_favorites_list(state, true);
            }
            if (index < favorite_handles_.size()) {
                const size_t fav_pl = find_or_create_favorites_playlist(true);
                const std::string target_id = index < state.favorite_list.size() ? state.favorite_list[index].track.id : std::string{};
                if (!target_id.empty() && target_id == state.playback.track_id && pc->is_playing()) {
                    pc->play_or_pause();
                    break;
                }
                if (fav_pl != pfc::infinite_size && fav_pl < pm->get_playlist_count()) {
                    size_t target_item = pfc::infinite_size;
                    const size_t n = pm->playlist_get_item_count(fav_pl);
                    for (size_t i = 0; i < n; ++i) {
                        auto h = pm->playlist_get_item_handle(fav_pl, i);
                        if (h.is_valid() && (h == favorite_handles_[index] ||
                            (!target_id.empty() && media_id(h->get_path(), h->get_subsong_index()) == target_id))) {
                            target_item = i;
                            break;
                        }
                    }
                    if (target_item == pfc::infinite_size && favorite_handles_[index].is_valid()) {
                        metadb_handle_list one;
                        one.add_item(favorite_handles_[index]);
                        if (pm->playlist_add_items(fav_pl, one, pfc::bit_array_false())) {
                            target_item = pm->playlist_get_item_count(fav_pl) - 1;
                            playlists_dirty_ = true;
                        }
                    }
                    if (target_item != pfc::infinite_size) {
                        pm->set_playing_playlist(fav_pl);
                        pm->playlist_execute_default_action(fav_pl, target_item);
                        break;
                    }
                }
            }
            const auto& favs = collect_favorite_tracks(state);
            if (index < favs.size() && favs[index].album_index < state.albums.size()) {
                play_album_track(state.albums[favs[index].album_index], favs[index].track_index);
            }
            break;
        }
        case Command::fav_track_unfav: {
            if (index < state.favorite_list.size()) {
                const std::string id = state.favorite_list[index].track.id;
                preferences::set_favorite(id, false);
                fav_rev_ = preferences::favorites_revision();
                state.favorites.erase(id);
                for (auto& a : state.albums) {
                    for (auto& t : a.tracks) {
                        if (t.id == id) t.favorite = false;
                    }
                }
                if (state.playback.track_id == id) state.playback.favorite = false;
                state.invalidate_favorites();
                sync_favorites_list(state, true, {}, id, false);
            }
            break;
        }
        case Command::commit_new_playlist: {
            std::wstring name = state.create_playlist_text;
            while (!name.empty() && std::iswspace(name.front())) name.erase(name.begin());
            while (!name.empty() && std::iswspace(name.back())) name.pop_back();
            if (name.empty()) name = std::wstring(ui_text(state, L"新建播放列表 ", L"New Playlist ")) + std::to_wstring(pm->get_playlist_count() + 1);
            std::string u8 = utf8_from_wide(name);
            size_t created = pm->create_playlist(u8.c_str(), u8.size(), pfc::infinite_size);
            state.creating_playlist = false;
            state.create_playlist_text.clear();
            if (created < pm->get_playlist_count()) {
                activate_playlist(state, created);
                playlists_dirty_ = true;
                refresh(state);
            }
            break;
        }
        case Command::play_pause: {
            if (!pc->is_playing()) {
                const size_t pl_count = pm->get_playlist_count();
                const size_t playing_pl = pm->get_playing_playlist();
                const bool playing_pl_empty = playing_pl >= pl_count || pm->playlist_get_item_count(playing_pl) == 0;
                if (playing_pl_empty && active_pl_index_ < pl_count && pm->playlist_get_item_count(active_pl_index_) > 0) {
                    pm->set_playing_playlist(active_pl_index_);
                }
            }
            pc->play_or_pause();
            break;
        }
        case Command::stop_playback:
            pc->stop();
            break;
        case Command::prev_track: {
            const size_t order = pm->playback_order_get_active();
            if (is_random_playback_order(order)) {
                metadb_handle_ptr now;
                if (play_history_.current.empty() && pc->get_now_playing(now)) {
                    play_history_.on_track_started(current_playing_history_item(now));
                }
                PlayHistoryItem target{};
                size_t target_pl = SIZE_MAX, target_idx = SIZE_MAX;
                if (play_history_.step_back_if(target, [&](const PlayHistoryItem& cand) {
                        return resolve_history_location(cand, target_pl, target_idx);
                    })) {
                    pm->set_playing_playlist(target_pl);
                    pm->playlist_execute_default_action(target_pl, target_idx);
                } else if (pc->is_playing()) {
                    if (pc->playback_can_seek()) {
                        pc->playback_seek(0.0);
                        state.playback.elapsed = 0.0;
                        if (state.playback.paused) paused_pos_ = 0.0;
                    }
                } else {
                    pc->previous();
                }
            } else {
                play_history_.clear_forward();
                pc->previous();
            }
            break;
        }
        case Command::next_track: {
            const size_t order = pm->playback_order_get_active();
            if (is_random_playback_order(order)) {
                metadb_handle_ptr now;
                if (play_history_.current.empty() && pc->get_now_playing(now)) {
                    play_history_.on_track_started(current_playing_history_item(now));
                }
                PlayHistoryItem target{};
                size_t target_pl = SIZE_MAX, target_idx = SIZE_MAX;
                if (play_history_.step_forward_if(target, [&](const PlayHistoryItem& cand) {
                        return resolve_history_location(cand, target_pl, target_idx);
                    })) {
                    pm->set_playing_playlist(target_pl);
                    pm->playlist_execute_default_action(target_pl, target_idx);
                } else {
                    pc->next();
                }
            } else {
                play_history_.clear_forward();
                pc->next();
            }
            break;
        }
        case Command::random_track:
            pc->start(playback_control::track_command_rand);
            break;
        case Command::seek_ratio:
            if (pc->playback_can_seek() && pc->playback_get_length() > 0.0) {
                const double target_pos = std::clamp(double(value), 0.0, 1.0) * pc->playback_get_length();
                pc->playback_seek(target_pos);
                state.playback.elapsed = target_pos;
                if (state.playback.paused) paused_pos_ = target_pos;
            }
            break;
        case Command::lyric_seek:
            if (state.lyrics_synced && index < state.lyrics.size() && state.lyrics[index].time >= 0.0 && pc->playback_can_seek()) {
                const double target_pos = std::max(0.0, state.lyrics[index].time + state.user_lyric_offset);
                pc->playback_seek(target_pos);
                state.playback.elapsed = target_pos;
                if (state.playback.paused) paused_pos_ = target_pos;
            }
            break;
        case Command::set_volume:
            if (!pc3_.is_valid() || !pc3_->custom_volume_is_active()) {
                pc->set_volume(volume_to_db(value));
                state.playback.volume_db = pc->get_volume();
                state.playback.volume = db_to_volume(state.playback.volume_db);
                state.playback.muted = pc->is_muted();
            }
            break;
        case Command::toggle_mute:
            pc->volume_mute_toggle();
            state.playback.muted = pc->is_muted();
            state.playback.volume_db = pc->get_volume();
            if (!state.playback.muted) state.playback.volume = db_to_volume(state.playback.volume_db);
            break;
        case Command::toggle_shuffle: {
            const size_t count = pm->playback_order_get_count();
            if (count == 0) break;
            const auto ord = pm->playback_order_get_active();
            size_t next = 0;
            if (ord >= 3 && ord <= 6) next = 0;
            else if (count > 4) next = 4;
            else if (count > 3) next = 3;
            pm->playback_order_set_active(next);
            state.playback.order_index = static_cast<unsigned>(next);
            state.playback.order_name = next < count ? wide_from_utf8(pm->playback_order_get_name(next)) : L"Default";
            state.playback.repeat = next == 1 ? RepeatMode::all : (next == 2 ? RepeatMode::one : RepeatMode::off);
            state.playback.shuffle = (next >= 3 && next <= 6);
            break;
        }
        case Command::cycle_repeat: {
            size_t next = (state.playback.repeat == RepeatMode::off) ? 1 : (state.playback.repeat == RepeatMode::all ? 2 : 0);
            if (next < pm->playback_order_get_count()) pm->playback_order_set_active(next);
            break;
        }
        case Command::set_playback_order:
            if (index < pm->playback_order_get_count()) pm->playback_order_set_active(index);
            break;
        case Command::toggle_stop_after:
            pc->toggle_stop_after_current();
            break;
        case Command::toggle_cursor_follows: {
            const bool next = !state.playback.cursor_follows;
            try {
                config_object::g_set_data_bool(standard_config_objects::bool_cursor_follows_playback, next);
                state.playback.cursor_follows = next;
            } catch (...) {
            }
            break;
        }
        case Command::toggle_playback_follows: {
            const bool next = !state.playback.playback_follows;
            try {
                config_object::g_set_data_bool(standard_config_objects::bool_playback_follows_cursor, next);
                state.playback.playback_follows = next;
            } catch (...) {
            }
            break;
        }
        case Command::grid_quick_play:
            if (index < state.albums.size()) {
                if (album_matches_playback(state, state.albums[index])) pc->play_or_pause();
                else play_album_track(state.albums[index], 0);
            }
            break;
        case Command::detail_play:
        case Command::turntable_toggle:
            if (const auto* alb = state.detail_album()) {
                if (album_matches_playback(state, *alb)) pc->play_or_pause();
                else play_album_track(*alb, 0);
            }
            break;
        case Command::detail_shuffle:
            if (const auto* alb = state.detail_album(); alb && !alb->tracks.empty()) {
                if (pm->playback_order_get_count() > 4) pm->playback_order_set_active(4);
                const uint64_t seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                    (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
                std::mt19937_64 rng(seed);
                size_t ti = static_cast<size_t>(rng() % alb->tracks.size());
                play_album_track(*alb, ti);
            }
            break;
        case Command::track_play:
        case Command::track_play_pause: {
            const Track* trk = resolve_track_row(state, index);
            if (!trk || !owns_catalog(state)) break;
            const auto item = playlist_queue_item(*trk);
            if (!item) break;
            size_t playing_pl = 0, playing_item = 0;
            metadb_handle_ptr playing;
            if (pc->is_playing() && pm->get_playing_item_location(&playing_pl, &playing_item) &&
                playing_pl == item->m_playlist && playing_item == item->m_item &&
                pc->get_now_playing(playing) && playing == item->m_handle) {
                if (command == Command::track_play_pause) pc->toggle_pause();
                else if (pc->is_paused()) pc->pause(false);
            } else {
                pm->set_playing_playlist(item->m_playlist);
                pm->playlist_execute_default_action(item->m_playlist, item->m_item);
            }
            break;
        }
        case Command::track_properties:
        case Command::track_copy: {
            auto items = track_handles(state, state.track_action_rows(index));
            if (!items.get_count()) break;
            if (command == Command::track_properties) {
                try {
                    standard_commands::context_file_properties(items);
                } catch (...) {
                }
            } else {
                bool copied = false;
                try {
                    if (auto ole = ole_interaction::tryGet(); ole.is_valid()) {
                        const auto data = ole->create_dataobject(items);
                        copied = data.is_valid() && SUCCEEDED(OleSetClipboard(data.get_ptr()));
                    }
                } catch (...) {
                    copied = false;
                }
                state.show_notice(copied ? ui_text(state, L"已复制", L"Copied") : ui_text(state, L"复制失败", L"Copy failed"));
            }
            break;
        }
        case Command::detail_enqueue: {
            const Album* alb = state.detail_album();
            if (!alb && state.depth == Depth::albums && index < state.albums.size()) {
                alb = &state.albums[index];
            }
            if (alb) enqueue_album(*alb, state);
            break;
        }
        case Command::track_enqueue:
            if (state.favorites_view) {
                if (index < favorite_handles_.size() && favorite_handles_[index].is_valid()) {
                    insert_queue_items(state, {{favorite_handles_[index], SIZE_MAX, SIZE_MAX}}, value > 0.f);
                } else {
                    const auto& favs = collect_favorite_tracks(state);
                    if (index < favs.size() && favs[index].album_index < state.albums.size() && owns_catalog(state)) {
                        const auto& album = state.albums[favs[index].album_index];
                        if (auto entry = playlist_queue_item(album.tracks[favs[index].track_index]))
                            insert_queue_items(state, {*entry}, value > 0.f);
                    }
                }
            } else if (owns_catalog(state)) {
                const auto rows = state.track_action_rows(index);
                std::vector<t_playback_queue_item> items;
                items.reserve(rows.size());
                for (auto row : rows) {
                    const Track* trk = resolve_track_row(state, row);
                    if (!trk) return;
                    const auto item = playlist_queue_item(*trk);
                    if (!item) return;
                    items.push_back(*item);
                }
                insert_queue_items(state, items, value > 0.f);
            }
            break;
        case Command::toggle_fav_now:
            if (!state.playback.track_id.empty()) {
                bool next = !preferences::is_favorite(state.playback.track_id);
                preferences::set_favorite(state.playback.track_id, next);
                fav_rev_ = preferences::favorites_revision();
                state.invalidate_favorites();
                state.playback.favorite = next;
                if (next) state.favorites.insert(state.playback.track_id);
                else state.favorites.erase(state.playback.track_id);
                for (auto& alb : state.albums) {
                    for (auto& t : alb.tracks) {
                        if (t.id == state.playback.track_id) t.favorite = next;
                    }
                }
                metadb_handle_ptr h = now_handle_;
                if (!h.is_valid()) pc->get_now_playing(h);
                sync_favorites_list(state, true, h, state.playback.track_id, next);
            }
            break;
        case Command::track_fav:
            if (const Track* trk = resolve_track_row(state, index)) {
                const std::string id = trk->id;
                bool next = !preferences::is_favorite(id);
                preferences::set_favorite(id, next);
                fav_rev_ = preferences::favorites_revision();
                if (next) state.favorites.insert(id);
                else state.favorites.erase(id);
                for (auto& a : state.albums) {
                    for (auto& t : a.tracks) {
                        if (t.id == id) t.favorite = next;
                    }
                }
                state.invalidate_favorites();
                if (state.playback.track_id == id) state.playback.favorite = next;
                metadb_handle_ptr h;
                if (auto it = handles_.find(id); it != handles_.end()) h = it->second;
                sync_favorites_list(state, true, h, id, next);
            }
            break;
        case Command::queue_play: {
            const auto row = locate_queue_entry(state, index);
            if (!row) break;
            if (*row > 0) {
                auto order = queue_entries_;
                std::rotate(order.begin(), order.begin() + *row, order.begin() + *row + 1);
                if (!commit_queue(state, std::move(order), 0)) break;
            }
            pc->next();
            sync_queue(state);
            break;
        }
        case Command::browse_add_folder: {
            std::vector<std::filesystem::path> chosen;
            Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) && dlg) {
                DWORD opts = 0;
                if (SUCCEEDED(dlg->GetOptions(&opts))) {
                    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_ALLOWMULTISELECT | FOS_NOCHANGEDIR);
                }
                dlg->SetTitle(is_english_ui(state) ? L"Select Music Folder" : L"选择音乐文件夹");
                std::weak_ptr<int> alive = lifetime_;
                if (SUCCEEDED(dlg->Show(parent))) {
                    if (alive.expired()) return;
                    Microsoft::WRL::ComPtr<IShellItemArray> items;
                    if (SUCCEEDED(dlg->GetResults(&items)) && items) {
                        DWORD count = 0;
                        items->GetCount(&count);
                        for (DWORD i = 0; i < count; ++i) {
                            Microsoft::WRL::ComPtr<IShellItem> item;
                            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                                PWSTR path_str = nullptr;
                                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path_str)) && path_str) {
                                    chosen.emplace_back(path_str);
                                    CoTaskMemFree(path_str);
                                }
                            }
                        }
                    }
                }
            }
            if (!chosen.empty()) {
                import_paths(chosen, state, parent);
            }
            break;
        }
        case Command::browse_add_files: {
            std::vector<wchar_t> file_buf(131072, L'\0');
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = parent;
            ofn.lpstrFilter = is_english_ui(state)
                ? L"Audio Files (*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.ape;*.wv)\0*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.ape;*.wv\0All Files (*.*)\0*.*\0"
                : L"音频文件 (*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.ape;*.wv)\0*.flac;*.mp3;*.wav;*.m4a;*.ogg;*.ape;*.wv\0所有文件 (*.*)\0*.*\0";
            ofn.lpstrFile = file_buf.data();
            ofn.nMaxFile = static_cast<DWORD>(file_buf.size());
            ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
            std::weak_ptr<int> alive = lifetime_;
            if (GetOpenFileNameW(&ofn)) {
                if (alive.expired()) return;
                std::vector<std::filesystem::path> chosen;
                const wchar_t* p = file_buf.data();
                std::wstring dir = p;
                p += dir.size() + 1;
                if (*p == L'\0') {
                    chosen.push_back(std::filesystem::path(dir));
                } else {
                    while (*p != L'\0') {
                        std::wstring fn = p;
                        chosen.push_back(std::filesystem::path(dir) / fn);
                        p += fn.size() + 1;
                    }
                }
                if (!chosen.empty()) {
                    import_paths(chosen, state, parent);
                }
            }
            break;
        }
        case Command::locate_playing_playlist: {
            size_t playing_pl = pfc::infinite_size, playing_item = 0;
            if (!pm->get_playing_item_location(&playing_pl, &playing_item)) {
                playing_pl = pm->get_playing_playlist();
            }
            if (playing_pl < pm->get_playlist_count()) {
                state.favorites_view = false;
                const bool changed = guid_to_string(pm5->playlist_get_guid(playing_pl)) != state.active_playlist_id;
                if (changed) activate_playlist(state, playing_pl, true);
                else {
                    state.playlist_index = playing_pl;
                    update_playlists(state);
                }
                pending_locate_ = state.active_playlist_id;
                pending_locate_mode_ = PlaybackLocate::sync_all;
                if (!state.busy && !catalog_dirty_ && finish_locate(state)) {
                    pending_locate_.clear();
                } else if (changed || !state.busy) {
                    refresh(state);
                }
            } else {
                state.show_notice(ui_text(state, L"未在播放", L"Not Playing"), 2.0);
            }
            break;
        }
        case Command::dock_cover:
        case Command::locate_playing_track:
        case Command::locate_now_playing:
        case Command::dock_meta: {
            cancel_pending_navigation();
            if (!pc->is_playing() && !pc->is_paused()) {
                state.show_notice(ui_text(state, L"未在播放", L"Not Playing"), 2.0);
                break;
            }
            size_t playing_pl = 0, playing_item = 0;
            if (pm->get_playing_item_location(&playing_pl, &playing_item) && playing_pl < pm->get_playlist_count()) {
                const bool changed = guid_to_string(pm5->playlist_get_guid(playing_pl)) != state.active_playlist_id;
                if (changed) activate_playlist(state, playing_pl, true);
                pending_locate_ = state.active_playlist_id;
                pending_locate_mode_ = command == Command::locate_now_playing
                    ? (changed && state.depth == Depth::tracks ? PlaybackLocate::select_track : PlaybackLocate::sync_all) :
                    command == Command::dock_cover ? PlaybackLocate::preserve_view :
                    command == Command::locate_playing_track && !changed ? PlaybackLocate::reveal_track : PlaybackLocate::select_track;
                if (!state.busy && !catalog_dirty_ && finish_locate(state)) {
                    pending_locate_.clear();
                } else if (changed || !state.busy) {
                    refresh(state);
                }
            } else {
                metadb_handle_ptr now;
                if (!state.busy && !catalog_dirty_ && owns_catalog(state) && pc->get_now_playing(now)) {
                    const std::string now_id = media_id(now->get_path(), now->get_subsong_index());
                    const auto mode = command == Command::locate_now_playing ? PlaybackLocate::sync_all :
                        command == Command::dock_cover ? PlaybackLocate::preserve_view :
                        command == Command::locate_playing_track ? PlaybackLocate::reveal_track : PlaybackLocate::select_track;
                    auto try_album = [&](size_t ai) -> bool {
                        if (ai >= state.albums.size()) return false;
                        const auto match = state.albums[ai].match_playback_track(now_id);
                        if (match.first_row == SIZE_MAX) return false;
                        locate_playing_album(state, ai, panel_client_bounds(parent), match.first_row, mode);
                        update_fluid_target(state);
                        return true;
                    };
                    bool located = false;
                    if (const size_t exact_ai = find_playing_album_index(state); exact_ai < state.albums.size()) {
                        located = try_album(exact_ai);
                    }
                    if (!located) located = try_album(state.detail_album_index);
                    for (size_t ai = 0; !located && ai < state.albums.size(); ++ai) {
                        if (ai != state.detail_album_index) located = try_album(ai);
                    }
                    if (located) break;
                }
                state.show_notice(ui_text(state, L"无法定位当前曲目", L"Track not in playlist"), 2.0);
            }
            break;
        }
        case Command::lyric_offset_earlier: {
            const double step = (value > 0.01f && value < 10.f) ? static_cast<double>(value) : 0.5;
            state.user_lyric_offset = std::max(-600.0, state.user_lyric_offset - step);
            preferences::set_lyric_offset(state.playback.track_id, state.user_lyric_offset);
            wchar_t msg[48]{};
            if (std::abs(state.user_lyric_offset) < 0.05) {
                state.user_lyric_offset = 0.0;
                preferences::set_lyric_offset(state.playback.track_id, 0.0);
                state.show_notice(ui_text(state, L"歌词时序已恢复", L"Lyrics offset reset"), 2.0);
            } else {
                swprintf(msg, 48, is_english_ui(state) ? L"Lyrics offset %+.1fs" : L"歌词偏移 %+.1fs", state.user_lyric_offset);
                state.show_notice(msg, 2.0);
            }
            break;
        }
        case Command::lyric_offset_later: {
            const double step = (value > 0.01f && value < 10.f) ? static_cast<double>(value) : 0.5;
            state.user_lyric_offset = std::min(600.0, state.user_lyric_offset + step);
            preferences::set_lyric_offset(state.playback.track_id, state.user_lyric_offset);
            wchar_t msg[48]{};
            if (std::abs(state.user_lyric_offset) < 0.05) {
                state.user_lyric_offset = 0.0;
                preferences::set_lyric_offset(state.playback.track_id, 0.0);
                state.show_notice(ui_text(state, L"歌词时序已恢复", L"Lyrics offset reset"), 2.0);
            } else {
                swprintf(msg, 48, is_english_ui(state) ? L"Lyrics offset %+.1fs" : L"歌词偏移 %+.1fs", state.user_lyric_offset);
                state.show_notice(msg, 2.0);
            }
            break;
        }
        case Command::lyric_offset_reset:
            state.user_lyric_offset = 0.0;
            preferences::set_lyric_offset(state.playback.track_id, 0.0);
            state.show_notice(ui_text(state, L"歌词时序已恢复", L"Lyrics offset reset"), 2.0);
            break;
        case Command::queue_move_up:
        case Command::queue_move_down: {
            const auto row = locate_queue_entry(state, index);
            if (!row) break;
            const bool up = command == Command::queue_move_up;
            if (up ? *row == 0 : *row + 1 >= queue_entries_.size()) break;
            const size_t adjacent = up ? *row - 1 : *row + 1;
            auto order = queue_entries_;
            std::swap(order[*row], order[adjacent]);
            if (commit_queue(state, std::move(order), std::min(*row, adjacent))) sync_queue(state);
            break;
        }
        case Command::queue_reorder: {
            const auto row = locate_queue_entry(state, index);
            if (!row || queue_entries_.empty()) break;
            const size_t dst = std::min<size_t>(static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                                                queue_entries_.size() - 1);
            if (dst == *row) break;
            auto order = queue_entries_;
            auto moved = std::move(order[*row]);
            order.erase(order.begin() + static_cast<ptrdiff_t>(*row));
            order.insert(order.begin() + static_cast<ptrdiff_t>(dst), std::move(moved));
            if (commit_queue(state, std::move(order), std::min(*row, dst))) sync_queue(state);
            break;
        }
        case Command::track_drop_to_playlist: {
            if (!owns_catalog(state) || index >= state.playlists.size()) break;
            const size_t src_row = static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value))));
            auto items = track_handles(state, state.track_action_rows(src_row));
            if (!items.get_count()) break;
            size_t target_pl = pfc::infinite_size;
            const std::string& target_id = state.playlists[index].id;
            for (size_t i = 0; i < pm->get_playlist_count(); ++i) {
                if (guid_to_string(pm5->playlist_get_guid(i)) == target_id) {
                    target_pl = i;
                    break;
                }
            }
            if (target_pl < pm->get_playlist_count()) {
                if (pm->playlist_lock_get_filter_mask(target_pl) & playlist_lock::filter_add) {
                    state.show_notice(ui_text(state, L"该播放列表已锁定", L"Target playlist is locked"));
                    break;
                }
                pm->playlist_undo_backup(target_pl);
                if (pm->playlist_add_items(target_pl, items, pfc::bit_array_false())) {
                    playlists_dirty_ = true;
                    state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + state.playlists[index].name);
                } else {
                    state.show_notice(ui_text(state, L"无法添加到该播放列表", L"Unable to add to playlist"));
                }
            }
            break;
        }
        case Command::track_reorder: {
            if (!owns_catalog(state) || active_pl_index_ >= pm->get_playlist_count()) break;
            if (pm->playlist_lock_get_filter_mask(active_pl_index_) & playlist_lock::filter_reorder) {
                state.show_notice(ui_text(state, L"当前播放列表已锁定", L"Playlist is locked"));
                break;
            }
            const size_t pl_count = pm->playlist_get_item_count(active_pl_index_);
            if (state.is_list_view()) {
                const auto& flat = flat_playlist_tracks(state);
                if (index >= flat.size() || flat.size() < 2) break;
                const size_t dst_row = std::min<size_t>(
                    static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                    flat.size() - 1);
                if (dst_row == index) break;
                std::vector<t_size> desired_sources;
                std::vector<t_size> slots;
                desired_sources.reserve(flat.size());
                slots.reserve(flat.size());
                bool valid_slots = true;
                for (const auto& ref : flat) {
                    if (ref.source_index >= pl_count) { valid_slots = false; break; }
                    desired_sources.push_back(ref.source_index);
                    slots.push_back(ref.source_index);
                }
                if (!valid_slots) break;
                std::sort(slots.begin(), slots.end());
                if (std::adjacent_find(slots.begin(), slots.end()) != slots.end()) break;
                const t_size moved = desired_sources[index];
                desired_sources.erase(desired_sources.begin() + static_cast<ptrdiff_t>(index));
                desired_sources.insert(desired_sources.begin() + static_cast<ptrdiff_t>(dst_row), moved);
                std::vector<t_size> order(pl_count);
                for (size_t i = 0; i < pl_count; ++i) order[i] = i;
                for (size_t i = 0; i < slots.size(); ++i) order[slots[i]] = desired_sources[i];
                pm->playlist_undo_backup(active_pl_index_);
                bool moved_ok = false;
                {
                    struct ScopedFlag { bool& f; ~ScopedFlag() { f = false; } } guard{internal_reorder_guard_};
                    internal_reorder_guard_ = true;
                    moved_ok = pm->playlist_reorder_items(active_pl_index_, order.data(), order.size());
                }
                if (moved_ok) {
                    state.active_sort_mode = -1;
                    state.focus_track(static_cast<int>(dst_row));
                    catalog_dirty_ = true;
                    playback_dirty_ = true;
                    refresh(state);
                }
                break;
            }
            const auto* album = state.detail_album();
            if (!album || index >= album->tracks.size()) break;
            const size_t dst_row = std::min<size_t>(
                static_cast<size_t>(std::max(0, static_cast<int>(std::lround(value)))),
                album->tracks.size() - 1);
            if (dst_row == index) break;
            std::vector<t_size> desired_sources;
            std::vector<t_size> slots;
            desired_sources.reserve(album->tracks.size());
            slots.reserve(album->tracks.size());
            bool valid_slots = true;
            for (const auto& t : album->tracks) {
                if (t.source_index >= pl_count) { valid_slots = false; break; }
                desired_sources.push_back(t.source_index);
                slots.push_back(t.source_index);
            }
            if (!valid_slots || desired_sources.size() < 2) break;
            std::sort(slots.begin(), slots.end());
            if (std::adjacent_find(slots.begin(), slots.end()) != slots.end()) break;
            const t_size moved = desired_sources[index];
            desired_sources.erase(desired_sources.begin() + static_cast<ptrdiff_t>(index));
            desired_sources.insert(desired_sources.begin() + static_cast<ptrdiff_t>(dst_row), moved);
            std::vector<t_size> order(pl_count);
            for (size_t i = 0; i < pl_count; ++i) order[i] = i;
            for (size_t i = 0; i < slots.size(); ++i) {
                order[slots[i]] = desired_sources[i];
            }
            pm->playlist_undo_backup(active_pl_index_);
            const std::wstring reordered_album_key = album->key;
            bool moved_ok = false;
            {
                struct ScopedFlag { bool& f; ~ScopedFlag() { f = false; } } guard{internal_reorder_guard_};
                internal_reorder_guard_ = true;
                moved_ok = pm->playlist_reorder_items(active_pl_index_, order.data(), order.size());
            }
            if (moved_ok) {
                manual_track_order_albums_.insert(reordered_album_key);
                state.focus_track(static_cast<int>(dst_row));
                catalog_dirty_ = true;
                playback_dirty_ = true;
                refresh(state);
            }
            break;
        }
        case Command::cycle_replaygain: {
            if (auto rg_mgr = replaygain_manager::tryGet(); rg_mgr.is_valid()) {
                auto cfg = rg_mgr->get_core_settings();
                if (cfg.m_processing_mode != t_replaygain_config::processing_mode_none) {
                    last_rg_processing_mode_ = cfg.m_processing_mode;
                }
                const unsigned cur = cfg.m_processing_mode == t_replaygain_config::processing_mode_none
                    ? 0u : static_cast<unsigned>(cfg.m_source_mode);
                const unsigned next = (cur + 1u) % 4u;
                if (next == 0u) {
                    cfg.m_source_mode = t_replaygain_config::source_mode_none;
                    cfg.m_processing_mode = t_replaygain_config::processing_mode_none;
                } else {
                    cfg.m_source_mode = static_cast<t_replaygain_config::t_source_mode>(next);
                    if (cfg.m_processing_mode == t_replaygain_config::processing_mode_none) {
                        cfg.m_processing_mode = last_rg_processing_mode_;
                    }
                }
                rg_mgr->set_core_settings(cfg);
                refresh_replaygain_and_output(state, now_handle_);
                const bool en = is_english_ui(state);
                const wchar_t* labels[] = {
                    ui_text(en, L"ReplayGain 已关闭", L"ReplayGain Off"),
                    ui_text(en, L"ReplayGain 按曲目", L"ReplayGain Track"),
                    ui_text(en, L"ReplayGain 按专辑", L"ReplayGain Album"),
                    ui_text(en, L"ReplayGain 按顺序", L"ReplayGain By Order"),
                };
                state.show_notice(labels[next], 1.6);
            }
            break;
        }
        case Command::queue_remove:
            if (const auto row = locate_queue_entry(state, index)) {
                pm->queue_remove_mask(pfc::bit_array_one(*row));
                sync_queue(state);
            }
            break;
        case Command::queue_clear:
            pm->queue_flush();
            sync_queue(state);
            break;
        case Command::queue_context: {
            const auto row = locate_queue_entry(state, index);
            if (!row) break;
            std::weak_ptr<int> alive = lifetime_;
            const auto choice = queue_menu::show(parent, screen_anchor, *row, queue_entries_.size(), is_english_ui(state));
            if (alive.expired()) return;
            if (choice != Command::none) execute(choice, index, 0.f, state, parent, screen_anchor);
            break;
        }
        case Command::undo_removal:
            if (!state.can_undo_removal() || state.removal_revision != playlist_edit_revision_ || !owns_catalog(state)) break;
            if (pm->playlist_is_undo_available(active_pl_index_)) {
                if (pm->playlist_undo_restore(active_pl_index_)) {
                    playlists_dirty_ = true;
                    catalog_dirty_ = true;
                    playback_dirty_ = true;
                    refresh(state);
                    state.show_notice(ui_text(state, L"已撤销列表更改", L"Undid playlist change"));
                }
            }
            break;
        case Command::undo_playlist:
            if (owns_browsed_playlist(state) && pm->playlist_is_undo_available(active_pl_index_)) {
                if (pm->playlist_undo_restore(active_pl_index_)) {
                    state.active_sort_mode = -1;
                    manual_track_order_albums_.clear();
                    playlists_dirty_ = true;
                    catalog_dirty_ = true;
                    playback_dirty_ = true;
                    refresh(state);
                    state.show_notice(ui_text(state, L"已撤销列表更改", L"Undid playlist change"));
                }
            }
            break;
        case Command::redo_playlist:
            if (owns_browsed_playlist(state) && pm->playlist_is_redo_available(active_pl_index_)) {
                if (pm->playlist_redo_restore(active_pl_index_)) {
                    state.active_sort_mode = -1;
                    manual_track_order_albums_.clear();
                    playlists_dirty_ = true;
                    catalog_dirty_ = true;
                    playback_dirty_ = true;
                    refresh(state);
                    state.show_notice(ui_text(state, L"已重做列表更改", L"Redid playlist change"));
                }
            }
            break;
        case Command::delete_track:
            if (state.is_list_view()) remove_flat_tracks_from_playlist(state, index);
            else remove_from_playlist(state, state.detail_album_index, index);
            break;
        case Command::track_context:
        case Command::fav_track_context: {
            const bool from_fav = command == Command::fav_track_context;
            const bool from_list = !from_fav && state.is_list_view();
            std::string track_id;
            metadb_handle_list list;
            std::vector<size_t> rows, positions;
            std::wstring album_key;
            if (from_fav) {
                if (index >= state.favorite_list.size() || index >= favorite_handles_.size() || !favorite_handles_[index].is_valid()) break;
                track_id = state.favorite_list[index].track.id;
                list.add_item(favorite_handles_[index]);
            } else if (from_list) {
                const Track* trk = playlist_track_at(state, index);
                if (!owns_catalog(state) || !trk) break;
                track_id = trk->id;
                rows = state.track_action_rows(index);
                list = track_handles(state, rows);
                if (list.get_count() != rows.size()) break;
                for (size_t row : rows) {
                    const Track* rt = playlist_track_at(state, row);
                    if (!rt) return;
                    positions.push_back(rt->source_index);
                }
            } else {
                const auto* album = state.detail_album();
                if (!owns_catalog(state) || !album || index >= album->tracks.size()) break;
                album_key = album->key;
                track_id = album->tracks[index].id;
                rows = state.track_action_rows(index);
                list = track_handles(state, rows);
                if (list.get_count() != rows.size()) break;
                for (size_t row : rows) positions.push_back(album->tracks[row].source_index);
            }
            const auto revision = playlist_edit_revision_;
            std::weak_ptr<int> alive = lifetime_;
            const auto choice = run_media_menu(command, list, preferences::is_favorite(track_id), state, parent, screen_anchor, value != 0.f);
            if (alive.expired() || !choice) break;
            if (from_fav) {
                if (index >= state.favorite_list.size() || state.favorite_list[index].track.id != track_id) break;
            } else if (from_list) {
                if (revision != playlist_edit_revision_ || !owns_catalog(state) || !state.is_list_view() ||
                    state.track_action_rows(index) != rows) break;
                for (size_t i = 0; i < rows.size(); ++i) {
                    const Track* trk = playlist_track_at(state, rows[i]);
                    if (!trk || trk->source_index != positions[i] ||
                        trk->id != media_id(list[i]->get_path(), list[i]->get_subsong_index())) return;
                }
            } else {
                const auto* album = state.detail_album();
                if (revision != playlist_edit_revision_ || !owns_catalog(state) || !album || album->key != album_key ||
                    state.track_action_rows(index) != rows) break;
                for (size_t i = 0; i < rows.size(); ++i) {
                    if (rows[i] >= album->tracks.size()) return;
                    const auto& track = album->tracks[rows[i]];
                    if (track.source_index != positions[i] || track.id != media_id(list[i]->get_path(), list[i]->get_subsong_index())) return;
                }
            }
            if (choice == media_menu::play)
                execute(from_fav ? Command::fav_track_play : Command::track_play, index, 0.f, state, parent, screen_anchor);
            else if (choice == media_menu::favorite)
                execute(from_fav ? Command::fav_track_unfav : Command::track_fav, index, 0.f, state, parent, screen_anchor);
            else if (choice == media_menu::enqueue || choice == media_menu::play_next) {
                const bool next = choice == media_menu::play_next;
                if (from_fav) {
                    insert_queue_items(state, {{list[0], SIZE_MAX, SIZE_MAX}}, next);
                } else execute(Command::track_enqueue, index, next ? 1.f : 0.f, state, parent, screen_anchor);
            } else if (choice == media_menu::remove && !from_fav)
                execute(Command::delete_track, index, 0.f, state, parent, screen_anchor);
            break;
        }
        case Command::delete_album:
            remove_from_playlist(state, index, std::nullopt);
            break;
        case Command::album_context: {
            if (index >= state.albums.size()) break;
            const auto revision = playlist_edit_revision_;
            const auto key = state.albums[index].key;
            metadb_handle_list list;
            for (const auto& track : state.albums[index].tracks) {
                if (auto it = handles_.find(track.id); it != handles_.end() && it->second.is_valid()) list.add_item(it->second);
            }
            if (!owns_catalog(state) || list.get_count() != state.albums[index].tracks.size()) break;
            std::weak_ptr<int> alive = lifetime_;
            const auto choice = run_media_menu(command, list, false, state, parent, screen_anchor, value != 0.f);
            if (alive.expired() || !choice || revision != playlist_edit_revision_ || !owns_catalog(state) ||
                index >= state.albums.size() || state.albums[index].key != key) break;
            const auto& album = state.albums[index];
            if (choice == media_menu::play) play_album_track(album, 0);
            else if (choice == media_menu::enqueue || choice == media_menu::play_next)
                enqueue_album(album, state, choice == media_menu::play_next);
            else if (choice == media_menu::shuffle && !album.tracks.empty()) {
                if (pm->playback_order_get_count() > 4) pm->playback_order_set_active(4);
                const uint64_t seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                    (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
                std::mt19937_64 rng(seed);
                play_album_track(album, static_cast<size_t>(rng() % album.tracks.size()));
            } else if (choice == media_menu::remove) {
                execute(Command::delete_album, index, 0.f, state, parent, screen_anchor);
            }
            break;
        }
        case Command::sort_playlist: {
            if (index > static_cast<size_t>(SortMode::shuffle)) break;
            const auto mode = static_cast<SortMode>(index);
            const SortDirection dir = (value < -0.5f) ? SortDirection::descending
                : (value > 0.5f) ? SortDirection::ascending
                : default_sort_direction(mode);
            const uint64_t seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
            if (active_pl_index_ < pm->get_playlist_count()) {
                const size_t pl_count = pm->playlist_get_item_count(active_pl_index_);
                std::vector<Album> sorted;
                const bool used_cached_catalog = !state.albums.empty() && owns_catalog(state);
                if (used_cached_catalog) {
                    sorted = state.albums;
                } else if (pl_count > 0) {
                    metadb_handle_list items;
                    pm->playlist_get_all_items(active_pl_index_, items);
                    std::vector<Track> tracks;
                    tracks.reserve(items.get_count());
                    for (size_t i = 0; i < items.get_count(); ++i) {
                        if (!items[i].is_valid()) continue;
                        tracks.push_back(describe_handle(items[i], i));
                    }
                    sorted = group_albums(std::move(tracks));
                }
                if (!sorted.empty()) {
                    sort_albums(sorted, mode, dir, seed);
                    std::vector<t_size> order;
                    order.reserve(pl_count);
                    std::vector<uint8_t> seen(pl_count, 0);
                    for (const auto& alb : sorted) {
                        for (const auto& trk : alb.tracks) {
                            if (trk.source_index < pl_count && !seen[trk.source_index]) {
                                seen[trk.source_index] = 1;
                                order.push_back(trk.source_index);
                            }
                        }
                    }
                    bool reordered = false;
                    if (order.size() == pl_count && pl_count > 0) {
                        if (pm->playlist_lock_get_filter_mask(active_pl_index_) & playlist_lock::filter_reorder) {
                            state.active_sort_mode = -1;
                            state.show_notice(ui_text(state, L"当前播放列表已锁定", L"Playlist is locked"));
                            break;
                        }
                        pm->playlist_undo_backup(active_pl_index_);
                        {
                            struct ScopedFlag { bool& f; ~ScopedFlag() { f = false; } } guard{internal_reorder_guard_};
                            internal_reorder_guard_ = true;
                            reordered = pm->playlist_reorder_items(active_pl_index_, order.data(), order.size());
                        }
                    }
                    if (pl_count > 0 && !reordered) {
                        state.active_sort_mode = -1;
                        state.show_notice(ui_text(state, L"当前播放列表无法排序", L"Unable to sort playlist"));
                        break;
                    }
                    manual_track_order_albums_.clear();
                    clear_sort_on_albums_ = false;
                    const std::wstring prev_detail_key = state.detail_album_key;
                    state.focus_track(-1);
                    if (reordered) {
                        size_t seq = 0;
                        for (auto& alb : sorted) {
                            for (auto& trk : alb.tracks) trk.source_index = seq++;
                        }
                        if (used_cached_catalog) {
                            ++generation_;
                            prune_stale_art_jobs(++art_generation_);
                            catalog_edit_revision_ = playlist_edit_revision_;
                            catalog_dirty_ = false;
                        } else {
                            catalog_dirty_ = true;
                        }
                        playback_dirty_ = true;
                    }
                    state.albums = std::move(sorted);
                    if (state.depth == Depth::tracks && !prev_detail_key.empty()) {
                        const auto it = std::find_if(state.albums.begin(), state.albums.end(),
                            [&](const Album& a) { return a.key == prev_detail_key; });
                        if (it != state.albums.end()) {
                            state.detail_album_index = static_cast<size_t>(it - state.albums.begin());
                            state.detail_album_key = it->key;
                        } else if (!state.albums.empty()) {
                            state.detail_album_index = 0;
                            state.detail_album_key = state.albums.front().key;
                        }
                    } else if (!state.albums.empty()) {
                        state.detail_album_index = 0;
                        state.detail_album_key = state.albums.front().key;
                    }
                    state.albums_changed();
                    state.grid_scroll = 0.f;
                    state.cf.target = 0.0;
                    state.cf.pos = 0.0;
                    state.cf.vel = 0.0;
                    if (catalog_dirty_) refresh(state);
                    update_fluid_target(state);
                }
            }
            break;
        }
        case Command::reorder_album: {
            if (!owns_catalog(state) || state.albums.size() < 2) break;
            if (active_pl_index_ >= pm->get_playlist_count()) break;
            const size_t from = index;
            const int to_raw = static_cast<int>(std::lround(value));
            if (from >= state.albums.size() || to_raw < 0) break;
            const size_t to = std::min(static_cast<size_t>(to_raw), state.albums.size() - 1);
            if (from == to) break;
            if (pm->playlist_lock_get_filter_mask(active_pl_index_) & playlist_lock::filter_reorder) {
                state.show_notice(ui_text(state, L"当前播放列表已锁定", L"Playlist is locked"));
                break;
            }
            const size_t pl_count = pm->playlist_get_item_count(active_pl_index_);
            std::vector<Album> reordered = state.albums;
            Album moved = std::move(reordered[from]);
            reordered.erase(reordered.begin() + static_cast<std::ptrdiff_t>(from));
            reordered.insert(reordered.begin() + static_cast<std::ptrdiff_t>(to), std::move(moved));
            std::vector<t_size> order;
            order.reserve(pl_count);
            std::vector<uint8_t> seen(pl_count, 0);
            for (const auto& alb : reordered) {
                for (const auto& trk : alb.tracks) {
                    if (trk.source_index < pl_count && !seen[trk.source_index]) {
                        seen[trk.source_index] = 1;
                        order.push_back(trk.source_index);
                    }
                }
            }
            // Append any ungrouped/orphan playlist slots so playlist_reorder_items never silently drops a drag
            for (size_t i = 0; i < pl_count; ++i) {
                if (!seen[i]) {
                    seen[i] = 1;
                    order.push_back(i);
                }
            }
            if (order.size() != pl_count || pl_count == 0) {
                catalog_dirty_ = true;
                refresh(state);
                break;
            }
            pm->playlist_undo_backup(active_pl_index_);
            bool ok = false;
            {
                struct ScopedFlag { bool& f; ~ScopedFlag() { f = false; } } guard{internal_reorder_guard_};
                internal_reorder_guard_ = true;
                ok = pm->playlist_reorder_items(active_pl_index_, order.data(), order.size());
            }
            if (!ok) {
                state.show_notice(ui_text(state, L"当前播放列表无法排序", L"Unable to sort playlist"));
                break;
            }
            size_t seq = 0;
            for (auto& alb : reordered) {
                for (auto& trk : alb.tracks) trk.source_index = seq++;
            }
            ++generation_;
            prune_stale_art_jobs(++art_generation_);
            catalog_edit_revision_ = playlist_edit_revision_;
            catalog_dirty_ = false;
            playback_dirty_ = true;
            state.active_sort_mode = -1;
            clear_sort_on_albums_ = true;
            const std::wstring prev_detail_key = state.detail_album_key;
            state.albums = std::move(reordered);
            if (!prev_detail_key.empty()) {
                const auto it = std::find_if(state.albums.begin(), state.albums.end(),
                    [&](const Album& a) { return a.key == prev_detail_key; });
                if (it != state.albums.end()) {
                    state.detail_album_index = static_cast<size_t>(it - state.albums.begin());
                }
            }
            state.cf.pos = state.cf.target = static_cast<double>(to);
            state.cf.vel = 0.0;
            state.albums_changed();
            state.show_notice(ui_text(state, L"已调整专辑顺序", L"Album order updated"), 1.4);
            update_fluid_target(state);
            break;
        }
        case Command::sort_tracks: {
            if (index >= kTrackSortCount || active_pl_index_ >= pm->get_playlist_count()) break;
            const size_t pl_count = pm->playlist_get_item_count(active_pl_index_);
            if (pl_count < 2) break;
            if (pm->playlist_lock_get_filter_mask(active_pl_index_) & playlist_lock::filter_reorder) {
                state.active_sort_mode = -1;
                state.show_notice(ui_text(state, L"当前播放列表已锁定", L"Playlist is locked"));
                break;
            }
            const bool desc = (index != 4) && (value < -0.5f);
            auto make_sort_key = [](std::wstring_view s) {
                if (s.empty() || s.size() > INT_MAX) return std::string{};
                constexpr DWORD kFlags = LCMAP_SORTKEY | NORM_IGNORECASE | SORT_DIGITSASNUMBERS;
                const int bytes = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kFlags, s.data(), static_cast<int>(s.size()),
                    nullptr, 0, nullptr, nullptr, 0);
                if (bytes <= 0) return std::string{};
                std::string out(static_cast<size_t>(bytes), '\0');
                if (LCMapStringEx(LOCALE_NAME_USER_DEFAULT, kFlags, s.data(), static_cast<int>(s.size()),
                        reinterpret_cast<LPWSTR>(out.data()), bytes, nullptr, nullptr, 0) != bytes) return std::string{};
                return out;
            };
            auto parse_year_num = [](std::wstring_view raw) -> int {
                int run = 0;
                size_t start = 0;
                for (size_t i = 0; i < raw.size(); ++i) {
                    if (raw[i] >= L'0' && raw[i] <= L'9') {
                        if (run == 0) start = i;
                        if (++run == 4) {
                            return (raw[start] - L'0') * 1000 + (raw[start + 1] - L'0') * 100 +
                                   (raw[start + 2] - L'0') * 10 + (raw[start + 3] - L'0');
                        }
                    } else {
                        run = 0;
                    }
                }
                return 0;
            };
            auto spec_rank = [](const Track& trk) -> uint64_t {
                if (trk.rate == 0) return 0;
                const bool is_dsd = (trk.bits == 1 && trk.rate >= 2822400u);
                if (is_dsd) return 100000000000ull + static_cast<uint64_t>(trk.rate);
                return static_cast<uint64_t>(trk.rate) * static_cast<uint64_t>(std::max(1u, trk.bits));
            };
            struct TrackSortRow {
                t_size source = 0;
                std::string title_key;
                std::string artist_key;
                std::string album_key;
                std::string format_key;
                std::string genre_key;
                std::string composer_key;
                unsigned disc = 1;
                unsigned number = 0;
                double duration = 0.0;
                int year = 0;
                uint64_t spec_score = 0;
                unsigned bitrate = 0;
                uint64_t file_size = 0;
                bool favorite = false;
            };
            auto make_row = [&](t_size src_idx, const Track& trk, const std::wstring& fallback_alb, const std::wstring& fallback_yr) {
                const std::wstring& alb_name = trk.album.empty() ? fallback_alb : trk.album;
                const std::wstring& yr_str = trk.year.empty() ? fallback_yr : trk.year;
                return TrackSortRow{
                    src_idx,
                    make_sort_key(trk.title),
                    make_sort_key(trk.credited_artists()),
                    make_sort_key(alb_name),
                    make_sort_key(!trk.codec.empty() ? trk.codec : trk.spec),
                    make_sort_key(trk.genre),
                    make_sort_key(trk.composer),
                    trk.disc, trk.number, trk.duration,
                    parse_year_num(yr_str),
                    spec_rank(trk),
                    trk.bitrate,
                    trk.file_size,
                    trk.favorite,
                };
            };
            std::vector<TrackSortRow> rows;
            rows.reserve(pl_count);
            if (!state.albums.empty() && owns_catalog(state)) {
                const auto& flat = flat_playlist_tracks(state);
                std::vector<uint8_t> seen(pl_count, 0);
                for (const auto& ref : flat) {
                    if (ref.source_index >= pl_count || seen[ref.source_index]) continue;
                    const auto& alb = state.albums[ref.album_index];
                    const auto& trk = alb.tracks[ref.track_index];
                    seen[ref.source_index] = 1;
                    rows.push_back(make_row(ref.source_index, trk, alb.title, alb.year));
                }
                for (size_t i = 0; i < pl_count; ++i) {
                    if (!seen[i]) rows.push_back(TrackSortRow{i});
                }
            } else {
                metadb_handle_list items;
                pm->playlist_get_all_items(active_pl_index_, items);
                for (size_t i = 0; i < items.get_count(); ++i) {
                    Track trk = items[i].is_valid() ? describe_handle(items[i], i) : Track{};
                    rows.push_back(make_row(i, trk, {}, {}));
                }
            }
            if (rows.size() != pl_count) break;
            if (index == 4) {
                const uint64_t seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) ^
                    (++shuffle_nonce_ * 0x9E3779B97F4A7C15ull);
                std::mt19937_64 rng(seed);
                std::shuffle(rows.begin(), rows.end(), rng);
            } else {
                std::stable_sort(rows.begin(), rows.end(), [&](const TrackSortRow& a, const TrackSortRow& b) {
                    auto cmp_str = [&](const std::string& x, const std::string& y) -> int {
                        if (x.empty() != y.empty()) return x.empty() ? 1 : -1;
                        return x.compare(y);
                    };
                    auto cmp_str_dir = [&](const std::string& x, const std::string& y) -> int {
                        // Missing values always sink to the bottom regardless of sort direction
                        if (x.empty() != y.empty()) return x.empty() ? 1 : -1;
                        const int c = x.compare(y);
                        return desc ? -c : c;
                    };
                    auto cmp_num_dir = [&](auto x, auto y) -> int {
                        if ((x == 0) != (y == 0)) return (x == 0) ? 1 : -1;
                        if (x == y) return 0;
                        const int c = x < y ? -1 : 1;
                        return desc ? -c : c;
                    };
                    switch (index) {
                    case 0:
                        if (int c = cmp_str_dir(a.title_key, b.title_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.artist_key, b.artist_key); c != 0) return c < 0;
                        break;
                    case 1:
                        if (int c = cmp_str_dir(a.artist_key, b.artist_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.album_key, b.album_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 2:
                        if (int c = cmp_str_dir(a.album_key, b.album_key); c != 0) return c < 0;
                        if (a.disc != b.disc) return a.disc < b.disc;
                        if (a.number != b.number) return a.number < b.number;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 3:
                        if (a.duration != b.duration) return desc ? (a.duration > b.duration) : (a.duration < b.duration);
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 5:
                        if (int c = cmp_num_dir(a.year, b.year); c != 0) return c < 0;
                        if (int c = cmp_str(a.album_key, b.album_key); c != 0) return c < 0;
                        break;
                    case 6:
                        if (int c = cmp_str_dir(a.format_key, b.format_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 7:
                        if (int c = cmp_num_dir(a.spec_score, b.spec_score); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 8:
                        if (int c = cmp_num_dir(a.bitrate, b.bitrate); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 9:
                        if (int c = cmp_num_dir(a.file_size, b.file_size); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 10:
                        if (int c = cmp_str_dir(a.genre_key, b.genre_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.artist_key, b.artist_key); c != 0) return c < 0;
                        break;
                    case 11:
                        if (int c = cmp_str_dir(a.composer_key, b.composer_key); c != 0) return c < 0;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    case 12:
                        if (a.disc != b.disc) return desc ? (a.disc > b.disc) : (a.disc < b.disc);
                        if (int c = cmp_num_dir(a.number, b.number); c != 0) return c < 0;
                        if (int c = cmp_str(a.album_key, b.album_key); c != 0) return c < 0;
                        break;
                    case 13:
                        if (a.favorite != b.favorite) return desc ? a.favorite : !a.favorite;
                        if (int c = cmp_str(a.title_key, b.title_key); c != 0) return c < 0;
                        break;
                    }
                    return a.source < b.source;
                });
            }
            std::vector<t_size> order;
            order.reserve(pl_count);
            for (const auto& r : rows) order.push_back(r.source);
            pm->playlist_undo_backup(active_pl_index_);
            bool ok = false;
            {
                struct ScopedFlag { bool& f; ~ScopedFlag() { f = false; } } guard{internal_reorder_guard_};
                internal_reorder_guard_ = true;
                ok = pm->playlist_reorder_items(active_pl_index_, order.data(), order.size());
            }
            if (!ok) {
                state.active_sort_mode = -1;
                state.show_notice(ui_text(state, L"当前播放列表无法排序", L"Unable to sort playlist"));
                break;
            }
            manual_track_order_albums_.clear();
            clear_sort_on_albums_ = false;
            state.focus_track(-1);
            state.list_scroll = 0.f;
            catalog_dirty_ = true;
            playback_dirty_ = true;
            refresh(state);
            break;
        }
        default:
            break;
        }
    }

    void import_paths(const std::vector<std::filesystem::path>& paths, State& state, HWND parent,
                      size_t target_playlist = SIZE_MAX) override {
        if (paths.empty()) return;
        std::vector<std::filesystem::path> lrc_files;
        std::vector<std::string> media_urls;
        for (const auto& p : paths) {
            auto ext = lower_ws(p.extension().wstring());
            if (ext == L".lrc" || ext == L".txt") lrc_files.push_back(p);
            else media_urls.push_back(utf8_from_wide(p.wstring()));
        }
        if (!lrc_files.empty() && !state.playback.track_id.empty()) {
            import_lrc_for_track(lrc_files.front(), state.playback.track_id, state);
        }
        if (media_urls.empty()) return;
        if (!ensure_core_services()) return;
        auto filter = playlist_incoming_item_filter_v2::tryGet();
        if (!filter.is_valid()) return;
        size_t target_pl = (target_playlist != SIZE_MAX && target_playlist < pm_->get_playlist_count())
            ? target_playlist : active_pl_index_;
        if (pm_->get_playlist_count() == 0) {
            target_pl = pm_->create_playlist("Default", pfc::infinite_size, 0);
            if (target_pl != pfc::infinite_size) {
                active_pl_index_ = target_pl;
                playlists_dirty_ = true;
            }
        }
        if (target_pl >= pm_->get_playlist_count()) return;
        if (pm_->playlist_lock_get_filter_mask(target_pl) & playlist_lock::filter_add) {
            state.show_notice(target_pl == active_pl_index_
                ? ui_text(state, L"当前播放列表已锁定", L"Playlist is locked")
                : ui_text(state, L"目标播放列表已锁定", L"Target playlist is locked"));
            return;
        }
        GUID target_guid = pm5_->playlist_get_guid(target_pl);
        pfc::list_t<const char*> urls;
        for (const auto& u : media_urls) urls.add_item(u.c_str());
        std::weak_ptr<int> alive = lifetime_;
        auto notify = fb2k::service_new<ImportNotify>([this, alive, target_guid](metadb_handle_list_cref handles, bool aborted) {
            if (alive.expired()) return;
            WorkerResult r;
            r.kind = WorkerResult::Kind::imported;
            r.target_playlist_guid = target_guid;
            r.aborted = aborted;
            for (size_t i = 0; i < handles.get_count(); ++i) r.imported.push_back(handles[i]);
            deliver(std::move(r));
        });
        filter->process_locations_async(
            urls, playlist_incoming_item_filter_v2::op_flag_delay_ui, nullptr, nullptr, parent, notify);
    }

private:
    void refresh_replaygain_and_output(State& state, const metadb_handle_ptr& now) {
        if (auto rg_mgr = replaygain_manager::tryGet(); rg_mgr.is_valid()) {
            const auto cfg = rg_mgr->get_core_settings();
            state.playback.replaygain_mode = cfg.m_processing_mode == t_replaygain_config::processing_mode_none
                ? 0u : static_cast<unsigned>(cfg.m_source_mode);
        }
        state.playback.has_replaygain = false;
        state.playback.replaygain_db = 0.f;
        if (now.is_valid()) {
            if (auto info_ref = now->get_info_ref(); info_ref.is_valid()) {
                const auto rg = info_ref->info().get_replaygain();
                const bool prefer_album = (state.playback.replaygain_mode == 2u) ||
                    (state.playback.replaygain_mode == 3u && !state.playback.shuffle);
                if (prefer_album) {
                    if (rg.is_album_gain_present()) {
                        state.playback.has_replaygain = true;
                        state.playback.replaygain_db = rg.m_album_gain;
                    } else if (rg.is_track_gain_present()) {
                        state.playback.has_replaygain = true;
                        state.playback.replaygain_db = rg.m_track_gain;
                    }
                } else {
                    if (rg.is_track_gain_present()) {
                        state.playback.has_replaygain = true;
                        state.playback.replaygain_db = rg.m_track_gain;
                    } else if (rg.is_album_gain_present()) {
                        state.playback.has_replaygain = true;
                        state.playback.replaygain_db = rg.m_album_gain;
                    }
                }
            }
        }
        try {
            auto out_mgr = output_manager_v2::get();
            const auto cfg = out_mgr->getCoreConfig();
            if (!cached_output_valid_ || !IsEqualGUID(cached_output_guid_, cfg.m_output) ||
                !IsEqualGUID(cached_device_guid_, cfg.m_device)) {
                cached_output_device_name_.clear();
                out_mgr->listDevices([&](const char* name, const GUID& output, const GUID& device) {
                    if (cached_output_device_name_.empty() &&
                        IsEqualGUID(cfg.m_output, output) && IsEqualGUID(cfg.m_device, device)) {
                        cached_output_device_name_ = wide_from_utf8(name ? name : "");
                    }
                });
                cached_output_guid_ = cfg.m_output;
                cached_device_guid_ = cfg.m_device;
                cached_output_valid_ = true;
            }
            state.playback.output_device = cached_output_device_name_;
        } catch (...) {
            state.playback.output_device.clear();
        }
    }

    void cancel_pending_navigation() override {
        pending_locate_.clear();
        pending_cf_playback_sync_ = false;
        startup_view_pending_ = restore_browse_pending_ = restore_sidebar_pending_ = false;
        initial_cf_centered_ = true;
    }

    bool owns_browsed_playlist(const State& state) const {
        auto pm = playlist_manager_v5::get();
        return active_pl_index_ < pm->get_playlist_count() &&
            guid_to_string(pm->playlist_get_guid(active_pl_index_)) == state.active_playlist_id;
    }

    bool owns_active_playlist(const State& state) const {
        auto pm = playlist_manager_v5::get();
        return active_pl_index_ == pm->get_active_playlist() && owns_browsed_playlist(state);
    }

    bool owns_catalog(const State& state) const {
        return catalog_edit_revision_ == playlist_edit_revision_ &&
            state.catalog_playlist_id == state.active_playlist_id && owns_browsed_playlist(state);
    }

    const Track* resolve_track_row(const State& state, size_t row) const {
        if (state.is_list_view()) return playlist_track_at(state, row);
        const auto* album = state.detail_album();
        return (album && row < album->tracks.size()) ? &album->tracks[row] : nullptr;
    }

    metadb_handle_list track_handles(const State& state, const std::vector<size_t>& rows) const {
        metadb_handle_list items;
        if (!owns_catalog(state)) return items;
        for (size_t row : rows) {
            const Track* trk = resolve_track_row(state, row);
            if (!trk) return {};
            const auto item = playlist_queue_item(*trk);
            if (!item) return {};
            items.add_item(item->m_handle);
        }
        return items;
    }

    void remove_flat_tracks_from_playlist(State& state, size_t flat_row) {
        if (!owns_catalog(state)) return;
        auto pm = playlist_manager::get();
        const size_t playlist = active_pl_index_;
        const auto rows = state.track_action_rows(flat_row);
        if (rows.empty()) return;
        const auto failure = ui_text(state, L"无法从此列表移除曲目", L"Unable to remove track");
        if (pm->playlist_lock_get_filter_mask(playlist) & playlist_lock::filter_remove) {
            state.show_notice(failure);
            return;
        }
        const size_t count = pm->playlist_get_item_count(playlist);
        pfc::bit_array_bittable mask(count);
        for (size_t row : rows) {
            const Track* trk = playlist_track_at(state, row);
            if (!trk || trk->source_index >= count || mask.get(trk->source_index)) {
                refresh(state);
                return;
            }
            metadb_handle_ptr handle;
            if (!pm->playlist_get_item_handle(handle, playlist, trk->source_index) || !handle.is_valid() ||
                media_id(handle->get_path(), handle->get_subsong_index()) != trk->id) {
                refresh(state);
                return;
            }
            mask.set(trk->source_index, true);
        }
        pm->playlist_undo_backup(playlist);
        if (!pm->playlist_remove_items(playlist, mask)) {
            state.show_notice(failure);
            return;
        }
        const int focus = state.focused_track_index;
        const auto before_focus = std::lower_bound(rows.begin(), rows.end(), static_cast<size_t>(std::max(0, focus))) - rows.begin();
        const size_t remaining = flat_playlist_tracks(state).size() > rows.size()
            ? (flat_playlist_tracks(state).size() - rows.size()) : 0u;
        state.focus_track(remaining ? std::min(focus - static_cast<int>(before_focus), static_cast<int>(remaining) - 1) : -1);
        catalog_dirty_ = true;
        playback_dirty_ = true;
        refresh(state);
        state.show_removal_notice(ui_text(state, L"已从列表移除曲目", L"Track removed"), playlist_edit_revision_);
    }

    void remove_from_playlist(State& state, size_t album_index, std::optional<size_t> track_index) {
        if (!owns_catalog(state) || album_index >= state.albums.size()) return;
        auto pm = playlist_manager::get();
        const size_t playlist = active_pl_index_;
        auto& album = state.albums[album_index];
        const auto rows = track_index ? state.track_action_rows(*track_index) : std::vector<size_t>{};
        const size_t selected_count = track_index ? rows.size() : album.tracks.size();
        if (selected_count == 0) return;
        const auto failure = track_index
            ? ui_text(state, L"无法从此列表移除曲目", L"Unable to remove track")
            : ui_text(state, L"无法从此列表移除专辑", L"Unable to remove album");
        if (pm->playlist_lock_get_filter_mask(playlist) & playlist_lock::filter_remove) {
            state.show_notice(failure);
            return;
        }

        // Validate every occurrence against the same live playlist before creating an undo step.
        const size_t count = pm->playlist_get_item_count(playlist);
        pfc::bit_array_bittable mask(count);
        std::vector<size_t> positions;
        positions.reserve(selected_count);
        for (size_t i = 0; i < selected_count; ++i) {
            const auto row = track_index ? rows[i] : i;
            if (row >= album.tracks.size()) return;
            const auto& track = album.tracks[row];
            metadb_handle_ptr handle;
            if (track.source_index >= count || mask.get(track.source_index) ||
                !pm->playlist_get_item_handle(handle, playlist, track.source_index) || !handle.is_valid() ||
                media_id(handle->get_path(), handle->get_subsong_index()) != track.id) {
                refresh(state);
                return;
            }
            mask.set(track.source_index, true);
            positions.push_back(track.source_index);
        }
        pm->playlist_undo_backup(playlist);
        if (!pm->playlist_remove_items(playlist, mask)) {
            state.show_notice(failure);
            return;
        }

        if (positions.size() == album.tracks.size()) {
            state.albums.erase(state.albums.begin() + static_cast<ptrdiff_t>(album_index));
            if (state.detail_album_index == album_index || state.albums.empty()) {
                state.depth = Depth::albums;
                state.detail_scroll = 0.f;
                state.focus_track(-1);
            }
            if (state.detail_album_index > album_index) --state.detail_album_index;
            const size_t last = state.albums.empty() ? 0 : state.albums.size() - 1;
            state.detail_album_index = std::min(state.detail_album_index, last);
            state.detail_album_key = state.albums.empty() ? L"" : state.albums[state.detail_album_index].key;
            if (state.albums.size() < 5) {
                state.cf.pos = std::clamp(state.cf.pos, 0.0, static_cast<double>(last));
                state.cf.target = std::clamp(state.cf.target, 0.0, static_cast<double>(last));
            } else {
                const double nd = static_cast<double>(state.albums.size());
                double t = std::fmod(state.cf.target, nd);
                if (t < 0.0) t += nd;
                state.cf.pos = state.cf.target = t;
            }
            state.cf.vel = 0.0;
        } else {
            const int focus = state.focused_track_index;
            const auto before_focus = std::lower_bound(rows.begin(), rows.end(), static_cast<size_t>(std::max(0, focus))) - rows.begin();
            for (const auto row : rows) album.total_duration -= std::max(0.0, album.tracks[row].duration);
            album.total_duration = std::max(0.0, album.total_duration);
            std::erase_if(album.tracks, [&](const Track& track) { return mask.get(track.source_index); });
            album.invalidate_track_layout();
            state.focus_track(std::min(focus - static_cast<int>(before_focus), static_cast<int>(album.tracks.size()) - 1));
        }
        std::sort(positions.begin(), positions.end());
        for (auto& item : state.albums) {
            for (auto& track : item.tracks) {
                const auto before = std::lower_bound(positions.begin(), positions.end(), track.source_index) - positions.begin();
                track.source_index -= static_cast<size_t>(before);
            }
        }
        catalog_edit_revision_ = playlist_edit_revision_;
        state.albums_changed();
        playback_dirty_ = true;
        update_fluid_target(state);
        refresh(state);
        state.show_removal_notice(track_index
            ? ui_text(state, L"已从列表移除曲目", L"Track removed")
            : ui_text(state, L"已从列表移除专辑", L"Album removed"), playlist_edit_revision_);
    }

    void activate_playlist(State& state, size_t index, bool locating = false) {
        auto pm = playlist_manager::get();
        std::string id = guid_to_string(playlist_manager_v5::get()->playlist_get_guid(index));
        const bool changed = id != state.active_playlist_id;
        if (changed) {
            remember_detail_scroll(state);
            preferences::save_browse(state);
        }
        cancel_pending_navigation();
        if (changed && !locating) {
            restore_browse_pending_ = true;
            browse_rev_at_switch_ = state.user_browse_revision;
            state.depth = Depth::albums;
            state.detail_album_key.clear();
            state.detail_album_index = 0;
            state.detail_scroll = state.grid_scroll = state.list_scroll = 0.f;
            state.cf.pos = state.cf.target = state.cf.vel = 0.0;
            state.focus_track(-1);
            state.active_sort_mode = -1;
            state.active_sort_desc = false;
        } else if (changed) {
            state.detail_album_key.clear();
            state.focus_track(-1);
            state.active_sort_mode = -1;
            state.active_sort_desc = false;
        }
        active_pl_index_ = state.playlist_index = index;
        state.active_playlist_id = id;
        pm->set_active_playlist(index);
        state.favorites_view = false;
        state.hovered_wall_album = -1;
    }

    void clamp_browse(State& state) {
        const Rect bounds = panel_client_bounds(window_.load(std::memory_order_acquire));
        if (state.amber_dashboard) {
            const auto layout = compute_amber_layout(bounds.w, bounds.h, state);
            const auto* album = state.detail_album();
            if (state.is_list_view() && !layout.track_rows.empty())
                state.list_scroll = std::clamp(state.list_scroll, 0.f, compute_detail_max_scroll(state, layout));
            else if (!layout.track_rows.empty() && album)
                state.detail_scroll = std::clamp(state.detail_scroll, 0.f, compute_detail_max_scroll(state, layout));
            state.grid_scroll = std::clamp(state.grid_scroll, 0.f, amber_overview_max_scroll(layout, state.albums.size()));
            state.playlist_scroll = std::clamp(state.playlist_scroll, 0.f,
                std::max(0.f, state.playlists.size() * layout.playlist_step - layout.playlist_rows.h));
            return;
        }
        const auto layout = compute_layout(bounds.w, bounds.h, state);
        state.grid_scroll = std::clamp(state.grid_scroll, 0.f, compute_grid_max_scroll(state, layout));
        state.detail_scroll = std::clamp(state.detail_scroll, 0.f, compute_detail_max_scroll(state, layout));
        state.playlist_scroll = std::clamp(state.playlist_scroll, 0.f, compute_playlist_max_scroll(state, layout));
    }

    bool finish_locate(State& state) {
        if (pending_locate_.empty() || pending_locate_ != state.catalog_playlist_id) return false;
        size_t pl = 0, item = 0;
        auto pm = playlist_manager::get();
        if (!pm->get_playing_item_location(&pl, &item) || pl != active_pl_index_) return false;
        auto handle = pm->playlist_get_item_handle(pl, item);
        if (!handle.is_valid()) return false;
        const std::string id = media_id(handle->get_path(), handle->get_subsong_index());
        const auto locate_in_album = [&](size_t index) {
            const auto& tracks = state.albums[index].tracks;
            const auto found = std::find_if(tracks.begin(), tracks.end(), [&](const Track& track) {
                return track.source_index == item && track.id == id;
            });
            if (found == tracks.end()) return false;
            locate_playing_album(state, index, panel_client_bounds(window_.load(std::memory_order_acquire)),
                                 static_cast<size_t>(found - tracks.begin()), pending_locate_mode_);
            update_fluid_target(state);
            return true;
        };
        const size_t detail = state.depth == Depth::tracks ? state.detail_album_index : SIZE_MAX;
        if (detail < state.albums.size() && locate_in_album(detail)) return true;
        for (size_t a = 0; a < state.albums.size(); ++a) {
            if (a != detail && locate_in_album(a)) return true;
        }
        return false;
    }

    UINT run_media_menu(Command context, metadb_handle_list_cref raw_items, bool liked, State& state, HWND parent, POINT anchor, bool full_native_menu) {
        if (!raw_items.get_count() || !parent || !IsWindow(parent)) return 0;
        metadb_handle_list items;
        for (size_t i = 0; i < raw_items.get_count(); ++i) {
            if (raw_items[i].is_valid()) items.add_item(raw_items[i]);
        }
        if (!items.get_count()) return 0;
        HMENU menu = nullptr;
        try {
            auto manager = contextmenu_manager::g_create();
            const unsigned visibility = full_native_menu ? contextmenu_manager::flag_view_full : contextmenu_manager::flag_view_reduced;
            manager->init_context(items, visibility | contextmenu_manager::flag_show_shortcuts);
            if (full_native_menu) {
                HWND fg = GetAncestor(parent, GA_ROOT);
                SetForegroundWindow(fg ? fg : parent);
                manager->win32_run_menu_popup(parent, &anchor);
                if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
                return 0;
            }
            menu = CreatePopupMenu();
            if (!menu) return 0;
            auto pm = playlist_manager_v5::get();
            const media_menu::Options options{
                .context = context,
                .multiple = context == Command::track_context && items.get_count() > 1,
                .liked = liked,
                .can_remove = context != Command::fav_track_context && owns_catalog(state) &&
                              !(pm->playlist_lock_get_filter_mask(active_pl_index_) & playlist_lock::filter_remove),
                .can_convert_tags = true,
                .search_result = state.search_open,
                .english = is_english_ui(state)
            };
            std::vector<GUID> targets;
            HMENU destinations = media_menu::create_destinations(options);
            struct DestMenuGuard {
                HMENU& h;
                ~DestMenuGuard() { if (h) DestroyMenu(h); }
            } dest_guard{destinations};
            if (destinations) {
                const auto fav = find_or_create_favorites_playlist(false);
                for (size_t i = 0; i < pm->get_playlist_count() && targets.size() < 2000; ++i) {
                    if (i == fav || (context != Command::fav_track_context && i == active_pl_index_) ||
                        (pm->playlist_lock_get_filter_mask(i) & playlist_lock::filter_add)) continue;
                    pfc::string8 name;
                    pm->playlist_get_name(i, name);
                    if (AppendMenuW(destinations, MF_STRING, media_menu::first_playlist + targets.size(),
                                    menu_label(wide_from_utf8(name.c_str())).c_str()))
                        targets.push_back(pm->playlist_get_guid(i));
                }
            }

            media_menu::append_actions(menu, options, destinations);
            destinations = nullptr; // Ownership transferred to menu (or destroyed inside append_actions)
            const UINT first_native = media_menu::first_playlist + static_cast<UINT>(targets.size());
            const int max_native = static_cast<int>(0xFFFEu > first_native ? (0xFFFEu - first_native) : 1u);
            const int native_position = GetMenuItemCount(menu);
            manager->win32_build_menu(menu, first_native, max_native);
            if (native_position > 0 && GetMenuItemCount(menu) > native_position)
                InsertMenuW(menu, native_position, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
            media_menu::append_removal(menu, options);
            std::weak_ptr<int> alive = lifetime_;
            HWND fg = GetAncestor(parent, GA_ROOT);
            SetForegroundWindow(fg ? fg : parent);
            const UINT choice = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                                                 anchor.x, anchor.y, parent, nullptr);
            DestroyMenu(menu);
            menu = nullptr;
            if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);
            if (alive.expired()) return 0;

            if (choice >= first_native) {
                manager->execute_by_id(choice - first_native);
            } else if (choice >= media_menu::first_playlist) {
                const auto target = pm->find_playlist_by_guid(targets[choice - media_menu::first_playlist]);
                if (target < pm->get_playlist_count() && !(pm->playlist_lock_get_filter_mask(target) & playlist_lock::filter_add)) {
                    pm->playlist_undo_backup(target);
                    if (pm->playlist_add_items(target, items, pfc::bit_array_false())) {
                        pfc::string8 name;
                        pm->playlist_get_name(target, name);
                        state.show_notice(std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + wide_from_utf8(name.c_str()));
                        playlists_dirty_ = true;
                    }
                }
            } else if (choice == media_menu::new_playlist) {
                const auto info = items[0].is_valid() ? items[0]->get_info_ref() : metadb_info_container::ptr{};
                const auto name = media_menu::playlist_name(info.is_valid() ? meta_field(info->info(), "ALBUM") : L"",
                    [&](const auto& candidate) { return pm->find_playlist(utf8_from_wide(candidate).c_str(), SIZE_MAX) != SIZE_MAX; },
                    options.english);
                const auto utf8 = utf8_from_wide(name);
                std::optional<GUID> created;
                bool added = false;
                try {
                    const size_t target = pm->create_playlist(utf8.c_str(), utf8.size(), SIZE_MAX);
                    if (target < pm->get_playlist_count()) {
                        created = pm->playlist_get_guid(target);
                        added = pm->playlist_add_items(target, items, pfc::bit_array_false());
                    }
                } catch (const std::exception&) {
                    added = false;
                }
                if (!added && created) {
                    const auto target = pm->find_playlist_by_guid(*created);
                    if (target < pm->get_playlist_count() && pm->playlist_get_item_count(target) == 0) pm->remove_playlist(target);
                }
                state.show_notice(added
                    ? (std::wstring(ui_text(state, L"已添加到 ", L"Added to ")) + name)
                    : std::wstring(ui_text(state, L"无法将选曲添加到新播放列表", L"Unable to add to new playlist")));
            } else if (choice == media_menu::simplify_tags || choice == media_menu::traditionalize_tags) {
                metadb_handle_list selected(items);
                selected.sort_by_pointer_remove_duplicates();
                const DWORD mapping = choice == media_menu::simplify_tags ? LCMAP_SIMPLIFIED_CHINESE : LCMAP_TRADITIONAL_CHINESE;
                auto filter = file_info_filter::create([mapping](trackRef, t_filestats, file_info& info) {
                    return convert_chinese_tags(info, mapping);
                });
                metadb_io_v2::get()->update_info_async(selected, filter, parent, metadb_io_v2::op_flag_delay_ui, nullptr);
            } else {
                return choice;
            }
        } catch (...) {
            if (menu) DestroyMenu(menu);
        }
        return 0;
    }

    void run_native_mainmenu(HWND parent, POINT screen_anchor, bool en) {
        if (!parent) return;
        struct GroupDef {
            const wchar_t* label;
            const GUID* guid;
        };
        const GroupDef groups[6] = {
            {ui_text(en, L"文件", L"File"), &mainmenu_groups::file},
            {ui_text(en, L"编辑", L"Edit"), &mainmenu_groups::edit},
            {ui_text(en, L"视图", L"View"), &mainmenu_groups::view},
            {ui_text(en, L"播放", L"Playback"), &mainmenu_groups::playback},
            {ui_text(en, L"媒体库", L"Library"), &mainmenu_groups::library},
            {ui_text(en, L"帮助", L"Help"), &mainmenu_groups::help},
        };

        constexpr UINT kBase = 1000;
        constexpr UINT kStride = 2000;
        HMENU root = CreatePopupMenu();
        if (!root) return;
        std::array<service_ptr_t<mainmenu_manager>, 6> managers{};

        for (size_t i = 0; i < 6; ++i) {
            HMENU sub = nullptr;
            try {
                auto mgr = standard_api_create_t<mainmenu_manager>();
                mgr->instantiate(*groups[i].guid);
                sub = CreatePopupMenu();
                if (!sub) continue;
                mgr->generate_menu_win32(sub, kBase + static_cast<UINT>(i) * kStride, kStride, mainmenu_manager::flag_show_shortcuts);
                if (!AppendMenuW(root, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), groups[i].label)) {
                    DestroyMenu(sub);
                    continue;
                }
                managers[i] = mgr;
            } catch (...) {
                if (sub) DestroyMenu(sub);
            }
        }

        HWND fg = GetAncestor(parent, GA_ROOT);
        SetForegroundWindow(fg ? fg : parent);
        UINT cmd = TrackPopupMenuEx(root, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                                    screen_anchor.x, screen_anchor.y, parent, nullptr);
        DestroyMenu(root);
        if (IsWindow(parent)) PostMessageW(parent, WM_NULL, 0, 0);

        if (cmd >= kBase) {
            size_t group_idx = (cmd - kBase) / kStride;
            UINT rel_id = (cmd - kBase) % kStride;
            if (group_idx < managers.size() && managers[group_idx].is_valid()) {
                auto mgr = managers[group_idx];
                fb2k::inMainThread([mgr, rel_id] {
                    if (!core_api::are_services_available()) return;
                    try {
                        mgr->execute_command(rel_id);
                    } catch (...) {
                    }
                });
            }
        }
    }

    void play_album_track(const Album& alb, size_t track_index) {
        if (track_index >= alb.tracks.size()) return;
        auto pm = playlist_manager::get();
        if (active_pl_index_ < pm->get_playlist_count()) {
            size_t item_idx = alb.tracks[track_index].source_index;
            const auto& target_id = alb.tracks[track_index].id;
            size_t count = pm->playlist_get_item_count(active_pl_index_);
            if (item_idx < count) {
                metadb_handle_ptr h = pm->playlist_get_item_handle(active_pl_index_, item_idx);
                if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == target_id) {
                    pm->set_playing_playlist(active_pl_index_);
                    pm->playlist_execute_default_action(active_pl_index_, item_idx);
                    return;
                }
            }
            for (size_t i = 0; i < count; ++i) {
                metadb_handle_ptr h = pm->playlist_get_item_handle(active_pl_index_, i);
                if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == target_id) {
                    pm->set_playing_playlist(active_pl_index_);
                    pm->playlist_execute_default_action(active_pl_index_, i);
                    return;
                }
            }
        }
    }

    void enqueue_album(const Album& album, State& state, bool next = false) {
        if (!owns_catalog(state)) return;
        std::vector<t_playback_queue_item> items;
        items.reserve(album.tracks.size());
        for (const auto& track : album.tracks) {
            const auto item = playlist_queue_item(track);
            if (!item) return;
            items.push_back(*item);
        }
        insert_queue_items(state, items, next);
    }

    std::optional<t_playback_queue_item> playlist_queue_item(const Track& track) const {
        const auto handle = handles_.find(track.id);
        if (handle == handles_.end()) return std::nullopt;
        const t_playback_queue_item item{handle->second, active_pl_index_, track.source_index};
        if (!can_add_queue_item(*playlist_manager::get(), item)) return std::nullopt;
        return item;
    }

    size_t find_or_create_favorites_playlist(bool create_if_missing) {
        static constexpr char kFavPlName[] = "\xE6\x88\x91\xE5\x96\x9C\xE6\xAC\xA2";
        auto pm = playlist_manager::get();
        const size_t count = pm->get_playlist_count();
        for (size_t i = 0; i < count; ++i) {
            pfc::string8 name;
            pm->playlist_get_name(i, name);
            if (std::string_view(name.c_str()) == kFavPlName) return i;
        }
        if (!create_if_missing) return pfc::infinite_size;
        const size_t created = pm->create_playlist(kFavPlName, std::strlen(kFavPlName), pfc::infinite_size);
        playlists_dirty_ = true;
        return created;
    }

    void sync_favorites_list(State& state, bool sync_backing_playlist,
                             metadb_handle_ptr hint = {}, std::string_view hint_id = {}, bool hint_add = false) {
        auto pm = playlist_manager::get();
        size_t fav_pl = find_or_create_favorites_playlist(false);
        if (sync_backing_playlist) {
            if (hint_add && hint.is_valid()) {
                if (fav_pl == pfc::infinite_size) fav_pl = find_or_create_favorites_playlist(true);
                if (fav_pl != pfc::infinite_size && fav_pl < pm->get_playlist_count()) {
                    bool exists = false;
                    const size_t n = pm->playlist_get_item_count(fav_pl);
                    for (size_t i = 0; i < n; ++i) {
                        auto h = pm->playlist_get_item_handle(fav_pl, i);
                        if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == hint_id) {
                            exists = true;
                            break;
                        }
                    }
                    if (!exists && !(pm->playlist_lock_get_filter_mask(fav_pl) & playlist_lock::filter_add)) {
                        pm->playlist_undo_backup(fav_pl);
                        metadb_handle_list add;
                        add.add_item(hint);
                        if (pm->playlist_add_items(fav_pl, add, pfc::bit_array_false())) {
                            playlists_dirty_ = true;
                        }
                    }
                }
            } else if (!hint_add && !hint_id.empty() && fav_pl != pfc::infinite_size && fav_pl < pm->get_playlist_count() &&
                       !(pm->playlist_lock_get_filter_mask(fav_pl) & playlist_lock::filter_remove)) {
                const size_t n = pm->playlist_get_item_count(fav_pl);
                pfc::bit_array_bittable remove_mask(n);
                bool any_remove = false;
                for (size_t i = 0; i < n; ++i) {
                    auto h = pm->playlist_get_item_handle(fav_pl, i);
                    if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == hint_id) {
                        remove_mask.set(i, true);
                        any_remove = true;
                    }
                }
                if (any_remove) {
                    pm->playlist_undo_backup(fav_pl);
                    if (pm->playlist_remove_items(fav_pl, remove_mask)) {
                        playlists_dirty_ = true;
                    }
                }
            }
        }

        if (!sync_backing_playlist && !preferences::has_any_favorites()) {
            state.favorite_list.clear();
            favorite_handles_.clear();
            favorites_dirty_ = false;
            return;
        }

        const uint64_t cur_fav_rev = preferences::favorites_revision();
        if (!sync_backing_playlist && !favorite_handles_.empty() &&
            fav_full_scan_pl_rev_ == all_playlists_rev_ && fav_full_scan_fav_rev_ == cur_fav_rev) {
            favorites_dirty_ = false;
            return;
        }
        favorites_dirty_ = false;
        state.favorite_list.clear();
        favorite_handles_.clear();
        std::unordered_map<std::string, std::wstring> track_album_keys;
        size_t approx_tracks = 0;
        for (const auto& alb : state.albums) approx_tracks += alb.tracks.size();
        track_album_keys.reserve(approx_tracks);
        for (const auto& alb : state.albums) {
            for (const auto& trk : alb.tracks) {
                track_album_keys.emplace(trk.id, alb.key);
            }
        }
        const auto fav_snap = preferences::favorites_snapshot();
        auto is_fav_fast = [&](const std::string& id) {
            return !fav_snap.empty() && preferences::matches_favorites_snapshot(fav_snap, id);
        };
        std::unordered_set<std::string> seen;
        auto push_fav = [&](metadb_handle_ptr h, size_t idx, const std::string* known_id = nullptr) {
            if (!h.is_valid()) return;
            std::string owned_id;
            const std::string& id = known_id ? *known_id : (owned_id = media_id(h->get_path(), h->get_subsong_index()));
            if ((!known_id && !is_fav_fast(id)) || !seen.insert(id).second) return;
            Track t = describe_handle(h, idx, &fav_snap, false);
            t.favorite = true;
            std::wstring key;
            if (auto it = track_album_keys.find(id); it != track_album_keys.end()) key = it->second;
            else if (auto cit = track_album_key_cache_.find(id); cit != track_album_key_cache_.end()) key = cit->second;
            if (key.empty()) key = album_key_for_track(t);
            if (state.favorite_list.size() < 16) queue_art_request(key, {h}, 2, false);
            state.favorite_list.push_back({std::move(t), std::move(key)});
            favorite_handles_.push_back(std::move(h));
        };

        if (fav_pl != pfc::infinite_size && fav_pl < pm->get_playlist_count()) {
            metadb_handle_list fav_items;
            pm->playlist_get_all_items(fav_pl, fav_items);
            for (size_t i = 0; i < fav_items.get_count(); ++i) push_fav(fav_items[i], i);
        }
        const bool need_full_scan = fav_full_scan_pl_rev_ != all_playlists_rev_ || fav_full_scan_fav_rev_ != cur_fav_rev;
        if (!fav_snap.empty() && seen.size() < fav_snap.size() && need_full_scan) {
            fav_full_scan_pl_rev_ = all_playlists_rev_;
            fav_full_scan_fav_rev_ = cur_fav_rev;
            const size_t pl_count = pm->get_playlist_count();
            for (size_t pl = 0; pl < pl_count && seen.size() < fav_snap.size(); ++pl) {
                if (pl == fav_pl) continue;
                metadb_handle_list pl_items;
                pm->playlist_get_all_items(pl, pl_items);
                const size_t n = pl_items.get_count();
                for (size_t i = 0; i < n && seen.size() < fav_snap.size(); ++i) {
                    auto h = pl_items[i];
                    if (!h.is_valid()) continue;
                    const std::string id = media_id(h->get_path(), h->get_subsong_index());
                    if (is_fav_fast(id)) {
                        push_fav(std::move(h), i, &id);
                    }
                }
            }
        }
        if (now_handle_.is_valid()) push_fav(now_handle_, 0);

        // Keep backing "我喜欢" playlist reconciled when playing or toggling favorites
        if (sync_backing_playlist && !favorite_handles_.empty()) {
            if (fav_pl == pfc::infinite_size) fav_pl = find_or_create_favorites_playlist(true);
            if (fav_pl != pfc::infinite_size && fav_pl < pm->get_playlist_count() &&
                !(pm->playlist_lock_get_filter_mask(fav_pl) & playlist_lock::filter_add)) {
                std::unordered_set<std::string> in_pl;
                metadb_handle_list existing;
                pm->playlist_get_all_items(fav_pl, existing);
                in_pl.reserve(existing.get_count() + favorite_handles_.size());
                for (size_t i = 0; i < existing.get_count(); ++i) {
                    if (existing[i].is_valid()) in_pl.insert(media_id(existing[i]->get_path(), existing[i]->get_subsong_index()));
                }
                metadb_handle_list missing;
                for (const auto& h : favorite_handles_) {
                    const std::string id = media_id(h->get_path(), h->get_subsong_index());
                    if (in_pl.insert(id).second) missing.add_item(h);
                }
                if (missing.get_count() > 0) {
                    pm->playlist_undo_backup(fav_pl);
                    if (pm->playlist_add_items(fav_pl, missing, pfc::bit_array_false())) {
                        playlists_dirty_ = true;
                    }
                }
            }
        }
    }

    void update_playlists(State& state) {
        playlists_dirty_ = false;
        auto pm = playlist_manager::get();
        auto pm5 = playlist_manager_v5::get();
        size_t playing_pl = pm->get_playing_playlist();
        if (playing_pl == pfc::infinite_size) {
            size_t loc_pl = 0, loc_item = 0;
            if (pm->get_playing_item_location(&loc_pl, &loc_item)) {
                playing_pl = loc_pl;
            }
        }
        std::map<std::string, std::pair<size_t, std::vector<std::wstring>>> previous_mosaics;
        for (const auto& playlist : state.playlists) {
            previous_mosaics.emplace(playlist.id, std::make_pair(playlist.album_count, playlist.mosaic_keys));
        }
        state.playlists.clear();
        std::string scan_signature;
        const size_t playlist_count = pm->get_playlist_count();
        for (size_t i = 0; i < pm->get_playlist_count(); ++i) {
            Playlist pl;
            pl.id = guid_to_string(pm5->playlist_get_guid(i));
            pfc::string8 name;
            pm->playlist_get_name(i, name);
            pl.name = wide_from_utf8(name.c_str());
            pl.track_count = pm->playlist_get_item_count(i);
            pl.is_playing = (i == playing_pl);
            scan_signature += pl.id;
            scan_signature.push_back('\n');
            scan_signature += std::to_string(pl.track_count);
            scan_signature.push_back('\n');
            state.playlists.push_back(std::move(pl));
        }

        // Always preserve existing sidebar playlist icons immediately so UI never flashes placeholders during rescans
        for (auto& playlist : state.playlists) {
            if (auto it = previous_mosaics.find(playlist.id); it != previous_mosaics.end()) {
                playlist.album_count = it->second.first;
                playlist.mosaic_keys = std::move(it->second.second);
            }
        }
        const bool scan_changed = scan_signature != playlist_scan_signature_;
        if (scan_changed) {
            playlist_scan_signature_ = std::move(scan_signature);
            std::vector<PlaylistScanSnapshot> scan_snapshots;
            scan_snapshots.reserve(playlist_count);
            for (size_t i = 0; i < state.playlists.size(); ++i) {
                PlaylistScanSnapshot snapshot;
                snapshot.id = state.playlists[i].id;
                const size_t scan_count = std::min<size_t>(state.playlists[i].track_count, 256);
                snapshot.handles.reserve(scan_count);
                for (size_t sample = 0; sample < scan_count; ++sample) {
                    const size_t item = scan_count <= 1 ? 0 :
                        (sample * (state.playlists[i].track_count - 1)) / (scan_count - 1);
                    auto handle = pm->playlist_get_item_handle(i, item);
                    if (handle.is_valid()) snapshot.handles.push_back(std::move(handle));
                }
                scan_snapshots.push_back(std::move(snapshot));
            }
            const uint64_t scan_generation = ++pl_scan_gen_;
            enqueue_meta([this, scan_generation, snapshots = std::move(scan_snapshots)]() mutable {
                WorkerResult result;
                result.kind = WorkerResult::Kind::playlists_scan;
                result.generation = scan_generation;
                for (auto& snapshot : snapshots) {
                    if (scan_generation != pl_scan_gen_.load() || abort_.is_aborting()) return;
                    PlaylistScanInfo scan;
                    scan.id = std::move(snapshot.id);
                    std::unordered_set<std::wstring> seen;
                    seen.reserve(snapshot.handles.size());
                    std::vector<std::pair<std::wstring, metadb_handle_ptr>> unique_mosaics;
                    unique_mosaics.reserve(snapshot.handles.size());
                    for (size_t i = 0; i < snapshot.handles.size(); ++i) {
                        const std::wstring key = quick_playlist_mosaic_key(snapshot.handles[i]);
                        if (key.empty() || !seen.insert(key).second) continue;
                        unique_mosaics.emplace_back(key, snapshot.handles[i]);
                    }
                    scan.album_count = unique_mosaics.size();
                    const size_t mosaic_count = std::min<size_t>(4, unique_mosaics.size());
                    for (size_t slot = 0; slot < mosaic_count; ++slot) {
                        const size_t index = mosaic_count <= 1 ? 0 :
                            (slot * (unique_mosaics.size() - 1)) / (mosaic_count - 1);
                        scan.mosaic_keys.push_back(unique_mosaics[index].first);
                        scan.mosaic_handles.push_back(std::move(unique_mosaics[index]));
                    }
                    result.pl_scans.push_back(std::move(scan));
                }
                deliver(std::move(result));
            });
        }

        if (!state.playlists.empty()) {
            bool matched = false;
            if (!state.active_playlist_id.empty()) {
                for (size_t i = 0; i < state.playlists.size(); ++i) {
                    if (state.playlists[i].id == state.active_playlist_id) {
                        active_pl_index_ = i;
                        state.playlist_index = i;
                        matched = true;
                        break;
                    }
                }
            }
            if (!matched) {
                size_t act = pm->get_active_playlist();
                if (act >= state.playlists.size()) act = 0;
                active_pl_index_ = act;
                state.playlist_index = act;
                state.active_playlist_id = state.playlists[act].id;
                restore_browse_pending_ = true;
                browse_rev_at_switch_ = state.user_browse_revision;
                pending_locate_.clear();
                catalog_dirty_ = true;
            }
        } else {
            active_pl_index_ = pfc::infinite_size;
            state.playlist_index = 0;
        }
    }

    static bool can_add_queue_item(playlist_manager& pm, const t_playback_queue_item& item) {
        return item.m_handle.is_valid() && (item.m_playlist == SIZE_MAX ||
            (item.m_playlist < pm.get_playlist_count() && item.m_item < pm.playlist_get_item_count(item.m_playlist) &&
             pm.playlist_get_item_handle(item.m_playlist, item.m_item) == item.m_handle));
    }

    static bool matches_queue(playlist_manager& pm, const std::vector<TrackedQueueEntry>& entries) {
        pfc::list_t<t_playback_queue_item> live;
        pm.queue_get_contents(live);
        if (live.get_count() != entries.size()) return false;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].item != live[i]) return false;
        }
        return true;
    }

    void refresh_queue_entries() {
        auto pm = playlist_manager::get();
        pfc::list_t<t_playback_queue_item> live;
        pm->queue_get_contents(live);
        const unsigned changes = std::exchange(queue_changes_, 0u);
        size_t prefix = 0;
        while (prefix < queue_entries_.size() && prefix < live.get_count() && queue_entries_[prefix].item == live[prefix])
            ++prefix;
        const bool same_order = prefix == queue_entries_.size() && prefix == live.get_count();
        if (same_order && (changes == 0 || changes == queue_appended || changes == queue_removed)) return;

        const bool appended = changes == queue_appended && prefix == queue_entries_.size();
        const bool removed = changes == queue_removed && live.get_count() < queue_entries_.size();
        std::vector<TrackedQueueEntry> updated;
        updated.reserve(live.get_count());
        auto source = queue_entries_.begin();
        for (size_t i = 0; i < live.get_count(); ++i) {
            const auto& item = live[i];
            size_t id = 0;
            if (appended && i < prefix) id = queue_entries_[i].id;
            if (removed) {
                const auto matches = [&](const TrackedQueueEntry& row) { return row.item == item; };
                source = std::find_if(source, queue_entries_.end(), matches);
                if (source != queue_entries_.end()) {
                    const auto old_count = std::count_if(queue_entries_.begin(), queue_entries_.end(), matches);
                    size_t live_count = 0;
                    for (size_t j = 0; j < live.get_count(); ++j) live_count += live[j] == item;
                    // A removal can leave indistinguishable repeats. Expire those targets together.
                    if (static_cast<size_t>(old_count) == live_count) id = source->id;
                    ++source;
                }
            }
            updated.push_back({item, id ? id : ++queue_entry_sequence_});
        }
        queue_entries_ = std::move(updated);
        queue_dirty_ = true;
    }

    std::optional<size_t> locate_queue_entry(State& state, size_t id) {
        refresh_queue_entries();
        const auto found = std::find_if(queue_entries_.begin(), queue_entries_.end(), [&](const auto& row) { return row.id == id; });
        if (found != queue_entries_.end()) return static_cast<size_t>(found - queue_entries_.begin());
        sync_queue(state);
        state.show_notice(ui_text(state, L"队列已更新", L"Queue updated"));
        return std::nullopt;
    }

    bool commit_queue(State& state, std::vector<TrackedQueueEntry> desired, size_t keep_prefix) {
        auto pm = playlist_manager::get();
        const auto available = [&](const auto& row) { return can_add_queue_item(*pm, row.item); };
        if (!std::all_of(desired.begin() + keep_prefix, desired.end(), available) || !matches_queue(*pm, queue_entries_)) {
            refresh_queue_entries();
            sync_queue(state);
            state.show_notice(ui_text(state, L"队列已更新", L"Queue updated"));
            return false;
        }
        auto current = queue_entries_;
        current.reserve(std::max(current.size(), desired.size()));
        const uint64_t advance = queue_advance_revision_;
        const auto valid = [&] {
            return queue_advance_revision_ == advance && !(queue_changes_ & queue_sources_changed);
        };
        const auto unchanged = [&] { return valid() && matches_queue(*pm, current); };
        const auto write = [&](const std::vector<TrackedQueueEntry>& entries) {
            if (!unchanged()) return false;
            if (keep_prefix < current.size()) {
                pm->queue_remove_mask(pfc::bit_array_range(keep_prefix, current.size() - keep_prefix));
                current.resize(keep_prefix);
                if (!unchanged()) return false;
            }
            for (size_t i = keep_prefix; i < entries.size(); ++i) {
                const auto& item = entries[i].item;
                if (item.m_playlist == SIZE_MAX) pm->queue_add_item(item.m_handle);
                else pm->queue_add_item_playlist(item.m_playlist, item.m_item);
                if (!valid() || pm->queue_get_count() != current.size() + 1) return false;
                current.push_back(entries[i]);
            }
            return unchanged();
        };
        try {
            if (write(desired)) {
                queue_entries_ = std::move(desired);
                queue_changes_ = 0;
                queue_dirty_ = true;
                return true;
            }
        } catch (const std::exception&) {
        }
        try {
            // Restore only a verified partial write. Playback or edits from another component take precedence.
            if (unchanged() && std::all_of(queue_entries_.begin() + keep_prefix, queue_entries_.end(), available) &&
                (matches_queue(*pm, queue_entries_) || write(queue_entries_))) {
                queue_changes_ = 0;
                queue_dirty_ = true;
            }
        } catch (const std::exception&) {
        }
        refresh_queue_entries();
        sync_queue(state);
        state.show_notice(ui_text(state, L"无法调整播放队列", L"Unable to update queue"));
        return false;
    }

    void insert_queue_items(State& state, const std::vector<t_playback_queue_item>& items, bool next) {
        if (items.empty()) return;
        refresh_queue_entries();
        std::vector<TrackedQueueEntry> order = queue_entries_;
        std::vector<TrackedQueueEntry> added;
        added.reserve(items.size());
        for (const auto& item : items) added.push_back({item, ++queue_entry_sequence_});
        order.insert(next ? order.begin() : order.end(), added.begin(), added.end());
        if (!commit_queue(state, std::move(order), next ? 0 : queue_entries_.size())) return;
        sync_queue(state);
        state.show_notice(next ? ui_text(state, L"已设为下一首播放", L"Playing next") : ui_text(state, L"已加入队尾", L"Added to queue"));
    }

    void sync_queue(State& state) {
        if (queue_changes_) refresh_queue_entries();
        if (!queue_dirty_) return;
        queue_dirty_ = false;
        const size_t selected = state.selected_queue_index >= 0 && static_cast<size_t>(state.selected_queue_index) < state.queue.size()
            ? state.queue[state.selected_queue_index].entry_id : 0;
        state.queue.clear();
        state.queue.reserve(queue_entries_.size());
        for (const auto& row : queue_entries_) {
            const auto& item = row.item;
            if (!item.m_handle.is_valid()) continue;
            Track track = describe_handle(item.m_handle, state.queue.size(), nullptr, false);
            std::wstring key;
            if (auto cit = track_album_key_cache_.find(track.id); cit != track_album_key_cache_.end() && !cit->second.empty()) {
                key = cit->second;
            } else {
                key = album_key_for_track(track);
            }
            queue_art_request(key, {item.m_handle}, 2, false);
            state.queue.push_back({track.id, std::move(key), track.title, track.credited_artists(), track.duration,
                                   item.m_playlist, item.m_item, false, row.id});
        }
        state.selected_queue_index = state.queue_row(selected);
    }

    void request_lyrics(const Track& track, metadb_handle_ptr handle) {
        uint64_t gen = ++lyric_gen_;
        auto prof = profile_root_;
        enqueue_meta([this, gen, track, handle, prof] {
            if (gen != lyric_gen_.load() || abort_.is_aborting()) return;
            WorkerResult r;
            r.kind = WorkerResult::Kind::lyrics;
            r.generation = gen;
            r.track_id = track.id;
            r.lyric = discover_local_or_embedded_lyrics(track, handle, prof);
            deliver(std::move(r));
        }, true);
    }

    void import_lrc_for_track(const std::filesystem::path& file_path, const std::string& target_track_id, State& state) {
        if (target_track_id.empty()) return;
        auto raw = read_text_file(file_path);
        bool synced = false;
        auto parsed = parse_lrc(raw, &synced);
        if (parsed.empty() || !preferences::store_custom_lyric(target_track_id, file_path)) return;
        if (state.playback.track_id != target_track_id) return;
        ++lyric_gen_;
        cancel_online_lyrics();
        lyric_local_pending_ = false;
        lyric_manual_ = false;
        lyric_from_eslyric_ = false;
        lyric_search_remaining_ = 0.0;
        lyric_online_fallback_delay_ = 0.0;
        online_lyric_manual_notice_ = false;
        state.lyrics_searching = false;
        eslyric_.set_manual(false);
        eslyric_.take();
        ++state.lyrics_revision;
        state.lyrics = std::move(parsed);
        state.lyrics_synced = synced;
        state.lyrics_raw = std::move(raw);
        state.lyrics_source = L"本地歌词";
        state.last_lyric_index = -1;
        state.lyrics_scroll = 0.f;
    }

    void cancel_online_lyrics() {
        ++online_lyric_gen_;
        std::shared_ptr<OnlineLyricCancel> to_cancel;
        {
            std::lock_guard lock(online_lyric_mutex_);
            pending_online_lyric_.reset();
            to_cancel = active_online_lyric_cancel_;
        }
        if (to_cancel) to_cancel->cancel();
    }

    static std::string make_online_lyric_cache_key(std::wstring_view title, std::wstring_view artist, double duration) {
        auto norm = [](std::wstring_view s) {
            std::wstring out;
            out.reserve(s.size());
            for (wchar_t ch : s) {
                if (ch <= L' ') continue;
                out.push_back((ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch + 32) : ch);
            }
            return utf8_from_wide(out);
        };
        const int bucket = (std::isfinite(duration) && duration > 0.0) ? static_cast<int>(std::llround(duration / 2.0)) : 0;
        return norm(title) + "\x1f" + norm(artist) + "\x1f" + std::to_string(bucket);
    }

    bool request_online_lyrics(const State& state) {
        if (state.playback.track_id.empty() || state.playback.title.empty()) return false;
        const std::wstring title = state.playback.title;
        const std::wstring artist = !now_primary_artist_.empty() ? now_primary_artist_ : state.playback.artist;
        const std::string ckey = make_online_lyric_cache_key(title, artist, state.playback.duration);
        if (!lyric_manual_) {
            std::wstring cached_raw;
            std::wstring cached_src;
            bool cached_hit = false;
            bool cached_miss = false;
            {
                std::lock_guard lock(online_lyric_mutex_);
                if (auto cit = online_lyric_cache_.find(ckey); cit != online_lyric_cache_.end()) {
                    const ULONGLONG now_ms = GetTickCount64();
                    const bool hit_valid = !cit->second.raw_text.empty() || now_ms < cit->second.miss_expire_ms;
                    if (hit_valid) {
                        online_lyric_cache_lru_.splice(online_lyric_cache_lru_.begin(), online_lyric_cache_lru_, cit->second.lru_it);
                        if (!cit->second.raw_text.empty()) {
                            cached_raw = cit->second.raw_text;
                            cached_src = cit->second.source;
                            cached_hit = true;
                        } else {
                            cached_miss = true;
                        }
                    } else {
                        online_lyric_cache_lru_.erase(cit->second.lru_it);
                        online_lyric_cache_.erase(cit);
                    }
                }
            }
            if (cached_miss) return false;
            if (cached_hit) {
                bool synced = false;
                auto parsed = parse_lrc(cached_raw, &synced);
                if (!parsed.empty()) {
                    WorkerResult r;
                    r.kind = WorkerResult::Kind::online_lyrics;
                    r.generation = ++online_lyric_gen_;
                    r.track_id = state.playback.track_id;
                    r.lyric.lines = std::move(parsed);
                    r.lyric.raw_text = std::move(cached_raw);
                    r.lyric.source = std::move(cached_src);
                    r.lyric.synced = synced;
                    deliver(std::move(r));
                    return true;
                }
            }
        }
        const uint64_t gen = ++online_lyric_gen_;
        OnlineLyricJob job;
        job.generation = gen;
        job.track_id = state.playback.track_id;
        job.title = title;
        job.artist = artist;
        job.album = state.playback.album_title;
        job.duration = state.playback.duration;
        job.cache_key = ckey;
        std::shared_ptr<OnlineLyricCancel> prev_cancel;
        {
            std::lock_guard lock(online_lyric_mutex_);
            pending_online_lyric_ = std::move(job);
            prev_cancel = active_online_lyric_cancel_;
        }
        if (prev_cancel) prev_cancel->cancel();
        online_lyric_wake_.notify_one();
        return true;
    }

    void online_lyric_loop(std::stop_token stop) {
        for (;;) {
            OnlineLyricJob job;
            std::shared_ptr<OnlineLyricCancel> cancel;
            {
                std::unique_lock lock(online_lyric_mutex_);
                online_lyric_wake_.wait(lock, stop, [&] { return pending_online_lyric_.has_value(); });
                if (stop.stop_requested()) return;
                job = std::move(*pending_online_lyric_);
                pending_online_lyric_.reset();
                cancel = std::make_shared<OnlineLyricCancel>();
                active_online_lyric_cancel_ = cancel;
            }
            auto should_abort = [&] {
                return stop.stop_requested() || abort_.is_aborting() ||
                       job.generation != online_lyric_gen_.load() ||
                       (cancel && cancel->is_cancelled());
            };
            if (should_abort()) continue;
            OnlineLyricResult fetched = fetch_online_lyrics(
                job.title, job.artist, job.album, job.duration, should_abort, cancel.get());
            {
                std::lock_guard lock(online_lyric_mutex_);
                if (active_online_lyric_cancel_ == cancel) active_online_lyric_cancel_.reset();
            }
            if (should_abort()) continue;
            WorkerResult r;
            r.kind = WorkerResult::Kind::online_lyrics;
            r.generation = job.generation;
            r.track_id = job.track_id;
            if (!fetched.text.empty()) {
                bool synced = false;
                auto parsed = parse_lrc(fetched.text, &synced);
                if (!parsed.empty()) {
                    r.lyric.lines = std::move(parsed);
                    r.lyric.raw_text = std::move(fetched.text);
                    r.lyric.source = std::move(fetched.source);
                    r.lyric.synced = synced;
                }
            }
            if (!job.cache_key.empty()) {
                std::lock_guard lock(online_lyric_mutex_);
                if (auto it = online_lyric_cache_.find(job.cache_key); it != online_lyric_cache_.end()) {
                    online_lyric_cache_lru_.erase(it->second.lru_it);
                    online_lyric_cache_.erase(it);
                }
                while (online_lyric_cache_lru_.size() >= 64) {
                    const std::string oldest = online_lyric_cache_lru_.back();
                    online_lyric_cache_lru_.pop_back();
                    online_lyric_cache_.erase(oldest);
                }
                online_lyric_cache_lru_.push_front(job.cache_key);
                OnlineLyricCacheEntry entry;
                entry.raw_text = r.lyric.raw_text;
                entry.source = r.lyric.source;
                entry.miss_expire_ms = entry.raw_text.empty() ? (GetTickCount64() + 10ull * 60ull * 1000ull) : 0ull;
                entry.lru_it = online_lyric_cache_lru_.begin();
                online_lyric_cache_.emplace(job.cache_key, std::move(entry));
            }
            deliver(std::move(r));
        }
    }

    void request_waveform(const Track& track, metadb_handle_ptr handle, State& state) {
        if (!state.amber_options.waveform || track.id.empty() || track.path.empty() ||
            !std::isfinite(track.duration) || track.duration <= 0.0) return;
        const std::string fallback_path = utf8_from_wide(track.path);
        const char* check_path = (handle.is_valid() && handle->get_path() && *handle->get_path())
            ? handle->get_path() : fallback_path.c_str();
        if (check_path && filesystem::g_is_remote_safe(check_path)) return;
        waveform_requested_id_ = track.id;
        const uint64_t gen = ++waveform_gen_;
        if (active_waveform_abort_) active_waveform_abort_->set();
        active_waveform_abort_ = std::make_shared<abort_callback_impl>();
        {
            std::lock_guard lock(g_waveform_cache_mutex);
            auto found = g_waveform_cache.find(track.id);
            if (found != g_waveform_cache.end() && std::abs(found->second.duration - track.duration) <= 1.0) {
                state.waveform = found->second.waveform;
                return;
            }
        }
        std::lock_guard lock(waveform_mutex_);
        // Drop any stale queued jobs from rapid track skips so the active track decodes immediately.
        waveform_jobs_.clear();
        waveform_jobs_.push_back({gen, track, std::move(handle), active_waveform_abort_});
        waveform_wake_.notify_one();
    }

    void waveform_loop(std::stop_token stop) {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!stop.stop_requested()) {
            WaveformJob job;
            {
                std::unique_lock lock(waveform_mutex_);
                waveform_wake_.wait(lock, stop, [this] { return !waveform_jobs_.empty(); });
                if (stop.stop_requested()) break;
                job = std::move(waveform_jobs_.back());
                waveform_jobs_.clear();
            }
            if (job.generation != waveform_gen_.load(std::memory_order_relaxed) || abort_.is_aborting()) continue;

            // 1. Instant portable disk waveform cache hit (< 1 ms, zero audio decoding CPU)
            if (auto cached = preferences::load_cached_waveform(job.track.id, job.track.duration)) {
                if (job.generation == waveform_gen_.load(std::memory_order_relaxed) && !abort_.is_aborting()) {
                    {
                        std::lock_guard lock(g_waveform_cache_mutex);
                        g_waveform_cache[job.track.id] = {job.track.duration, cached};
                        std::erase(g_waveform_cache_lru, job.track.id);
                        g_waveform_cache_lru.push_back(job.track.id);
                        while (g_waveform_cache_lru.size() > 64) {
                            g_waveform_cache.erase(g_waveform_cache_lru.front());
                            g_waveform_cache_lru.pop_front();
                        }
                    }
                    WorkerResult result;
                    result.kind = WorkerResult::Kind::waveform;
                    result.generation = job.generation;
                    result.track_id = job.track.id;
                    result.waveform = std::move(cached);
                    deliver(std::move(result));
                }
                continue;
            }

            // 2. Background PCM decode with immediate cancellation on track change
            auto waveform = std::make_shared<TrackWaveform>();
            WaveformAbort job_abort(stop, abort_, job.job_abort, waveform_gen_, job.generation);
            bool decoded = false;
            try {
                service_ptr_t<input_decoder> decoder;
                const std::string fallback_path = utf8_from_wide(job.track.path);
                const char* decode_path = (job.handle.is_valid() && job.handle->get_path() && *job.handle->get_path())
                    ? job.handle->get_path() : fallback_path.c_str();
                input_entry::g_open_for_decoding(decoder, nullptr, decode_path, job_abort);
                decoder->initialize(job.track.subsong, input_flag_simpledecode, job_abort);
                std::array<double, TrackWaveform::columns> rms_sum{};
                std::array<uint32_t, TrackWaveform::columns> samples_in_bin{};
                audio_chunk_fast_impl chunk;
                double time = 0.0;
                const double duration = std::max(0.01, job.track.duration);
                auto last_preview = std::chrono::steady_clock::now();
                double last_preview_ratio = 0.0;
                while (!job_abort.is_aborting() && decoder->run(chunk, job_abort)) {
                    if (chunk.is_empty()) continue;
                    const unsigned rate = chunk.get_sample_rate();
                    const unsigned channels = chunk.get_channels();
                    const size_t samples = chunk.get_sample_count();
                    const audio_sample* pcm = chunk.get_data();
                    if (!rate || !channels || !samples || !pcm) continue;
                    const double bin_step = static_cast<double>(TrackWaveform::columns) / (duration * static_cast<double>(rate));
                    double bin_pos = (time / duration) * static_cast<double>(TrackWaveform::columns);
                    const double inv_channels = 1.0 / static_cast<double>(channels);
                    constexpr size_t max_bin = TrackWaveform::columns - 1;
                    if (channels == 2) {
                        for (size_t i = 0; i < samples; ++i, bin_pos += bin_step) {
                            const size_t bin = bin_pos <= 0.0 ? 0u
                                : std::min(max_bin, static_cast<size_t>(bin_pos));
                            const float l = static_cast<float>(pcm[i * 2]);
                            const float r = static_cast<float>(pcm[i * 2 + 1]);
                            double energy = 0.0;
                            if (std::isfinite(l)) {
                                if (l > waveform->positive[bin]) waveform->positive[bin] = l;
                                if (-l > waveform->negative[bin]) waveform->negative[bin] = -l;
                                energy += double(l) * l;
                            }
                            if (std::isfinite(r)) {
                                if (r > waveform->positive[bin]) waveform->positive[bin] = r;
                                if (-r > waveform->negative[bin]) waveform->negative[bin] = -r;
                                energy += double(r) * r;
                            }
                            rms_sum[bin] += energy * 0.5;
                            ++samples_in_bin[bin];
                        }
                    } else {
                        for (size_t i = 0; i < samples; ++i, bin_pos += bin_step) {
                            const size_t bin = bin_pos <= 0.0 ? 0u
                                : std::min(max_bin, static_cast<size_t>(bin_pos));
                            double energy = 0.0;
                            const size_t base = i * channels;
                            for (unsigned channel = 0; channel < channels; ++channel) {
                                const float value = static_cast<float>(pcm[base + channel]);
                                if (!std::isfinite(value)) continue;
                                if (value > waveform->positive[bin]) waveform->positive[bin] = value;
                                if (-value > waveform->negative[bin]) waveform->negative[bin] = -value;
                                energy += double(value) * value;
                            }
                            rms_sum[bin] += energy * inv_channels;
                            ++samples_in_bin[bin];
                        }
                    }
                    time += static_cast<double>(samples) / rate;
                    const double ratio = time / duration;
                    const auto now_tp = std::chrono::steady_clock::now();
                    if (ratio < 0.96 && ratio - last_preview_ratio >= 0.12 &&
                        std::chrono::duration<double, std::milli>(now_tp - last_preview).count() >= 140.0) {
                        auto partial = std::make_shared<TrackWaveform>(*waveform);
                        for (size_t i = 0; i < TrackWaveform::columns; ++i) {
                            if (samples_in_bin[i]) partial->rms[i] = static_cast<float>(
                                std::sqrt(rms_sum[i] / samples_in_bin[i]));
                        }
                        WorkerResult preview_res;
                        preview_res.kind = WorkerResult::Kind::waveform;
                        preview_res.generation = job.generation;
                        preview_res.track_id = job.track.id;
                        preview_res.waveform = std::move(partial);
                        deliver(std::move(preview_res));
                        last_preview = now_tp;
                        last_preview_ratio = ratio;
                    }
                    if (time >= duration * 1.15) break;
                }
                for (size_t i = 0; i < TrackWaveform::columns; ++i) {
                    if (samples_in_bin[i]) waveform->rms[i] = static_cast<float>(
                        std::sqrt(rms_sum[i] / samples_in_bin[i]));
                }
                decoded = !job_abort.is_aborting() && time > .02;
            } catch (...) {
            }
            if (decoded && !job_abort.is_aborting()) {
                preferences::save_cached_waveform(job.track.id, job.track.duration, *waveform);
                {
                    std::lock_guard lock(g_waveform_cache_mutex);
                    g_waveform_cache[job.track.id] = {job.track.duration, waveform};
                    std::erase(g_waveform_cache_lru, job.track.id);
                    g_waveform_cache_lru.push_back(job.track.id);
                    while (g_waveform_cache_lru.size() > 64) {
                        g_waveform_cache.erase(g_waveform_cache_lru.front());
                        g_waveform_cache_lru.pop_front();
                    }
                }
                WorkerResult result;
                result.kind = WorkerResult::Kind::waveform;
                result.generation = job.generation;
                result.track_id = job.track.id;
                result.waveform = std::move(waveform);
                deliver(std::move(result));
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    bool has_art(const std::wstring& key, bool need_high_res) const {
        if (force_art_refresh_keys_.count(key)) return false;
        if (missing_art_.count(key)) return true;
        auto it = g_shared_art.entries.find(key);
        if (it == g_shared_art.entries.end()) return false;
        return !need_high_res || it->second.high_res;
    }

    void store_artwork_lru(const std::wstring& key, Pixels px, bool high_res, bool force_refresh = false) {
        constexpr size_t kHostArtMaxBytes = 240u * 1024u * 1024u;
        const uint64_t hash = hash_pixels_content(px);
        const size_t new_bytes = px.bgra.size();
        auto& map = g_shared_art.entries;
        auto& lru = g_shared_art.lru;
        auto it = map.find(key);
        if (it != map.end()) {
            // Do not downgrade an existing hi-res cover with a lower-res thumb (unless explicitly forced)
            if (!force_refresh && it->second.high_res && !high_res) return;
            // Identical image content: keep existing revision so renderer never flashes or re-fades
            if (it->second.pixels.width == px.width && it->second.pixels.height == px.height &&
                it->second.content_hash == hash) {
                it->second.high_res = it->second.high_res || high_res;
                lru.splice(lru.end(), lru, it->second.lru_it);
                return;
            }
            g_shared_art.bytes -= std::min(g_shared_art.bytes, it->second.pixels.bgra.size());
            lru.erase(it->second.lru_it);
            map.erase(it);
        }
        while ((map.size() >= kHostArtCacheLimit ||
                (g_shared_art.bytes + new_bytes > kHostArtMaxBytes && !map.empty())) &&
               !lru.empty()) {
            auto old = map.find(lru.front());
            if (old != map.end()) {
                g_shared_art.bytes -= std::min(g_shared_art.bytes, old->second.pixels.bgra.size());
                map.erase(old);
            }
            lru.pop_front();
        }
        px.revision = ++g_shared_art.revision;
        g_shared_art.bytes += new_bytes;
        lru.push_back(key);
        auto lru_it = std::prev(lru.end());
        map[key] = {std::move(px), high_res, hash, lru_it};
    }

    void queue_art_request(const std::wstring& key, std::vector<metadb_handle_ptr> handles, int priority, bool want_high_res) {
        if (key.empty() || handles.empty()) return;
        const bool force_refresh = force_art_refresh_keys_.count(key) != 0;
        if (force_refresh && !want_high_res) {
            if (auto it = g_shared_art.entries.find(key); it != g_shared_art.entries.end() && it->second.high_res) {
                want_high_res = true;
            }
        }
        if (has_art(key, want_high_res)) return;
        if (auto pit = pending_art_.find(key); pit != pending_art_.end()) {
            if (pit->second || !want_high_res) return;
            // Upgrade pending low-res thumbnail request to high-res now-playing/hero request
        }
        // Priority tiers:
        // 0 = now playing / detail hero (uncapped)
        // 1 = visible viewport + immediate prefetch rows (generous cap 96)
        // 2 = all sidebar playlists / favorites / queue (pinned, cap 128)
        // 3 = background full-catalog outward preloader (drip-fed under 48 so P0/P1/P2 always stay instant)
        if (priority == 1 && pending_art_.size() >= 96) return;
        if (priority == 2 && pending_art_.size() >= 128) return;
        if (priority >= 3 && pending_art_.size() >= 48) return;

        pending_art_[key] = want_high_res;
        ArtJob job;
        job.priority = priority;
        job.seq = ++art_seq_;
        job.generation = art_generation_.load();
        job.key = key;
        job.handles = std::move(handles);
        job.want_high_res = want_high_res;
        job.force_refresh = force_refresh;
        {
            std::lock_guard lock(art_mutex_);
            art_queue_.push(std::move(job));
        }
        art_wake_.notify_one();
    }

    void prune_stale_art_jobs(uint64_t current_gen) {
        std::vector<std::wstring> dropped;
        std::unordered_map<std::wstring, bool> kept_high_res;
        {
            std::lock_guard lock(art_mutex_);
            std::priority_queue<ArtJob> kept;
            while (!art_queue_.empty()) {
                ArtJob j = art_queue_.top();
                art_queue_.pop();
                if (j.priority == 0 || j.priority == 2 || j.generation == current_gen) {
                    kept_high_res[j.key] = kept_high_res[j.key] || j.want_high_res;
                    kept.push(std::move(j));
                } else {
                    dropped.push_back(std::move(j.key));
                }
            }
            art_queue_ = std::move(kept);
        }
        for (const auto& k : dropped) {
            if (auto it = kept_high_res.find(k); it == kept_high_res.end()) {
                pending_art_.erase(k);
            } else if (auto pit = pending_art_.find(k); pit != pending_art_.end()) {
                pit->second = it->second;
            }
        }
    }

    void request_visible_art(const State& state) {
        RECT bounds{0, 0, 1440, 900};
        float dpi = 96.f;
        if (HWND w = window_.load(std::memory_order_acquire)) {
            GetClientRect(w, &bounds);
            UINT d = GetDpiForWindow(w);
            if (d >= 48) dpi = float(d);
        }
        const float width = std::max(320.f, (bounds.right - bounds.left) * 96.f / dpi);
        const float height = std::max(280.f, (bounds.bottom - bounds.top) * 96.f / dpi);

        const int cf_target_idx = state.albums.empty() ? -1
            : mod_int(static_cast<int>(std::llround(state.cf.target)), static_cast<int>(state.albums.size()));
        const ArtViewportSig sig{
            static_cast<int>(std::lround(width)),
            static_cast<int>(std::lround(height)),
            static_cast<int>(std::lround(dpi)),
            static_cast<int>(state.depth),
            static_cast<int>(state.album_mode),
            state.favorites_view,
            state.lyrics_open,
            state.sidebar_collapsed,
            state.cf_visual_index(),
            cf_target_idx,
            state.detail_album_index,
            static_cast<int>(std::floor(state.grid_scroll / 24.f)),
            static_cast<int>(std::floor(state.playlist_scroll / 24.f)),
            state.albums.size(),
            state.playlists.size(),
            generation_.load(std::memory_order_relaxed),
            art_completed_rev_,
            state.catalog_revision,
            mosaic_scan_rev_,
            force_art_refresh_keys_.size(),
        };
        if (sig == last_art_viewport_sig_) return;
        last_art_viewport_sig_ = sig;

        auto preload_catalog_outward = [&](size_t anchor_index) {
            if (state.albums.empty() || pending_art_.size() >= 48) return;
            const size_t total = state.albums.size();
            const size_t anchor = std::min(anchor_index, total - 1);
            const size_t max_scan = std::min<size_t>(total, 360);
            auto try_enqueue = [&](size_t idx) {
                if (pending_art_.size() >= 48) return;
                const auto& alb = state.albums[idx];
                if (has_art(alb.key, false) || pending_art_.count(alb.key)) return;
                if (auto it = album_handles_.find(alb.key); it != album_handles_.end()) {
                    queue_art_request(alb.key, it->second, 3, false);
                }
            };
            try_enqueue(anchor);
            for (size_t d = 1; d < max_scan && pending_art_.size() < 48; ++d) {
                if (anchor + d < total) try_enqueue(anchor + d);
                if (d <= anchor && pending_art_.size() < 48) try_enqueue(anchor - d);
            }
        };

        if (state.amber_dashboard) {
            const AmberLayout layout = compute_amber_layout(width, height, state);
            size_t preload_anchor = 0;
            if (!state.albums.empty() && !state.lyrics_open) {
                const Album* detail = state.depth == Depth::tracks
                    ? state.detail_album() : nullptr;
                if (detail) {
                    preload_anchor = state.detail_album_index;
                    if (auto it = album_handles_.find(detail->key); it != album_handles_.end())
                        queue_art_request(detail->key, it->second, 0, true);
                } else if (state.album_mode == AlbumMode::grid) {
                    const Rect view = layout.overview;
                    const size_t columns = static_cast<size_t>(std::max(1, layout.overview_columns));
                    const float row_step = amber_overview_row_height(layout);
                    const bool high_res = (row_step - 54.f) * dpi / 96.f > 260.f;
                    const size_t first_row = static_cast<size_t>(std::max(0.f, std::floor(state.grid_scroll / row_step)));
                    const size_t rows = (state.albums.size() + columns - 1) / columns;
                    const size_t vis_rows = static_cast<size_t>(std::ceil(view.h / row_step)) + 1;
                    // Queue visible rows first, plus 1 row above and 2 rows below at P1 so scrolling is immediately ready
                    const size_t pref_first_row = first_row > 0 ? first_row - 1 : 0;
                    const size_t pref_last_row = std::min(rows, first_row + vis_rows + 2);
                    const size_t vis_first = std::min(state.albums.size(), first_row * columns);
                    const size_t vis_last = std::min(state.albums.size(), std::min(rows, first_row + vis_rows) * columns);
                    preload_anchor = std::min(state.albums.size() - 1, (vis_first + vis_last) / 2);
                    for (size_t i = vis_first; i < vis_last; ++i) {
                        const auto& album = state.albums[i];
                        if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                            queue_art_request(album.key, it->second, 1, high_res);
                    }
                    const size_t buf_first = std::min(state.albums.size(), pref_first_row * columns);
                    const size_t buf_last = std::min(state.albums.size(), pref_last_row * columns);
                    for (size_t i = buf_first; i < buf_last; ++i) {
                        if (i >= vis_first && i < vis_last) continue;
                        const auto& album = state.albums[i];
                        if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                            queue_art_request(album.key, it->second, 1, high_res);
                    }
                } else if (state.album_mode == AlbumMode::list) {
                    preload_anchor = 0;
                } else {
                    const int count = static_cast<int>(state.albums.size());
                    const int center = state.cf_visual_index();
                    const int target_center = mod_int(static_cast<int>(std::llround(state.cf.target)), count);
                    preload_anchor = static_cast<size_t>(std::clamp(target_center, 0, count - 1));
                    if (target_center != center) {
                        for (int offset : {0, -1, 1, -2, 2, -3, 3}) {
                            const size_t index = static_cast<size_t>(mod_int(target_center + offset, count));
                            const auto& album = state.albums[index];
                            if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                                queue_art_request(album.key, it->second, 1, std::abs(offset) <= 2);
                        }
                    }
                    for (int offset : {0, -1, 1, -2, 2, -3, 3, -4, 4, -5, 5, -6, 6}) {
                        const size_t index = static_cast<size_t>(mod_int(center + offset, count));
                        const auto& album = state.albums[index];
                        if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                            queue_art_request(album.key, it->second, 1, std::abs(offset) <= 2);
                    }
                }
            }

            if (!state.playlists.empty()) {
                // Queue visible sidebar playlist badges at P1 first, then proactively preload ALL off-screen playlist badges at P2
                const size_t first = !layout.playlist_rows.empty()
                    ? std::min(state.playlists.size(),
                        static_cast<size_t>(std::max(0.f, std::floor(state.playlist_scroll / layout.playlist_step))))
                    : 0u;
                const size_t count = !layout.playlist_rows.empty()
                    ? std::min(state.playlists.size() - first,
                        static_cast<size_t>(std::ceil(layout.playlist_rows.h / layout.playlist_step)) + 4)
                    : std::min<size_t>(state.playlists.size(), 16u);
                for (size_t i = first; i < first + count; ++i) {
                    if (!state.playlists[i].mosaic_keys.empty()) {
                        const auto& key = state.playlists[i].mosaic_keys.front();
                        if (auto it = mosaic_handles_.find(key); it != mosaic_handles_.end())
                            queue_art_request(key, it->second, 2, false);
                    }
                }
                for (size_t i = 0; i < state.playlists.size(); ++i) {
                    if (i >= first && i < first + count) continue;
                    if (!state.playlists[i].mosaic_keys.empty()) {
                        const auto& key = state.playlists[i].mosaic_keys.front();
                        if (auto it = mosaic_handles_.find(key); it != mosaic_handles_.end())
                            queue_art_request(key, it->second, 2, false);
                    }
                }
            }

            // Quietly preload remaining albums in the current playlist in the background so scrolling never hits blank covers
            if (!state.albums.empty() && !state.lyrics_open) {
                preload_catalog_outward(preload_anchor);
            }
            return;
        }

        const Layout layout = compute_layout(width, height, state);
        if (state.albums.empty() || state.lyrics_open) return;
        size_t legacy_anchor = 0;
        if (state.depth == Depth::tracks) {
            legacy_anchor = state.detail_album_index;
            if (const auto* album = state.detail_album()) {
                if (auto it = album_handles_.find(album->key); it != album_handles_.end())
                    queue_art_request(album->key, it->second, 0, true);
            }
        } else if (state.album_mode == AlbumMode::grid) {
            const auto [first, last] = visible_grid_range(state, layout, 2);
            legacy_anchor = std::min(state.albums.size() - 1, (first + last) / 2);
            for (size_t i = first; i < last; ++i) {
                const auto& album = state.albums[i];
                if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                    queue_art_request(album.key, it->second, 1, false);
            }
        } else {
            const int count = static_cast<int>(state.albums.size());
            const int center = state.cf_visual_index();
            legacy_anchor = static_cast<size_t>(std::clamp(center, 0, count - 1));
            for (int offset : {0, -1, 1, -2, 2, -3, 3, -4, 4, -5, 5, -6, 6}) {
                const size_t index = static_cast<size_t>(mod_int(center + offset, count));
                const auto& album = state.albums[index];
                if (auto it = album_handles_.find(album.key); it != album_handles_.end())
                    queue_art_request(album.key, it->second, 1, std::abs(offset) <= 2);
            }
        }
        preload_catalog_outward(legacy_anchor);
    }

    Pixels decode_album_art_worker(const ArtJob& job, IWICImagingFactory* shared_wic) {
        if (abort_.is_aborting()) return {};
        const unsigned target_dim = job.want_high_res ? 1024u : 280u;
        auto decode_folder_cover = [&]() -> Pixels {
            if (abort_.is_aborting() || job.handles.empty()) return {};
            const char* raw_path = nullptr;
            for (const auto& h : job.handles) {
                if (h.is_valid()) {
                    raw_path = h->get_path();
                    break;
                }
            }
            if (!raw_path) return {};
            pfc::string8 local;
            if (!filesystem::g_get_native_path(raw_path, local)) return {};
            auto img_path = find_folder_cover(wide_from_utf8(local.c_str()));
            if (img_path.empty() || abort_.is_aborting()) return {};
            auto bytes = read_binary_file(img_path);
            if (bytes.empty() || abort_.is_aborting()) return {};
            auto pixels = Renderer::decode_image(bytes, target_dim, shared_wic);
            if (pixels.width && pixels.height && !abort_.is_aborting() &&
                (job.force_refresh || !preferences::has_cached_thumb(job.key))) {
                auto jpg = Renderer::encode_jpeg(pixels, 260, shared_wic);
                if (!jpg.empty()) preferences::save_cached_thumb(job.key, jpg);
            }
            return pixels;
        };

        // 1. Instant portable disk thumbnail cache hit (for thumbs / grid / mosaics)
        if (!job.want_high_res && !job.force_refresh) {
            auto cached = preferences::load_cached_thumb(job.key);
            if (!cached.empty()) {
                auto px = Renderer::decode_image(cached, 280, shared_wic);
                if (px.width && px.height) return px;
            }
        }

        static const GUID kArtIds[3] = {
            album_art_ids::cover_front,
            album_art_ids::disc,
            album_art_ids::artist,
        };

        // 2. foobar2000 native album_art_manager_v2 batched across up to 3 handles in a single SDK open() call
        const bool is_pinned = (job.priority == 0 || job.priority == 2);
        struct ArtAbort : abort_callback {
            abort_callback& host_abort;
            const std::atomic<uint64_t>& live_gen;
            uint64_t job_gen;
            bool pinned;
            ArtAbort(abort_callback& a, const std::atomic<uint64_t>& g, uint64_t jg, bool p)
                : host_abort(a), live_gen(g), job_gen(jg), pinned(p) {}
            bool is_aborting() const override {
                return host_abort.is_aborting() || (!pinned && job_gen != live_gen.load(std::memory_order_relaxed));
            }
            abort_callback_event get_abort_event() const override { return host_abort.get_abort_event(); }
        } art_abort(abort_, art_generation_, job.generation, is_pinned);
        if (!art_abort.is_aborting() && !job.handles.empty()) {
            try {
                metadb_handle_list list;
                for (const auto& handle : job.handles) {
                    if (handle.is_valid()) list.add_item(handle);
                }
                if (list.get_count() > 0) {
                    pfc::list_t<GUID> ids;
                    for (const auto& id : kArtIds) ids.add_item(id);
                    auto art_mgr = album_art_manager_v2::tryGet();
                    if (!art_mgr.is_valid()) return {};
                    auto extractor = art_mgr->open(list, ids, art_abort);
                    if (!extractor.is_valid()) return {};
                    for (const auto& id : kArtIds) {
                        if (art_abort.is_aborting()) return {};
                        try {
                            auto data = extractor->query(id, art_abort);
                            if (data.is_valid() && data->get_size() > 0) {
                                auto px = Renderer::decode_image(
                                    {static_cast<const uint8_t*>(data->get_ptr()), data->get_size()}, target_dim, shared_wic);
                                if (px.width && px.height) {
                                    if (!abort_.is_aborting() && (job.force_refresh || !preferences::has_cached_thumb(job.key))) {
                                        auto jpg = Renderer::encode_jpeg(px, 260, shared_wic);
                                        if (!jpg.empty()) preferences::save_cached_thumb(job.key, jpg);
                                    }
                                    return px;
                                }
                            }
                        } catch (const exception_album_art_not_found&) {
                        }
                    }
                }
            } catch (const exception_aborted&) {
                return {};
            } catch (...) {
            }
        }
        if (art_abort.is_aborting()) return {};

        // 3. Fallback: scan sibling folder artwork (cover/folder/front/album/scan .jpg/.png/.webp)
        return decode_folder_cover();
    }

    void enqueue_meta(std::function<void()> fn, bool priority = false) {
        {
            std::lock_guard lock(meta_mutex_);
            if (priority) meta_jobs_.push_front(std::move(fn));
            else meta_jobs_.push_back(std::move(fn));
        }
        meta_wake_.notify_one();
    }

    void post_notify() const {
        if (HWND w = window_.load(std::memory_order_acquire)) {
            PostMessageW(w, kHostNotifyMessage, 0, 0);
        }
    }

    void deliver(WorkerResult r) {
        bool notify = false;
        {
            std::lock_guard lock(result_mutex_);
            notify = results_.empty();
            results_.push_back(std::move(r));
        }
        if (notify) post_notify();
    }

    void meta_loop(std::stop_token stop) {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (!stop.stop_requested()) {
            std::function<void()> job;
            {
                std::unique_lock lock(meta_mutex_);
                meta_wake_.wait(lock, stop, [this] { return !meta_jobs_.empty(); });
                if (stop.stop_requested()) break;
                job = std::move(meta_jobs_.front());
                meta_jobs_.pop_front();
            }
            try {
                job();
            } catch (...) {
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
    }

    void art_loop(std::stop_token stop) {
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        Microsoft::WRL::ComPtr<IWICImagingFactory> thread_wic;
        if (SUCCEEDED(com)) {
            (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&thread_wic));
        }
        while (!stop.stop_requested()) {
            ArtJob job;
            {
                std::unique_lock lock(art_mutex_);
                art_wake_.wait(lock, stop, [this] { return !art_queue_.empty(); });
                if (stop.stop_requested()) break;
                job = art_queue_.top();
                art_queue_.pop();
            }
            WorkerResult r;
            r.kind = WorkerResult::Kind::artwork;
            r.generation = job.generation;
            r.key = job.key;
            r.high_res = job.want_high_res;
            r.pin_art = (job.priority == 0 || job.priority == 2);
            r.force_refresh = job.force_refresh;
            try {
                if (abort_.is_aborting() || (!r.pin_art && job.generation != art_generation_.load())) {
                    r.aborted = true;
                } else {
                    r.pixels = decode_album_art_worker(job, thread_wic.Get());
                    if (abort_.is_aborting() || (!r.pin_art && job.generation != art_generation_.load())) {
                        r.aborted = true;
                        r.pixels = {};
                    }
                }
            } catch (...) {
                r.aborted = true;
                r.pixels = {};
            }
            deliver(std::move(r));
        }
        thread_wic.Reset();
        if (SUCCEEDED(com)) CoUninitialize();
    }

    void notify_dirty(bool catalog = true) {
        playlists_dirty_ = true;
        if (catalog) catalog_dirty_ = true;
        post_notify();
    }

    bool is_random_playback_order(size_t order) const {
        if (order >= 3 && order <= 6) return true;
        if (!pm_.is_valid() || order >= pm_->playback_order_get_count()) return false;
        const char* raw = pm_->playback_order_get_name(order);
        if (!raw) return false;
        std::string lower(raw);
        for (char& ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return lower.find("random") != std::string::npos || lower.find("shuffle") != std::string::npos;
    }

    PlayHistoryItem current_playing_history_item(metadb_handle_ptr handle) {
        PlayHistoryItem item{};
        if (!handle.is_valid()) return item;
        item.track_id = media_id(handle->get_path(), handle->get_subsong_index());
        if (pm_.is_valid() && pm5_.is_valid()) {
            size_t pl = 0, idx = 0;
            if (pm_->get_playing_item_location(&pl, &idx) && pl < pm_->get_playlist_count()) {
                item.playlist_id = guid_to_string(pm5_->playlist_get_guid(pl));
                item.item_index = idx;
            }
        }
        return item;
    }

    bool resolve_history_location(const PlayHistoryItem& target, size_t& out_pl, size_t& out_idx) {
        if (target.empty() || !pm_.is_valid() || !pm5_.is_valid()) return false;
        const size_t pl_count = pm_->get_playlist_count();
        auto match_in_playlist = [&](size_t pl, size_t hint_idx) -> bool {
            const size_t count = pm_->playlist_get_item_count(pl);
            if (hint_idx < count) {
                metadb_handle_ptr h = pm_->playlist_get_item_handle(pl, hint_idx);
                if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == target.track_id) {
                    out_pl = pl;
                    out_idx = hint_idx;
                    return true;
                }
            }
            for (size_t i = 0; i < count; ++i) {
                metadb_handle_ptr h = pm_->playlist_get_item_handle(pl, i);
                if (h.is_valid() && media_id(h->get_path(), h->get_subsong_index()) == target.track_id) {
                    out_pl = pl;
                    out_idx = i;
                    return true;
                }
            }
            return false;
        };
        if (!target.playlist_id.empty()) {
            for (size_t pl = 0; pl < pl_count; ++pl) {
                if (guid_to_string(pm5_->playlist_get_guid(pl)) == target.playlist_id) {
                    if (match_in_playlist(pl, target.item_index)) return true;
                    break;
                }
            }
        }
        for (size_t pl = 0; pl < pl_count; ++pl) {
            if (match_in_playlist(pl, SIZE_MAX)) return true;
        }
        return false;
    }

    // play_callback_impl_base overrides
    void on_playback_new_track(metadb_handle_ptr handle) override {
        if (handle.is_valid() && ensure_core_services()) {
            play_history_.on_track_started(current_playing_history_item(handle));
        }
        playback_dirty_ = true;
        new_track_event_ = true;
        paused_pos_ = -1.0;
        playlists_dirty_ = true;
        cached_playing_pl_ = SIZE_MAX;
        post_notify();
    }
    void on_playback_pause(bool p) override {
        if (p) {
            auto pc = pc_.is_valid() ? pc_ : playback_control::tryGet();
            paused_pos_ = pc.is_valid() ? pc->playback_get_position() : -1.0;
        } else {
            paused_pos_ = -1.0;
        }
        playlists_dirty_ = true;
        post_notify();
    }
    void on_playback_seek(double p) override {
        paused_pos_ = p;
        post_notify();
    }
    void on_playback_stop(play_control::t_stop_reason) override {
        play_history_.pending_nav = PlaybackHistory::PendingNav::none;
        play_history_.pending_target_id.clear();
        playback_dirty_ = true;
        new_track_event_ = false;
        paused_pos_ = -1.0;
        playlists_dirty_ = true;
        cached_playing_pl_ = SIZE_MAX;
        post_notify();
    }
    void on_playback_edited(metadb_handle_ptr) override {
        playback_dirty_ = true;
        notify_dirty(false);
    }
    void on_playback_dynamic_info(const file_info& info) override {
        int64_t raw = info.info_get_bitrate_vbr();
        if (raw <= 0) raw = info.info_get_bitrate();
        const auto br = static_cast<unsigned>(std::max<int64_t>(0, raw));
        if (br > 0 && br != dynamic_bitrate_) {
            dynamic_bitrate_ = br;
            dynamic_bitrate_dirty_ = true;
        }
    }
    static void CALLBACK debounce_timer_proc(HWND hwnd, UINT, UINT_PTR id, DWORD) {
        KillTimer(hwnd, id);
        std::lock_guard lock(g_active_hosts_mutex);
        for (auto* h : g_active_hosts) {
            if (h && h->window_.load(std::memory_order_acquire) == hwnd) {
                h->post_notify();
                break;
            }
        }
    }

    void on_playback_dynamic_info_track(const file_info& info) override {
        const std::wstring dt = meta_field(info, "TITLE");
        const std::wstring da = meta_field(info, "ARTIST");
        const std::wstring dal = meta_field(info, "ALBUM");
        if (!dt.empty()) dynamic_stream_title_ = dt;
        if (!da.empty()) dynamic_stream_artist_ = da;
        if (!dal.empty()) dynamic_stream_album_ = dal;
        playback_dirty_ = true;
        post_notify();
    }
    void on_volume_change(float) override {
        post_notify();
    }

    // playlist_callback_impl_base overrides
    void items_changed(size_t idx) {
        if (std::any_of(queue_entries_.begin(), queue_entries_.end(), [&](const auto& row) { return row.item.m_playlist == idx; }))
            queue_changes_ |= queue_sources_changed;
        ++all_playlists_rev_;
        if (idx == active_pl_index_) {
            ++playlist_edit_revision_;
            catalog_debounce_until_ = 0;
        }
        playlist_scan_signature_.clear();
        notify_dirty(idx == active_pl_index_);
    }
    void on_items_added(size_t idx, size_t, metadb_handle_list_cref, const bit_array&) override {
        items_changed(idx);
    }
    void on_items_removed(size_t idx, const bit_array&, size_t, size_t) override {
        items_changed(idx);
    }
    void on_items_reordered(size_t idx, const size_t*, size_t) override {
        if (!internal_reorder_guard_ && idx == active_pl_index_) {
            clear_sort_on_albums_ = true;
            manual_track_order_albums_.clear();
        }
        items_changed(idx);
    }
    void on_items_modified(size_t idx, const bit_array&) override {
        const size_t fav_pl = find_or_create_favorites_playlist(false);
        if (idx == fav_pl) favorites_dirty_ = true;
        if (idx == active_pl_index_) {
            // Avoid nuking playlist_scan_signature_, missing_art_, active lightbox gallery,
            // or unrelated waveform cache entries when plugins (e.g. foo_playcount / ReplayGain)
            // update single-track tags during playback.
            track_album_key_cache_.clear();
            catalog_debounce_until_ = GetTickCount64() + 180ull;
            notify_dirty(true);
        } else if (idx == fav_pl) {
            notify_dirty(false);
        }
    }
    void on_items_replaced(size_t idx, const bit_array&, const pfc::list_base_const_t<playlist_callback::t_on_items_replaced_entry>&) override {
        missing_art_.clear();
        metadata_load_attempted_.clear();
        track_album_key_cache_.clear();
        {
            std::lock_guard lock(g_waveform_cache_mutex);
            g_waveform_cache.clear();
            g_waveform_cache_lru.clear();
        }
        items_changed(idx);
    }
    void on_playlist_activate(size_t, size_t) override {
        // Keep Amber's browsed playlist independent of external or cursor-follows-playback activations,
        // and never bump playlist_edit_revision_ since activation does not modify playlist contents.
    }
    void on_playlist_created(size_t idx, const char*, size_t) override {
        if (active_pl_index_ != pfc::infinite_size && idx <= active_pl_index_) ++active_pl_index_;
        queue_changes_ |= queue_sources_changed;
        ++all_playlists_rev_;
        cached_playing_pl_ = SIZE_MAX;
        playlists_dirty_ = true;
        post_notify();
    }
    void on_playback_order_changed(size_t) override {
        cached_order_index_ = SIZE_MAX;
        post_notify();
    }
    void on_playlist_renamed(size_t, const char*, size_t) override { ++all_playlists_rev_; playlists_dirty_ = true; post_notify(); }
    void on_playlists_removed(const bit_array& mask, size_t old_count, size_t new_count) override {
        queue_changes_ |= queue_sources_changed;
        ++all_playlists_rev_;
        ++playlist_edit_revision_;
        catalog_debounce_until_ = 0;
        if (active_pl_index_ < old_count) {
            if (mask.get(active_pl_index_)) {
                active_pl_index_ = new_count > 0 ? std::min(active_pl_index_, new_count - 1) : pfc::infinite_size;
            } else {
                size_t removed_before = 0;
                for (size_t i = 0; i < active_pl_index_; ++i) {
                    if (mask.get(i)) ++removed_before;
                }
                active_pl_index_ -= removed_before;
            }
        }
        cached_playing_pl_ = SIZE_MAX;
        notify_dirty(true);
    }
    void on_playlists_reorder(const size_t* order, size_t count) override {
        queue_changes_ |= queue_sources_changed;
        if (active_pl_index_ < count) active_pl_index_ = pfc::permutation_find_reverse(order, count, active_pl_index_);
        cached_playing_pl_ = SIZE_MAX;
        playlists_dirty_ = true;
        post_notify();
    }

    struct ArtViewportSig {
        int width = 0, height = 0, dpi = 0;
        int depth = -1, album_mode = -1;
        bool favorites_view = false, lyrics_open = false, sidebar_collapsed = false;
        int cf_index = -1;
        int cf_target_index = -1;
        size_t detail_index = 0;
        int grid_bucket = 0, pl_bucket = 0;
        size_t album_count = 0, pl_count = 0;
        uint64_t gen = 0, art_rev = 0, catalog_rev = 0, mosaic_rev = 0;
        size_t force_keys = 0;
        bool operator==(const ArtViewportSig&) const = default;
    };

    std::atomic<HWND> window_{nullptr};
    ESLyricBridge eslyric_;
    bool lyric_local_pending_ = false;
    bool lyric_manual_ = false;
    bool lyric_from_eslyric_ = false;
    bool online_lyric_manual_notice_ = false;
    double lyric_search_remaining_ = 0.0;
    double lyric_online_fallback_delay_ = 0.0;
    std::filesystem::path profile_root_;
    size_t active_pl_index_ = pfc::infinite_size;
    uint64_t playlist_edit_revision_ = 0;
    uint64_t catalog_edit_revision_ = 0;
    size_t cached_playing_pl_ = SIZE_MAX;
    std::string cached_playing_pl_guid_;
    size_t cached_order_index_ = SIZE_MAX;
    std::wstring cached_order_name_;
    bool cached_output_valid_ = false;
    GUID cached_output_guid_{};
    GUID cached_device_guid_{};
    std::wstring cached_output_device_name_;
    uint64_t art_completed_rev_ = 0;
    uint64_t mosaic_scan_rev_ = 0;
    ArtViewportSig last_art_viewport_sig_{};
    std::string pending_locate_;
    PlaybackLocate pending_locate_mode_ = PlaybackLocate::preserve_view;
    std::unordered_map<std::string, std::wstring> track_album_key_cache_;
    bool restore_browse_pending_ = true;
    uint64_t browse_rev_at_switch_ = 0;
    bool restore_sidebar_pending_ = true;
    bool startup_view_pending_ = true;
    bool catalog_dirty_ = true;
    bool playlists_dirty_ = true;
    bool playback_dirty_ = true;
    bool waveform_enabled_ = false;
    bool queue_dirty_ = true;
    bool artwork_refresh_pending_ = false;
    double paused_pos_ = -1.0;
    double audio_sample_elapsed_ = 0.0;
    double config_poll_elapsed_ = 0.0;
    bool config_polled_once_ = false;
    uint64_t pref_rev_ = 0;
    uint64_t fav_rev_ = 0;
    uint64_t art_seq_ = 0;
    uint64_t shuffle_nonce_ = 0;
    std::string waveform_requested_id_;
    std::shared_ptr<abort_callback_impl> active_waveform_abort_;
    std::shared_ptr<OnlineLyricCancel> active_online_lyric_cancel_;
    std::unordered_set<std::wstring> manual_track_order_albums_;
    bool clear_sort_on_albums_ = false;
    bool internal_reorder_guard_ = false;
    audio_chunk_fast_impl pcm_chunk_;
    audio_chunk_fast_impl spectrum_chunk_;
    std::atomic<uint64_t> generation_{0};
    std::atomic<uint64_t> pl_scan_gen_{0};
    std::atomic<uint64_t> lyric_gen_{0};
    std::atomic<uint64_t> online_lyric_gen_{0};
    std::atomic<uint64_t> art_generation_{0};
    std::string last_art_pl_guid_;
    ULONGLONG catalog_debounce_until_ = 0;
    std::wstring dynamic_stream_title_;
    std::wstring dynamic_stream_artist_;
    std::wstring dynamic_stream_album_;
    std::atomic<uint64_t> waveform_gen_{0};
    std::atomic<bool> metadata_load_pending_{false};
    std::unordered_set<std::string> metadata_load_attempted_;
    std::string last_now_id_;
    size_t last_now_item_index_ = SIZE_MAX;
    std::string last_now_playlist_id_;
    PlaybackHistory play_history_;
    bool new_track_event_ = false;
    bool pending_cf_playback_sync_ = false;
    uint64_t pending_cf_sync_browse_rev_ = 0;
    std::vector<TrackedQueueEntry> queue_entries_;
    size_t queue_entry_sequence_ = 0;
    unsigned queue_changes_ = queue_sources_changed;
    uint64_t queue_advance_revision_ = 0;
    bool initial_cf_centered_ = false;
    metadb_handle_ptr now_handle_;
    std::wstring now_album_key_;
    std::wstring now_track_path_;
    std::wstring now_primary_artist_;

    service_ptr_t<playback_control> pc_;
    service_ptr_t<playback_control_v3> pc3_;
    service_ptr_t<playlist_manager> pm_;
    service_ptr_t<playlist_manager_v5> pm5_;

    std::unordered_map<std::string, metadb_handle_ptr> handles_;
    std::vector<metadb_handle_ptr> favorite_handles_;
    ui_selection_holder::ptr ui_selection_;
    std::optional<uint64_t> published_track_selection_;
    std::unordered_map<std::wstring, std::vector<metadb_handle_ptr>> album_handles_;
    std::unordered_map<std::wstring, std::vector<metadb_handle_ptr>> mosaic_handles_;
    std::string playlist_scan_signature_;

    std::unordered_map<std::wstring, bool> pending_art_;
    std::unordered_set<std::wstring> force_art_refresh_keys_;
    std::unordered_set<std::wstring> missing_art_;
    mutable std::wstring lightbox_gallery_key_;
    mutable std::vector<Pixels> lightbox_gallery_;
    mutable std::atomic<uint64_t> lightbox_gen_{0};
    std::shared_ptr<std::atomic<bool>> prune_cancel_ = std::make_shared<std::atomic<bool>>(false);
    t_replaygain_config::t_processing_mode last_rg_processing_mode_ = t_replaygain_config::processing_mode_gain;
    bool favorites_dirty_ = true;
    unsigned dynamic_bitrate_ = 0;
    bool dynamic_bitrate_dirty_ = false;
    uint64_t all_playlists_rev_ = 1;
    uint64_t fav_full_scan_pl_rev_ = 0;
    uint64_t fav_full_scan_fav_rev_ = 0;

    abort_callback_impl abort_;
    service_ptr_t<visualisation_stream> visual_stream_;

    std::mutex meta_mutex_;
    std::condition_variable_any meta_wake_;
    std::deque<std::function<void()>> meta_jobs_;

    std::mutex art_mutex_;
    std::condition_variable_any art_wake_;
    std::priority_queue<ArtJob> art_queue_;

    std::mutex result_mutex_;
    std::deque<WorkerResult> results_;

    std::shared_ptr<int> lifetime_ = std::make_shared<int>(0);
    std::jthread meta_worker_;
    std::mutex waveform_mutex_;
    std::condition_variable_any waveform_wake_;
    std::deque<WaveformJob> waveform_jobs_;
    struct OnlineLyricJob {
        uint64_t generation = 0;
        std::string track_id;
        std::wstring title;
        std::wstring artist;
        std::wstring album;
        double duration = 0.0;
        std::string cache_key;
    };
    struct OnlineLyricCacheEntry {
        std::wstring raw_text;
        std::wstring source;
        ULONGLONG miss_expire_ms = 0;
        std::list<std::string>::iterator lru_it;
    };
    std::mutex online_lyric_mutex_;
    std::list<std::string> online_lyric_cache_lru_;
    std::unordered_map<std::string, OnlineLyricCacheEntry> online_lyric_cache_;
    std::condition_variable_any online_lyric_wake_;
    std::optional<OnlineLyricJob> pending_online_lyric_;
    std::jthread online_lyric_worker_;
    std::jthread waveform_worker_;
    std::array<std::jthread, 3> art_workers_;
};

void AmberQueueCallback::on_changed(t_change_origin origin) {
    std::lock_guard lock(g_active_hosts_mutex);
    for (auto* h : g_active_hosts) {
        if (h) h->mark_queue_dirty(origin);
    }
}

} // namespace

std::unique_ptr<Host> make_foobar_host() {
    return std::make_unique<FoobarHost>();
}

} // namespace amber
