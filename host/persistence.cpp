#include <foobar2000/SDK/foobar2000.h>

#include "persistence.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace amber::preferences {
namespace {

std::mutex g_mutex;
bool g_loaded = false;
std::set<std::string> g_favorites;
std::unordered_set<std::string> g_favorites_lookup;
std::map<std::string, std::string> g_lyrics;
std::map<std::string, int> g_offsets;
std::map<std::string, BrowsePosition> g_browsing;
std::string g_last_playlist;
bool g_sidebar_collapsed = false;
bool g_lyrics_visible = true;
bool g_show_time_remaining = false;
AlbumMode g_album_mode = AlbumMode::grid;
ArtifactMode g_artifact_mode = ArtifactMode::vinyl;
ThemeId g_theme = ThemeId::graphite_silver;
LayoutDensity g_density = LayoutDensity::comfortable;
uint16_t g_list_columns = kListColDefault;
int g_lyric_font_size = 38;
int g_focus_lyric_font_size = 38;
std::string g_lyric_font_family;
std::atomic<uint64_t> g_revision{1};
std::atomic<uint64_t> g_favorites_revision{1};
std::atomic<uint64_t> g_tmp_seq{0};
std::mutex g_notify_mutex;
std::vector<HWND> g_notify_windows;

void broadcast_options_changed() {
    std::vector<HWND> targets;
    {
        std::lock_guard lock(g_notify_mutex);
        std::erase_if(g_notify_windows, [](HWND w) { return !w || !IsWindow(w); });
        targets = g_notify_windows;
    }
    constexpr UINT kNotifyMsg = WM_APP + 101;
    for (HWND w : targets) {
        if (w && IsWindow(w)) PostMessageW(w, kNotifyMsg, 0, 0);
    }
}

std::filesystem::path unique_tmp_path(const std::filesystem::path& dst) {
    auto tmp = dst;
    tmp += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(g_tmp_seq.fetch_add(1, std::memory_order_relaxed) + 1);
    return tmp;
}

std::wstring utf8_to_wide_pref(std::string_view input) {
    if (input.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8_pref(std::wstring_view input) {
    if (input.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), len, nullptr, nullptr);
    return out;
}

void append_utf8_cp(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

bool hex_quad(std::string_view sv, size_t pos, uint32_t& out) {
    if (pos + 4 > sv.size()) return false;
    uint32_t v = 0;
    for (size_t k = 0; k < 4; ++k) {
        char ch = sv[pos + k];
        v <<= 4;
        if (ch >= '0' && ch <= '9') v |= static_cast<uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') v |= static_cast<uint32_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') v |= static_cast<uint32_t>(ch - 'A' + 10);
        else return false;
    }
    out = v;
    return true;
}

void skip_json_ws(std::string_view sv, size_t& i) {
    while (i < sv.size()) {
        char c = sv[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++i;
        else break;
    }
}

bool parse_json_string(std::string_view sv, size_t& i, std::string& out) {
    skip_json_ws(sv, i);
    if (i >= sv.size() || sv[i] != '"') return false;
    ++i;
    out.clear();
    while (i < sv.size()) {
        char c = sv[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= sv.size()) return false;
            char esc = sv[i++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!hex_quad(sv, i, cp)) return false;
                i += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu && i + 6 <= sv.size() && sv[i] == '\\' && sv[i + 1] == 'u') {
                    uint32_t lo = 0;
                    if (hex_quad(sv, i + 2, lo) && lo >= 0xDC00u && lo <= 0xDFFFu) {
                        i += 6;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
                    }
                }
                if (cp >= 0xD800u && cp <= 0xDFFFu) return false;
                append_utf8_cp(out, cp);
                break;
            }
            default:
                out.push_back(esc);
                break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool parse_json_bool(std::string_view sv, size_t& i, bool& out) {
    skip_json_ws(sv, i);
    if (sv.substr(i).starts_with("true")) {
        i += 4;
        out = true;
        return true;
    }
    if (sv.substr(i).starts_with("false")) {
        i += 5;
        out = false;
        return true;
    }
    return false;
}

bool parse_json_int(std::string_view sv, size_t& i, int& out) {
    skip_json_ws(sv, i);
    size_t start = i;
    if (i < sv.size() && sv[i] == '-') ++i;
    size_t digits = 0;
    while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
        ++i;
        ++digits;
    }
    if (digits == 0) {
        i = start;
        return false;
    }
    try {
        out = std::stoi(std::string(sv.substr(start, i - start)));
        return true;
    } catch (...) {
        return false;
    }
}

bool skip_json_value(std::string_view sv, size_t& i) {
    skip_json_ws(sv, i);
    if (i >= sv.size()) return false;
    char c = sv[i];
    if (c == '"') {
        std::string tmp;
        return parse_json_string(sv, i, tmp);
    }
    if (c == '{' || c == '[') {
        std::vector<char> stack;
        stack.reserve(16);
        while (i < sv.size()) {
            char cur = sv[i];
            if (cur == '"') {
                std::string tmp;
                if (!parse_json_string(sv, i, tmp)) return false;
                continue;
            }
            if (cur == '{' || cur == '[') {
                if (stack.size() >= 64) return false;
                stack.push_back(cur == '{' ? '}' : ']');
            } else if (cur == '}' || cur == ']') {
                if (stack.empty() || stack.back() != cur) return false;
                stack.pop_back();
                ++i;
                if (stack.empty()) return true;
                continue;
            }
            ++i;
        }
        return false;
    }
    const size_t start = i;
    while (i < sv.size()) {
        char cur = sv[i];
        if (cur == ',' || cur == '}' || cur == ']' || cur == ' ' || cur == '\t' || cur == '\r' || cur == '\n') break;
        ++i;
    }
    return i > start && i < sv.size();
}

std::string json_escape(std::string_view input) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) {
            out += "\\u00";
            out.push_back(kHex[(c >> 4) & 0x0Fu]);
            out.push_back(kHex[c & 0x0Fu]);
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

template <typename Reader>
bool read_object(std::string_view sv, size_t& i, Reader read) {
    skip_json_ws(sv, i);
    if (i >= sv.size() || sv[i++] != '{') return false;
    skip_json_ws(sv, i);
    if (i < sv.size() && sv[i] == '}') { ++i; return true; }
    while (i < sv.size()) {
        std::string key;
        if (!parse_json_string(sv, i, key)) return false;
        skip_json_ws(sv, i);
        if (i >= sv.size() || sv[i++] != ':' || !read(key)) return false;
        skip_json_ws(sv, i);
        if (i < sv.size() && sv[i] == '}') { ++i; return true; }
        if (i >= sv.size() || sv[i++] != ',') return false;
    }
    return false;
}

std::string fnv1a_hex(std::string_view value) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : value) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char buf[17]{};
    snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(hash));
    return buf;
}

std::string ascii_lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    }
    return s;
}

std::string normalize_slashes(std::string s) {
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    return s;
}

std::filesystem::path utf8_to_path(std::string_view utf8) {
    return std::filesystem::path(reinterpret_cast<const char8_t*>(utf8.data()),
                                 reinterpret_cast<const char8_t*>(utf8.data() + utf8.size()));
}

std::string path_to_utf8(const std::filesystem::path& p) {
    auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

struct CachedRoots {
    std::filesystem::path profile_dir;
    std::string profile_prefix;        // normalized with trailing '/'
    std::string profile_prefix_lower;
    std::string portable_prefix;       // normalized with trailing '/'
    std::string portable_prefix_lower;
};

CachedRoots compute_roots(const std::filesystem::path& known_dir) {
    CachedRoots r;
    if (known_dir.empty()) return r;
    r.profile_dir = known_dir;
    auto pr = normalize_slashes(path_to_utf8(known_dir.parent_path()));
    if (!pr.empty() && pr.back() != '/') pr.push_back('/');
    auto port = normalize_slashes(path_to_utf8(known_dir.parent_path().parent_path()));
    if (!port.empty() && port.back() != '/') port.push_back('/');
    r.profile_prefix = pr;
    r.profile_prefix_lower = ascii_lower(pr);
    r.portable_prefix = port;
    r.portable_prefix_lower = ascii_lower(port);
    return r;
}

CachedRoots default_roots() {
    static std::mutex roots_mutex;
    static CachedRoots cached;
    static bool initialized = false;
    {
        std::lock_guard lock(roots_mutex);
        if (initialized) return cached;
    }
    auto dir = profile_dir();
    if (dir.empty()) return {};
    CachedRoots computed = compute_roots(dir);
    std::lock_guard lock(roots_mutex);
    if (!initialized) {
        cached = std::move(computed);
        initialized = true;
    }
    return cached;
}

// Pure in-memory lexical portable key conversion (zero filesystem syscalls).
std::string canonical_portable_key(std::string_view track_id, const std::filesystem::path& known_dir = {}) {
    if (track_id.empty()) return {};
    if (track_id.starts_with("portable:") || track_id.starts_with("profile:")) {
        return normalize_slashes(std::string(track_id));
    }
    size_t hash_pos = track_id.rfind('#');
    std::string path_str = hash_pos == std::string::npos ? std::string(track_id) : std::string(track_id.substr(0, hash_pos));
    std::string subsong_str = hash_pos == std::string::npos ? "0" : std::string(track_id.substr(hash_pos + 1));

    if (path_str.starts_with("file://")) {
        path_str = path_str.substr(7);
        // Strip leading single '/' only before drive-letter paths (like /X/...) while preserving UNC paths.
        if (path_str.size() >= 3 && path_str[0] == '/' && path_str[2] == ':') {
            path_str.erase(path_str.begin());
        }
    }
    path_str = normalize_slashes(std::move(path_str));
    if (path_str.size() >= 2 && path_str[1] == ':') {
        if (path_str[0] >= 'a' && path_str[0] <= 'z') path_str[0] = static_cast<char>(path_str[0] - ('a' - 'A'));
    }

    const CachedRoots roots = known_dir.empty() ? default_roots() : compute_roots(known_dir);
    if (!roots.profile_prefix_lower.empty()) {
        const std::string lower_path = ascii_lower(path_str);
        if (lower_path.starts_with(roots.profile_prefix_lower) && path_str.size() > roots.profile_prefix_lower.size()) {
            return "profile:" + path_str.substr(roots.profile_prefix_lower.size()) + "#" + subsong_str;
        }
        if (!roots.portable_prefix_lower.empty() &&
            lower_path.starts_with(roots.portable_prefix_lower) && path_str.size() > roots.portable_prefix_lower.size()) {
            return "portable:" + path_str.substr(roots.portable_prefix_lower.size()) + "#" + subsong_str;
        }
    }
    return path_str + "#" + subsong_str;
}

void rebuild_favorites_lookup_locked() {
    g_favorites_lookup.clear();
    g_favorites_lookup.reserve(g_favorites.size() * 2 + 8);
    for (const auto& entry : g_favorites) {
        if (entry.empty()) continue;
        g_favorites_lookup.insert(ascii_lower(normalize_slashes(entry)));
        const std::string canon = canonical_portable_key(entry);
        if (!canon.empty()) g_favorites_lookup.insert(ascii_lower(canon));
    }
}

std::string migrate_old_key(std::string_view old_key, const std::filesystem::path& known_dir = {}) {
    if (old_key.starts_with("portable:") || old_key.starts_with("profile:")) {
        return normalize_slashes(std::string(old_key));
    }
    std::string norm = canonical_portable_key(old_key, known_dir);
    if (norm.starts_with("portable:") || norm.starts_with("profile:")) {
        return norm;
    }
    size_t hash_pos = old_key.rfind('#');
    std::string path_part = hash_pos == std::string::npos ? std::string(old_key) : std::string(old_key.substr(0, hash_pos));
    std::string sub_part = hash_pos == std::string::npos ? "0" : std::string(old_key.substr(hash_pos + 1));
    path_part = normalize_slashes(path_part);

    auto pdir = known_dir.empty() ? profile_dir() : known_dir;
    if (!pdir.empty()) {
        auto portable_root = pdir.parent_path().parent_path();
        const std::string lower_part = ascii_lower(path_part);
        size_t m_pos = lower_part.find("/music/");
        if (m_pos != std::string::npos) {
            static std::mutex s_music_probe_mutex;
            static std::filesystem::path s_last_root;
            static bool s_root_has_music = false;
            bool root_has_music = false;
            {
                std::lock_guard probe_lock(s_music_probe_mutex);
                if (s_last_root != portable_root) {
                    s_last_root = portable_root;
                    std::error_code dir_ec;
                    s_root_has_music = std::filesystem::is_directory(portable_root / "music", dir_ec);
                }
                root_has_music = s_root_has_music;
            }
            if (root_has_music) {
                while (m_pos != std::string::npos) {
                    std::string sub = path_part.substr(m_pos + 1);
                    std::error_code ec;
                    if (std::filesystem::exists(portable_root / utf8_to_path(sub), ec)) {
                        return "portable:" + sub + "#" + sub_part;
                    }
                    m_pos = lower_part.find("/music/", m_pos + 7);
                }
            }
        }
    }
    return norm;
}

struct PreferenceSnapshot {
    std::filesystem::path dir;
    bool sidebar_collapsed = false;
    bool lyrics_visible = true;
    bool show_time_remaining = false;
    AlbumMode album_mode = AlbumMode::grid;
    ArtifactMode artifact_mode = ArtifactMode::vinyl;
    ThemeId theme = ThemeId::graphite_silver;
    LayoutDensity density = LayoutDensity::comfortable;
    uint16_t list_columns = kListColDefault;
    int lyric_font_size = 38;
    int focus_lyric_font_size = 38;
    std::string lyric_font_family;
    std::set<std::string> favorites;
    std::map<std::string, std::string> lyrics;
    std::map<std::string, int> offsets;
    std::map<std::string, BrowsePosition> browsing;
    std::string last_playlist;
    uint64_t sequence = 0;
};

bool parse_snapshot(std::string_view data, PreferenceSnapshot& snapshot);

std::optional<std::string> read_state_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

bool write_state_file(const std::filesystem::path& path, std::string_view data) {
    const auto temp = unique_tmp_path(path);
    const HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    bool written = true;
    while (written && !data.empty()) {
        const auto size = static_cast<DWORD>(std::min<size_t>(data.size(), MAXDWORD));
        DWORD bytes = 0;
        written = WriteFile(file, data.data(), size, &bytes, nullptr) && bytes == size;
        if (written) data.remove_prefix(bytes);
    }
    const bool flushed = written && FlushFileBuffers(file);
    const bool closed = CloseHandle(file);
    if (flushed && closed && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

bool write_snapshot(const PreferenceSnapshot& snapshot) {
    try {
        const auto& dir = snapshot.dir;
        if (dir.empty()) return false;
        std::filesystem::create_directories(dir);
        const auto dst = dir / "state.json";
        const auto backup = dir / "state.json.bak";
        std::ostringstream out;
        out << "{\n";
        out << "  \"sidebar_collapsed\": " << (snapshot.sidebar_collapsed ? "true" : "false") << ",\n";
        out << "  \"lyrics_visible\": " << (snapshot.lyrics_visible ? "true" : "false") << ",\n";
        out << "  \"show_time_remaining\": " << (snapshot.show_time_remaining ? "true" : "false") << ",\n";
        out << "  \"album_mode\": " << static_cast<int>(snapshot.album_mode) << ",\n";
        out << "  \"artifact_mode\": " << static_cast<int>(snapshot.artifact_mode) << ",\n";
        out << "  \"theme\": " << static_cast<int>(snapshot.theme) << ",\n";
        out << "  \"density\": " << static_cast<int>(snapshot.density) << ",\n";
        out << "  \"list_columns\": " << static_cast<int>(snapshot.list_columns & kListColAll) << ",\n";
        out << "  \"lyric_font_size\": " << std::clamp(snapshot.lyric_font_size, 22, 52) << ",\n";
        out << "  \"focus_lyric_font_size\": " << std::clamp(snapshot.focus_lyric_font_size, 24, 60) << ",\n";
        out << "  \"lyric_font_family\": \"" << json_escape(snapshot.lyric_font_family) << "\",\n";
        // Pure in-memory canonicalization avoids per-save filesystem stat() storms on portable installs;
        // legacy path migration runs once during parse_snapshot().
        std::set<std::string> uniq_favs;
        for (const auto& id : snapshot.favorites) {
            std::string port_id = canonical_portable_key(id, dir);
            if (!port_id.empty()) uniq_favs.insert(std::move(port_id));
        }
        out << "  \"favorites\": [";
        bool first = true;
        for (const auto& port_id : uniq_favs) {
            if (!first) out << ", ";
            first = false;
            out << "\"" << json_escape(port_id) << "\"";
        }
        out << "],\n";
        std::map<std::string, std::string> uniq_lyrics;
        for (const auto& [id, rel] : snapshot.lyrics) {
            std::string port_id = canonical_portable_key(id, dir);
            if (!port_id.empty() && !rel.empty()) uniq_lyrics[std::move(port_id)] = rel;
        }
        out << "  \"lyrics\": {";
        first = true;
        for (const auto& [port_id, rel] : uniq_lyrics) {
            if (!first) out << ", ";
            first = false;
            out << "\"" << json_escape(port_id) << "\": \"" << json_escape(rel) << "\"";
        }
        std::map<std::string, int> uniq_offsets;
        for (const auto& [id, offset] : snapshot.offsets) {
            if (offset == 0) continue;
            std::string port_id = canonical_portable_key(id, dir);
            if (!port_id.empty()) uniq_offsets[std::move(port_id)] = std::clamp(offset, -600000, 600000);
        }
        out << "},\n  \"lyric_offsets_ms\": {";
        first = true;
        for (const auto& [port_id, offset] : uniq_offsets) {
            if (!first) out << ", ";
            first = false;
            out << '"' << json_escape(port_id) << "\": " << offset;
        }
        out << "},\n  \"last_playlist\": \"" << json_escape(snapshot.last_playlist) << "\",\n  \"browsing\": {";
        first = true;
        for (const auto& [id, p] : snapshot.browsing) {
            if (!first) out << ", ";
            first = false;
            out << '"' << json_escape(id) << "\": {\"cover\": \"" << json_escape(canonical_portable_key(p.cover_track, dir))
                << "\", \"detail_track\": \"" << json_escape(canonical_portable_key(p.detail_track, dir))
                << "\", \"depth\": " << p.depth << ", \"grid\": " << p.grid
                << ", \"detail\": " << p.detail << ", \"sidebar\": " << p.sidebar;
            if (p.detail_anchor.row >= 0) {
                out << ", \"detail_anchor\": {\"track\": \"" << json_escape(canonical_portable_key(p.detail_anchor.track_id, dir))
                    << "\", \"row\": " << p.detail_anchor.row << ", \"source\": " << p.detail_anchor.source
                    << ", \"offset\": " << p.detail_anchor.offset << '}';
            }
            out << '}';
        }
        out << "}\n";
        out << "}\n";
        if (!out) return false;
        const auto data = std::move(out).str();
        // Serialize all state.json writes (worker thread + shutdown fallback) and guard ordering with monotonic sequence.
        static std::mutex s_write_mutex;
        static std::filesystem::path s_last_dir;
        static std::string s_last_data;
        static uint64_t s_last_sequence = 0;
        static bool s_backup_ok = false;
        std::lock_guard write_lock(s_write_mutex);
        if (snapshot.sequence > 0 && snapshot.sequence < s_last_sequence && s_last_dir == dir) {
            return true;
        }
        if (s_last_dir == dir && s_last_data == data && s_backup_ok) {
            if (snapshot.sequence > s_last_sequence) s_last_sequence = snapshot.sequence;
            return true;
        }
        if (s_last_dir == dir && !s_last_data.empty() && s_last_data != data) {
            if (!write_state_file(backup, s_last_data)) return false;
            s_backup_ok = true;
            if (!write_state_file(dst, data)) return false;
            s_last_data = data;
            if (snapshot.sequence > s_last_sequence) s_last_sequence = snapshot.sequence;
            return true;
        }
        const auto current = read_state_file(dst);
        PreferenceSnapshot previous{.dir = dir};
        if (current && *current != data && parse_snapshot(*current, previous)) {
            if (!write_state_file(backup, *current)) return false;
            s_backup_ok = true;
        } else {
            const auto saved = read_state_file(backup);
            PreferenceSnapshot spare{.dir = dir};
            if (!saved || !parse_snapshot(*saved, spare)) {
                if (!write_state_file(backup, data)) return false;
            }
            s_backup_ok = true;
        }
        const bool ok = (current && *current == data) || write_state_file(dst, data);
        if (ok) {
            s_last_dir = dir;
            s_last_data = data;
            if (snapshot.sequence > s_last_sequence) s_last_sequence = snapshot.sequence;
        }
        return ok;
    } catch (...) {
        return false;
    }
}

class StateWriter {
public:
    StateWriter() : worker_([this](std::stop_token stop) {
        for (;;) {
            PreferenceSnapshot snapshot;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, stop, [this] { return pending_.has_value(); });
                if (!pending_) return;
                // Coalesce rapid bursts of browse/favorite updates into a single atomic disk write,
                // while waking immediately on explicit flush() or shutdown().
                if (!flush_requested_ && !stopped_.load(std::memory_order_relaxed)) {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
                    wake_.wait_until(lock, stop, deadline, [this] {
                        return flush_requested_ || stopped_.load(std::memory_order_relaxed);
                    });
                    if (!pending_) return;
                }
                snapshot = std::move(*pending_);
                pending_.reset();
            }
            bool saved = write_snapshot(snapshot);
            for (unsigned retry = 0; !saved && retry < 2 && !stopped_.load(std::memory_order_relaxed); ++retry) {
                std::unique_lock lock(mutex_);
                if (wake_.wait_for(lock, std::chrono::milliseconds(200), [this] {
                        return pending_.has_value() || stopped_.load(std::memory_order_relaxed);
                    })) break;
                lock.unlock();
                saved = write_snapshot(snapshot);
            }
            {
                std::lock_guard lock(mutex_);
                worker_completed_ = snapshot.sequence;
                if (!pending_) flush_requested_ = false;
                if (!saved && !pending_) failed_ = std::move(snapshot);
            }
            wake_.notify_all();
        }
    }) {}

    ~StateWriter() {
        shutdown();
    }

    void enqueue(PreferenceSnapshot snapshot) {
        {
            std::lock_guard lock(mutex_);
            snapshot.sequence = ++next_sequence_;
            if (stopped_) {
                ++sync_in_flight_;
            } else {
                failed_.reset();
                worker_queued_ = snapshot.sequence;
                pending_ = std::move(snapshot);
                wake_.notify_all();
                return;
            }
        }
        struct SyncGuard {
            StateWriter* self;
            ~SyncGuard() {
                {
                    std::lock_guard lock(self->mutex_);
                    if (self->sync_in_flight_ > 0) --self->sync_in_flight_;
                }
                self->wake_.notify_all();
            }
        } guard{this};
        write_snapshot(snapshot);
    }

    void flush() {
        std::unique_lock lock(mutex_);
        if (!stopped_) retry_failed_locked();
        flush_requested_ = true;
        wake_.notify_all();
        const uint64_t target = worker_queued_;
        wake_.wait(lock, [this, target] { return worker_completed_ >= target && sync_in_flight_ == 0; });
    }

    void shutdown() {
        {
            std::lock_guard lock(mutex_);
            if (stopped_) return;
            retry_failed_locked();
            stopped_ = true;
            flush_requested_ = true;
        }
        wake_.notify_all();
        flush();
        worker_.request_stop();
        wake_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

private:
    void retry_failed_locked() {
        if (!failed_) return;
        failed_->sequence = ++next_sequence_;
        worker_queued_ = failed_->sequence;
        pending_ = std::move(failed_);
        failed_.reset();
        wake_.notify_all();
    }

    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::optional<PreferenceSnapshot> pending_;
    std::optional<PreferenceSnapshot> failed_;
    uint64_t next_sequence_ = 0;
    uint64_t worker_queued_ = 0;
    uint64_t worker_completed_ = 0;
    size_t sync_in_flight_ = 0;
    bool flush_requested_ = false;
    std::atomic<bool> stopped_{false};
    std::jthread worker_;
};

StateWriter& writer() {
    static StateWriter instance;
    return instance;
}

bool query_system_dark_pref() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    const LONG rc = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    return rc == ERROR_SUCCESS ? (value == 0) : false;
}

std::atomic<bool> g_shutting_down{false};

class PreferenceShutdown : public initquit {
    void on_init() override {
        g_shutting_down.store(false, std::memory_order_relaxed);
        const AmberOptions opts = amber_options();
        if (opts.theme == AmberTheme::dark || opts.theme == AmberTheme::light || opts.theme == AmberTheme::system) {
            sync_host_dark_mode(opts.theme);
        }
    }
    void on_quit() override {
        g_shutting_down.store(true, std::memory_order_relaxed);
        // Never hold g_mutex across writer().shutdown() disk flush so background workers cannot stall on teardown
        writer().shutdown();
    }
};
initquit_factory_t<PreferenceShutdown> g_preference_shutdown;

AmberOptions read_amber_options() {
    AmberOptions options;
    const auto store = fb2k::configStore::tryGet();
    if (!store.is_valid()) return options;
    options.theme = static_cast<AmberTheme>(std::clamp<int>(
        static_cast<int>(store->getConfigInt("shix.appearance", static_cast<int>(AmberTheme::system))), 0, 3));
    options.view = static_cast<AmberStartView>(std::clamp<int>(
        static_cast<int>(store->getConfigInt("shix.startView", 0)), 0, 5));
    options.language = static_cast<UiLanguage>(std::clamp<int>(
        static_cast<int>(store->getConfigInt("shix.language", 0)), 0, 2));
    options.lyrics = store->getConfigBool("shix.lyrics", true);
    options.translated_lyrics = store->getConfigBool("shix.translatedLyrics", true);
    options.romaji_lyrics = store->getConfigBool("shix.romajiLyrics", true);
    options.spectrum = store->getConfigBool("shix.spectrum", true);
    options.waveform = store->getConfigBool("shix.waveform", true);
    options.reduce_motion = store->getConfigBool("shix.reduceMotion", false);
    options.vu_reference = std::clamp<int>(static_cast<int>(store->getConfigInt("shix.vuReference", -12)), -24, -6);
    return options;
}

PreferenceSnapshot make_snapshot_locked() {
    return {profile_dir(), g_sidebar_collapsed, g_lyrics_visible, g_show_time_remaining, g_album_mode, g_artifact_mode,
            g_theme, g_density, g_list_columns, g_lyric_font_size, g_focus_lyric_font_size, g_lyric_font_family,
            g_favorites, g_lyrics, g_offsets, g_browsing, g_last_playlist};
}

bool parse_snapshot(std::string_view data, PreferenceSnapshot& snapshot) {
    if (data.starts_with("\xEF\xBB\xBF")) data.remove_prefix(3);
    size_t i = 0;
    int album_mode = 1, artifact_mode = 0, theme = static_cast<int>(ThemeId::graphite_silver), density = 0;
    int list_columns = static_cast<int>(kListColDefault);
    const bool valid = read_object(data, i, [&](const std::string& key) {
        if (key == "sidebar_collapsed") return parse_json_bool(data, i, snapshot.sidebar_collapsed);
        if (key == "lyrics_visible") return parse_json_bool(data, i, snapshot.lyrics_visible);
        if (key == "show_time_remaining") return parse_json_bool(data, i, snapshot.show_time_remaining);
        if (key == "album_mode") return parse_json_int(data, i, album_mode);
        if (key == "artifact_mode") return parse_json_int(data, i, artifact_mode);
        if (key == "theme") return parse_json_int(data, i, theme);
        if (key == "density") return parse_json_int(data, i, density);
        if (key == "list_columns") return parse_json_int(data, i, list_columns);
        if (key == "lyric_font_size") return parse_json_int(data, i, snapshot.lyric_font_size);
        if (key == "focus_lyric_font_size") return parse_json_int(data, i, snapshot.focus_lyric_font_size);
        if (key == "lyric_font_family") return parse_json_string(data, i, snapshot.lyric_font_family);
        if (key == "last_playlist") return parse_json_string(data, i, snapshot.last_playlist);
        if (key == "lyric_offsets_ms") {
            return read_object(data, i, [&](const std::string& id) {
                int ms = 0;
                if (!parse_json_int(data, i, ms)) return false;
                if (!id.empty() && ms) snapshot.offsets[migrate_old_key(id, snapshot.dir)] = std::clamp(ms, -600000, 600000);
                return true;
            });
        }
        if (key == "browsing") {
            return read_object(data, i, [&](const std::string& id) {
                BrowsePosition position;
                position.playlist = id;
                if (!read_object(data, i, [&](const std::string& field) {
                    if (field == "cover") return parse_json_string(data, i, position.cover_track);
                    if (field == "detail_track") return parse_json_string(data, i, position.detail_track);
                    if (field == "depth") return parse_json_int(data, i, position.depth);
                    if (field == "grid") return parse_json_int(data, i, position.grid);
                    if (field == "detail") return parse_json_int(data, i, position.detail);
                    if (field == "sidebar") return parse_json_int(data, i, position.sidebar);
                    if (field == "detail_anchor") {
                        return read_object(data, i, [&](const std::string& item) {
                            if (item == "track") return parse_json_string(data, i, position.detail_anchor.track_id);
                            if (item == "row") return parse_json_int(data, i, position.detail_anchor.row);
                            if (item == "source") return parse_json_int(data, i, position.detail_anchor.source);
                            if (item == "offset") return parse_json_int(data, i, position.detail_anchor.offset);
                            return skip_json_value(data, i);
                        });
                    }
                    return skip_json_value(data, i);
                })) return false;
                if (!id.empty()) {
                    if (!position.cover_track.empty()) {
                        auto m = migrate_old_key(position.cover_track, snapshot.dir);
                        if (!m.empty()) position.cover_track = std::move(m);
                    }
                    if (!position.detail_track.empty()) {
                        auto m = migrate_old_key(position.detail_track, snapshot.dir);
                        if (!m.empty()) position.detail_track = std::move(m);
                    }
                    if (!position.detail_anchor.track_id.empty()) {
                        auto m = migrate_old_key(position.detail_anchor.track_id, snapshot.dir);
                        if (!m.empty()) position.detail_anchor.track_id = std::move(m);
                    }
                    snapshot.browsing[id] = std::move(position);
                }
                return true;
            });
        }
        if (key == "favorites") {
            skip_json_ws(data, i);
            if (i >= data.size() || data[i++] != '[') return false;
            skip_json_ws(data, i);
            if (i < data.size() && data[i] == ']') { ++i; return true; }
            for (;;) {
                std::string id;
                if (!parse_json_string(data, i, id)) return false;
                if (!id.empty()) {
                    auto migrated = migrate_old_key(id, snapshot.dir);
                    snapshot.favorites.insert(migrated.empty() ? std::move(id) : std::move(migrated));
                }
                skip_json_ws(data, i);
                if (i < data.size() && data[i] == ']') { ++i; return true; }
                if (i >= data.size() || data[i++] != ',') return false;
            }
        }
        if (key == "lyrics") {
            return read_object(data, i, [&](const std::string& id) {
                std::string file;
                if (!parse_json_string(data, i, file)) return false;
                if (!id.empty() && !file.empty()) {
                    auto migrated = migrate_old_key(id, snapshot.dir);
                    snapshot.lyrics[migrated.empty() ? id : std::move(migrated)] = std::move(file);
                }
                return true;
            });
        }
        return skip_json_value(data, i);
    });
    skip_json_ws(data, i);
    if (!valid || i != data.size()) return false;
    snapshot.album_mode = album_mode == 1 ? AlbumMode::grid
        : (album_mode == 2 ? AlbumMode::list : AlbumMode::coverflow);
    snapshot.artifact_mode = artifact_mode == 1 ? ArtifactMode::sleeve : ArtifactMode::vinyl;
    snapshot.theme = normalize_theme_id(theme);
    snapshot.density = density == 1 ? LayoutDensity::compact : LayoutDensity::comfortable;
    snapshot.list_columns = static_cast<uint16_t>(list_columns & kListColAll);
    snapshot.lyric_font_size = std::clamp(snapshot.lyric_font_size, 22, 52);
    snapshot.focus_lyric_font_size = std::clamp(snapshot.focus_lyric_font_size, 24, 60);
    return true;
}

void ensure_loaded_locked() {
    if (g_loaded) return;
    try {
        const auto dir = profile_dir();
        if (dir.empty()) return;
        const auto path = dir / "state.json";
        PreferenceSnapshot snapshot{.dir = dir};
        const auto current = read_state_file(path);
        const bool recovered = !current || !parse_snapshot(*current, snapshot);
        if (recovered) {
            const auto backup = read_state_file(dir / "state.json.bak");
            if (current) {
                std::error_code ec;
                std::filesystem::copy_file(path, dir / "state.json.corrupt", std::filesystem::copy_options::skip_existing, ec);
            }
            snapshot = PreferenceSnapshot{.dir = dir};
            if (!backup || !parse_snapshot(*backup, snapshot)) {
                g_loaded = true;
                return;
            }
        }

        g_sidebar_collapsed = snapshot.sidebar_collapsed;
        g_lyrics_visible = snapshot.lyrics_visible;
        g_show_time_remaining = snapshot.show_time_remaining;
        g_album_mode = snapshot.album_mode;
        g_artifact_mode = snapshot.artifact_mode;
        g_theme = snapshot.theme;
        g_density = snapshot.density;
        g_list_columns = snapshot.list_columns;
        g_lyric_font_size = snapshot.lyric_font_size;
        g_focus_lyric_font_size = snapshot.focus_lyric_font_size;
        g_lyric_font_family = std::move(snapshot.lyric_font_family);
        g_favorites = std::move(snapshot.favorites);
        rebuild_favorites_lookup_locked();
        g_lyrics = std::move(snapshot.lyrics);
        g_offsets = std::move(snapshot.offsets);
        g_browsing = std::move(snapshot.browsing);
        g_last_playlist = std::move(snapshot.last_playlist);
        g_loaded = true;
        if (recovered) writer().enqueue(make_snapshot_locked());
    } catch (...) {
    }
}

} // namespace

std::filesystem::path profile_dir() {
    static std::mutex dir_mutex;
    static std::filesystem::path cached_dir;
    {
        std::lock_guard lock(dir_mutex);
        if (!cached_dir.empty()) return cached_dir;
    }
    pfc::string8 local;
    if (!filesystem::g_get_native_path(core_api::get_profile_path(), local)) return {};
    auto resolved = std::filesystem::path(reinterpret_cast<const char8_t*>(local.c_str())) / "shix-native";
    std::lock_guard lock(dir_mutex);
    if (cached_dir.empty()) cached_dir = resolved;
    return cached_dir;
}

void load(State& state, bool apply_layout) {
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    if (apply_layout) {
        state.sidebar_collapsed = g_sidebar_collapsed;
        state.sidebar_progress = g_sidebar_collapsed ? 0.f : 1.f;
        state.lyrics_visible = g_lyrics_visible;
        state.lyrics_panel_progress = g_lyrics_visible ? 1.f : 0.f;
        state.show_time_remaining = g_show_time_remaining;
        state.album_mode = g_album_mode;
        state.artifact_mode = g_artifact_mode;
        state.sleeve_progress = g_artifact_mode == ArtifactMode::sleeve ? 1.f : 0.f;
        state.theme = g_theme;
        state.active_playlist_id = g_last_playlist;
    }
    {
        int persisted_font = g_lyric_font_size;
        int persisted_focus_font = g_focus_lyric_font_size;
        std::string persisted_family = g_lyric_font_family;
        if (auto store = fb2k::configStore::tryGet(); store.is_valid()) {
            const int stored = static_cast<int>(store->getConfigInt("shix.lyricFontSize", persisted_font));
            if (stored >= 22 && stored <= 52) persisted_font = stored;
            const int stored_focus = static_cast<int>(store->getConfigInt("shix.focusLyricFontSize", persisted_focus_font));
            if (stored_focus >= 24 && stored_focus <= 60) persisted_focus_font = stored_focus;
            auto stored_fam = store->getConfigString("shix.lyricFontFamily", persisted_family.c_str());
            if (stored_fam.is_valid()) persisted_family = stored_fam->c_str();
        }
        g_lyric_font_size = std::clamp(persisted_font, 22, 52);
        g_focus_lyric_font_size = std::clamp(persisted_focus_font, 24, 60);
        g_lyric_font_family = persisted_family;
        state.lyric_font_size = static_cast<float>(g_lyric_font_size);
        state.focus_lyric_font_size = static_cast<float>(g_focus_lyric_font_size);
        state.lyric_font_family = utf8_to_wide_pref(g_lyric_font_family);
    }
    state.density = g_density;
    state.list_columns = g_list_columns;
    state.favorites = g_favorites;
    const AmberOptions defaults = read_amber_options();
    const uint32_t mask = state.amber_options_mask;
    if (!(mask & 1u)) state.amber_options.theme = defaults.theme;
    if (!(mask & 2u)) state.amber_options.view = defaults.view;
    if (!(mask & 4u)) state.amber_options.lyrics = defaults.lyrics;
    if (!(mask & 8u)) state.amber_options.translated_lyrics = defaults.translated_lyrics;
    if (!(mask & 512u)) state.amber_options.romaji_lyrics = defaults.romaji_lyrics;
    if (!(mask & 16u)) state.amber_options.spectrum = defaults.spectrum;
    if (!(mask & 32u)) state.amber_options.waveform = defaults.waveform;
    if (!(mask & 64u)) state.amber_options.reduce_motion = defaults.reduce_motion;
    if (!(mask & 128u)) state.amber_options.vu_reference = defaults.vu_reference;
    if (!(mask & 256u)) state.amber_options.language = defaults.language;
    state.show_lyric_trans = state.amber_options.translated_lyrics;
    state.show_lyric_romaji = state.amber_options.romaji_lyrics;
    state.reduced_motion = state.system_reduced_motion || state.amber_options.reduce_motion;
    state.invalidate_favorites();
}

namespace {

bool execute_dynamic_node_by_guid(mainmenu_node::ptr node, const GUID& target, int depth = 0) {
    if (!node.is_valid() || depth > 16) return false;
    if (node->get_type() == mainmenu_node::type_command) {
        if (node->get_guid() == target) {
            node->execute({});
            return true;
        }
        return false;
    }
    if (node->get_type() == mainmenu_node::type_group) {
        const t_size n = std::min<t_size>(256, node->get_children_count());
        for (t_size i = 0; i < n; ++i) {
            if (execute_dynamic_node_by_guid(node->get_child(i), target, depth + 1)) return true;
        }
    }
    return false;
}

bool execute_mainmenu_guid_any(const GUID& target, const char* fallback_desc) {
    try {
        if (mainmenu_commands::g_execute(target)) return true;
    } catch (...) {
    }
    // Only scan dynamic mainmenu providers when Columns UI is actually loaded (avoids instantiating unrelated dynamic menus on Default UI)
    if (!GetModuleHandleW(L"foo_ui_columns.dll")) return false;
    pfc::string8 desc;
    for (auto ptr : mainmenu_commands::enumerate()) {
        try {
            const t_uint32 count = ptr->get_command_count();
            mainmenu_commands_v2::ptr v2;
            const bool is_v2 = ptr->service_query_t(v2);
            for (t_uint32 i = 0; i < count; ++i) {
                if (ptr->get_command(i) == target) {
                    try { ptr->execute(i, {}); return true; } catch (...) { return false; }
                }
                if (is_v2 && v2->is_command_dynamic(i)) {
                    try {
                        if (execute_dynamic_node_by_guid(v2->dynamic_instantiate(i), target, 0)) return true;
                    } catch (...) {
                    }
                }
                if (fallback_desc && ptr->get_description(i, desc) && stricmp_utf8(desc, fallback_desc) == 0) {
                    try { ptr->execute(i, {}); return true; } catch (...) { return false; }
                }
            }
        } catch (...) {
        }
    }
    return false;
}

} // namespace

void sync_host_dark_mode(AmberTheme mode) {
    // AmberTheme::panel ("跟随面板") follows foobar2000's own mode — never overwrite the host!
    if (mode == AmberTheme::panel) return;
    if (!core_api::are_services_available() || !core_api::is_main_thread()) return;
    const bool want_dark = mode == AmberTheme::dark ? true
        : mode == AmberTheme::light ? false
        : query_system_dark_pref();

    // 1. Sync foobar2000 Core / Default UI (foo_ui_std ui_config_manager -> drives Preferences dialog left tree & frame)
    //    UI.darkMode in configStore: 0 = Light, 1 = Dark, deleted (-1) = Follow Windows System.
    if (auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        if (mode == AmberTheme::system) {
            store->deleteConfigInt("UI.darkMode");
        } else {
            store->setConfigInt("UI.darkMode", want_dark ? 1 : 0);
        }
        store->callNotify("UI.darkMode");
    }
    if (auto mgr2 = ui_config_manager_v2::tryGet(); mgr2.is_valid()) {
        try { mgr2->notify_system_theme_changed(); } catch (...) {}
    }

    // 2. Sync Columns UI (foo_ui_columns) global Light / Dark / Use system setting mode (static & dynamic mainmenu)
    static constexpr GUID kCuiModeLight  = {0x18f3f46b, 0xb2ad, 0x49b0, {0xa9, 0x78, 0x62, 0x07, 0xc0, 0xd1, 0x35, 0x5b}};
    static constexpr GUID kCuiModeDark   = {0x39913e3f, 0xab8e, 0x4678, {0x86, 0x16, 0x59, 0x99, 0x73, 0x6f, 0xe9, 0xe0}};
    static constexpr GUID kCuiModeSystem = {0x4da59c73, 0x185b, 0x4553, {0x86, 0xa1, 0x1c, 0xa6, 0xba, 0xa9, 0x7c, 0x17}};
    const GUID target_guid = mode == AmberTheme::system ? kCuiModeSystem
        : want_dark ? kCuiModeDark : kCuiModeLight;
    const char* fallback_desc = mode == AmberTheme::system ? "Use the Windows dark mode setting."
        : want_dark ? "Use dark mode." : "Use light mode.";
    execute_mainmenu_guid_any(target_guid, fallback_desc);
}

AmberOptions amber_options() { return read_amber_options(); }

void set_amber_options(const AmberOptions& options) {
    const auto store = fb2k::configStore::tryGet();
    if (store.is_valid()) {
        auto transaction = store->acquireTransactionScope();
        store->setConfigInt("shix.appearance", std::clamp<int>(static_cast<int>(options.theme), 0, 3));
        store->setConfigInt("shix.startView", std::clamp<int>(static_cast<int>(options.view), 0, 5));
        store->setConfigInt("shix.language", std::clamp<int>(static_cast<int>(options.language), 0, 2));
        store->setConfigBool("shix.lyrics", options.lyrics);
        store->setConfigBool("shix.translatedLyrics", options.translated_lyrics);
        store->setConfigBool("shix.romajiLyrics", options.romaji_lyrics);
        store->setConfigBool("shix.spectrum", options.spectrum);
        store->setConfigBool("shix.waveform", options.waveform);
        store->setConfigBool("shix.reduceMotion", options.reduce_motion);
        store->setConfigInt("shix.vuReference", std::clamp(options.vu_reference, -24, -6));
    }
    sync_host_dark_mode(options.theme);
    g_revision.fetch_add(1, std::memory_order_relaxed);
    broadcast_options_changed();
}

int lyric_font_size() {
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    if (const auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        const int v = static_cast<int>(store->getConfigInt("shix.lyricFontSize", g_lyric_font_size));
        return std::clamp(v, 22, 52);
    }
    return std::clamp(g_lyric_font_size, 22, 52);
}

void set_lyric_font_size(int size) {
    const int clamped = std::clamp(size, 22, 52);
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        g_lyric_font_size = clamped;
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
    if (const auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        store->setConfigInt("shix.lyricFontSize", clamped);
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    broadcast_options_changed();
}

int focus_lyric_font_size() {
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    if (const auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        const int v = static_cast<int>(store->getConfigInt("shix.focusLyricFontSize", g_focus_lyric_font_size));
        return std::clamp(v, 24, 60);
    }
    return std::clamp(g_focus_lyric_font_size, 24, 60);
}

void set_focus_lyric_font_size(int size) {
    const int clamped = std::clamp(size, 24, 60);
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        g_focus_lyric_font_size = clamped;
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
    if (const auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        store->setConfigInt("shix.focusLyricFontSize", clamped);
    }
    g_revision.fetch_add(1, std::memory_order_relaxed);
    broadcast_options_changed();
}

void save(const State& state) {
    const bool theme_local = (state.amber_options_mask & 1u) != 0;
    const AmberTheme theme_mode = state.amber_options.theme;
    const int saved_lyric_sz = std::clamp(static_cast<int>(std::lround(state.lyric_font_size)), 22, 52);
    const int saved_focus_sz = std::clamp(static_cast<int>(std::lround(state.focus_lyric_font_size)), 24, 60);
    const std::string saved_family = wide_to_utf8_pref(state.lyric_font_family);
    const bool saved_trans = state.show_lyric_trans;
    const bool saved_romaji = state.show_lyric_romaji;
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        g_sidebar_collapsed = state.sidebar_collapsed;
        g_lyrics_visible = state.lyrics_visible;
        g_show_time_remaining = state.show_time_remaining;
        g_album_mode = state.album_mode;
        g_artifact_mode = state.artifact_mode;
        g_theme = state.theme;
        g_density = state.density;
        g_list_columns = static_cast<uint16_t>(state.list_columns & kListColAll);
        g_lyric_font_size = saved_lyric_sz;
        g_focus_lyric_font_size = saved_focus_sz;
        g_lyric_font_family = saved_family;
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
    bool appearance_changed = false;
    bool shared_changed = false;
    if (auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        const int prev_lyric_sz = static_cast<int>(store->getConfigInt("shix.lyricFontSize", 38));
        const int prev_focus_sz = static_cast<int>(store->getConfigInt("shix.focusLyricFontSize", 38));
        const auto stored_fam = store->getConfigString("shix.lyricFontFamily", "");
        const std::string prev_family = (stored_fam.is_valid() && stored_fam->c_str()) ? stored_fam->c_str() : "";
        const bool prev_trans = store->getConfigBool("shix.translatedLyrics", true);
        const bool prev_romaji = store->getConfigBool("shix.romajiLyrics", true);
        int target_appearance = 0;
        if (theme_local) {
            target_appearance = std::clamp<int>(static_cast<int>(theme_mode), 0, 3);
            const int prev_appearance = static_cast<int>(store->getConfigInt("shix.appearance", static_cast<int>(AmberTheme::system)));
            appearance_changed = (prev_appearance != target_appearance);
        }
        shared_changed = appearance_changed || prev_lyric_sz != saved_lyric_sz ||
                         prev_focus_sz != saved_focus_sz || prev_family != saved_family ||
                         prev_trans != saved_trans;
        if (shared_changed) {
            auto transaction = store->acquireTransactionScope();
            if (appearance_changed) store->setConfigInt("shix.appearance", target_appearance);
            if (prev_lyric_sz != saved_lyric_sz) store->setConfigInt("shix.lyricFontSize", saved_lyric_sz);
            if (prev_focus_sz != saved_focus_sz) store->setConfigInt("shix.focusLyricFontSize", saved_focus_sz);
            if (prev_family != saved_family) store->setConfigString("shix.lyricFontFamily", saved_family.c_str());
            if (prev_trans != saved_trans) store->setConfigBool("shix.translatedLyrics", saved_trans);
            if (prev_romaji != saved_romaji) store->setConfigBool("shix.romajiLyrics", saved_romaji);
        }
    }
    if (theme_local && appearance_changed) {
        sync_host_dark_mode(theme_mode);
    }
    if (shared_changed) {
        g_revision.fetch_add(1, std::memory_order_relaxed);
        broadcast_options_changed();
    }
}

void flush() {
    writer().flush();
}

double lyric_offset(const std::string& track_id) {
    if (track_id.empty()) return 0.0;
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    const std::string key = canonical_portable_key(track_id);
    if (auto it = g_offsets.find(key); it != g_offsets.end()) return it->second / 1000.0;
    if (auto it = g_offsets.find(track_id); it != g_offsets.end()) return it->second / 1000.0;
    const std::string lower_key = ascii_lower(key);
    const std::string lower_raw = ascii_lower(track_id);
    for (const auto& [entry_key, ms] : g_offsets) {
        const std::string entry_lower = ascii_lower(canonical_portable_key(entry_key));
        if (entry_lower == lower_key || entry_lower == lower_raw) return ms / 1000.0;
    }
    return 0.0;
}

void set_lyric_offset(const std::string& track_id, double seconds) {
    if (track_id.empty() || !std::isfinite(seconds)) return;
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        const std::string key = canonical_portable_key(track_id);
        const std::string lower_key = ascii_lower(key);
        const std::string lower_raw = ascii_lower(track_id);
        int ms = static_cast<int>(std::lround(std::clamp(seconds, -600.0, 600.0) * 1000.0));
        std::erase_if(g_offsets, [&](const auto& entry) {
            if (entry.first == key || entry.first == track_id) return true;
            const std::string entry_lower = ascii_lower(canonical_portable_key(entry.first));
            return entry_lower == lower_key || entry_lower == lower_raw;
        });
        if (ms != 0) g_offsets[key] = ms;
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
}

void save_browse(const State& state) {
    if (state.busy || state.catalog_playlist_id.empty() || state.catalog_playlist_id != state.active_playlist_id) return;
    auto p = capture_browse(state);
    p.cover_track = canonical_portable_key(p.cover_track);
    p.detail_track = canonical_portable_key(p.detail_track);
    p.detail_anchor.track_id = canonical_portable_key(p.detail_anchor.track_id);
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        auto it = g_browsing.find(p.playlist);
        if (it != g_browsing.end() && it->second == p && g_last_playlist == p.playlist) return;
        g_last_playlist = p.playlist;
        g_browsing[p.playlist] = std::move(p);
        // Removed playlists do not retain unbounded browsing records.
        if (!state.playlists.empty()) {
            std::erase_if(g_browsing, [&](const auto& entry) {
                return std::none_of(state.playlists.begin(), state.playlists.end(), [&](const Playlist& pl) { return pl.id == entry.first; });
            });
        }
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
}

bool restore_browse(State& state, Rect viewport, bool restore_sidebar) {
    BrowsePosition p{};
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        auto it = g_browsing.find(state.catalog_playlist_id);
        if (it == g_browsing.end()) return false;
        p = it->second;
    }
    const std::string cover_key = ascii_lower(canonical_portable_key(p.cover_track));
    const std::string detail_key = ascii_lower(canonical_portable_key(p.detail_track));
    const std::string scroll_key = ascii_lower(canonical_portable_key(p.detail_anchor.track_id));
    bool need_cover = !cover_key.empty();
    bool need_detail = !detail_key.empty();
    bool need_scroll = !scroll_key.empty();
    for (const auto& album : state.albums) {
        if (!need_cover && !need_detail && !need_scroll) break;
        for (const auto& track : album.tracks) {
            const std::string key = ascii_lower(canonical_portable_key(track.id));
            if (need_cover && key == cover_key) { p.cover_track = track.id; need_cover = false; }
            if (need_detail && key == detail_key) { p.detail_track = track.id; need_detail = false; }
            if (need_scroll && key == scroll_key) { p.detail_anchor.track_id = track.id; need_scroll = false; }
            if (!need_cover && !need_detail && !need_scroll) break;
        }
    }
    amber::restore_browse(state, p, viewport, restore_sidebar);
    return true;
}

bool is_favorite(const std::string& track_id) {
    if (track_id.empty()) return false;
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    if (g_favorites.empty()) return false;
    if (g_favorites.count(track_id) > 0) return true;
    const std::string lower_raw = ascii_lower(normalize_slashes(track_id));
    if (g_favorites_lookup.count(lower_raw) > 0) return true;
    const std::string p_id = canonical_portable_key(track_id);
    if (!p_id.empty() && g_favorites_lookup.count(ascii_lower(p_id)) > 0) return true;
    return false;
}

bool has_any_favorites() {
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    return !g_favorites.empty();
}

std::unordered_set<std::string> favorites_snapshot() {
    std::lock_guard lock(g_mutex);
    ensure_loaded_locked();
    return g_favorites_lookup;
}

bool matches_favorites_snapshot(const std::unordered_set<std::string>& snapshot, std::string_view track_id) {
    if (snapshot.empty() || track_id.empty()) return false;
    const std::string lower_raw = ascii_lower(normalize_slashes(std::string(track_id)));
    if (snapshot.count(lower_raw) > 0) return true;
    const std::string p_id = canonical_portable_key(track_id);
    return !p_id.empty() && snapshot.count(ascii_lower(p_id)) > 0;
}

void set_favorite(const std::string& track_id, bool value) {
    const std::string p_id = canonical_portable_key(track_id);
    const std::string key = !p_id.empty() ? p_id : track_id;
    PreferenceSnapshot snap;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        if (value) {
            if (!key.empty()) g_favorites.insert(key);
        } else {
            const std::string lower_p = ascii_lower(p_id);
            g_favorites.erase(track_id);
            if (!p_id.empty()) g_favorites.erase(p_id);
            for (auto it = g_favorites.begin(); it != g_favorites.end();) {
                const std::string entry_canon = ascii_lower(canonical_portable_key(*it));
                if (*it == track_id || (!lower_p.empty() && entry_canon == lower_p)) {
                    it = g_favorites.erase(it);
                } else {
                    ++it;
                }
            }
        }
        rebuild_favorites_lookup_locked();
        snap = make_snapshot_locked();
    }
    writer().enqueue(std::move(snap));
    g_favorites_revision.fetch_add(1, std::memory_order_relaxed);
}

std::filesystem::path custom_lyric_path(const std::string& track_id) {
    if (track_id.empty()) return {};
    std::string rel;
    {
        std::lock_guard lock(g_mutex);
        ensure_loaded_locked();
        const std::string p_id = canonical_portable_key(track_id);
        auto it = g_lyrics.find(p_id);
        if (it == g_lyrics.end()) it = g_lyrics.find(track_id);
        if (it == g_lyrics.end()) {
            const std::string lower_p = ascii_lower(p_id);
            const std::string lower_raw = ascii_lower(track_id);
            for (auto cur = g_lyrics.begin(); cur != g_lyrics.end(); ++cur) {
                const std::string cur_lower = ascii_lower(canonical_portable_key(cur->first));
                if (cur_lower == lower_p || cur_lower == lower_raw) {
                    it = cur;
                    break;
                }
            }
        }
        if (it == g_lyrics.end()) return {};
        rel = it->second;
    }
    const auto base_dir = profile_dir();
    if (base_dir.empty()) return {};
    const auto rel_path = utf8_to_path(rel);
    if (rel_path.empty() || rel_path.is_absolute() || rel_path.has_root_name() || rel_path.has_root_directory()) {
        return {};
    }
    for (const auto& part : rel_path) {
        if (part == L"..") return {};
    }
    std::error_code ec;
    const auto lyrics_root = std::filesystem::weakly_canonical(base_dir / "lyrics", ec);
    if (ec) return {};
    const auto full = std::filesystem::weakly_canonical(base_dir / rel_path, ec);
    if (ec) return {};
    const auto rel_check = full.lexically_relative(lyrics_root);
    if (rel_check.empty() || rel_check.is_absolute() || *rel_check.begin() == L"..") {
        return {};
    }
    return std::filesystem::is_regular_file(full, ec) ? full : std::filesystem::path{};
}

bool store_custom_lyric(const std::string& track_id, const std::filesystem::path& source) {
    try {
        const auto base_dir = profile_dir();
        if (base_dir.empty()) return false;
        const auto dir = base_dir / "lyrics";
        std::filesystem::create_directories(dir);
        const std::string p_id = canonical_portable_key(track_id, base_dir);
        const std::string key = !p_id.empty() ? p_id : track_id;
        const std::string rel = "lyrics/" + fnv1a_hex(ascii_lower(key)) + ".lrc";
        const auto dst = base_dir / utf8_to_path(rel);
        std::error_code eq_ec;
        if (!std::filesystem::equivalent(source, dst, eq_ec) || eq_ec) {
            const auto tmp = unique_tmp_path(dst);
            try {
                std::filesystem::copy_file(source, tmp, std::filesystem::copy_options::overwrite_existing);
            } catch (...) {
                std::error_code rm_ec;
                std::filesystem::remove(tmp, rm_ec);
                return false;
            }
            if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                std::error_code rn_ec;
                std::filesystem::rename(tmp, dst, rn_ec);
                if (rn_ec) {
                    std::error_code rm_ec;
                    std::filesystem::remove(tmp, rm_ec);
                    return false;
                }
            }
        }
        PreferenceSnapshot snap;
        {
            std::lock_guard lock(g_mutex);
            ensure_loaded_locked();
            const std::string lower_key = ascii_lower(key);
            const std::string lower_raw = ascii_lower(track_id);
            std::erase_if(g_lyrics, [&](const auto& entry) {
                if (entry.first == key || entry.first == track_id) return true;
                const std::string cur_lower = ascii_lower(canonical_portable_key(entry.first, base_dir));
                return cur_lower == lower_key || cur_lower == lower_raw;
            });
            g_lyrics[key] = rel;
            snap = make_snapshot_locked();
        }
        writer().enqueue(std::move(snap));
        return true;
    } catch (...) {
        return false;
    }
}

bool save_lyric_text(const std::string& track_id, const std::wstring& text, const std::filesystem::path& track_path) {
    if (text.empty()) return false;
    int len = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return false;
    std::string u8(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), u8.data(), len, nullptr, nullptr);

    try {
        const auto base_dir = profile_dir();
        if (base_dir.empty()) return false;
        const std::string p_id = canonical_portable_key(track_id, base_dir);
        const std::string key = !p_id.empty() ? p_id : track_id;
        const std::string rel = "lyrics/" + fnv1a_hex(ascii_lower(key)) + ".lrc";
        const auto dst = base_dir / utf8_to_path(rel);
        std::filesystem::create_directories(dst.parent_path());
        if (!write_state_file(dst, u8)) return false;

        // Best-effort sidecar .lrc write beside single-track local audio files (skip CUE/multi-track subsong > 0).
        bool is_nonzero_subsong = false;
        if (const auto hash_pos = track_id.rfind('#'); hash_pos != std::string::npos && hash_pos + 1 < track_id.size()) {
            const std::string_view sub(track_id.data() + hash_pos + 1, track_id.size() - hash_pos - 1);
            bool all_digits = !sub.empty();
            for (char c : sub) {
                if (c < '0' || c > '9') { all_digits = false; break; }
            }
            if (all_digits && sub != "0") is_nonzero_subsong = true;
        }
        if (!track_path.empty() && !is_nonzero_subsong) {
            try {
                std::error_code side_ec;
                if (std::filesystem::is_regular_file(track_path, side_ec)) {
                    auto sidecar = track_path;
                    sidecar.replace_extension(L".lrc");
                    (void)write_state_file(sidecar, u8);
                }
            } catch (...) {
            }
        }
        PreferenceSnapshot snap;
        {
            std::lock_guard lock(g_mutex);
            ensure_loaded_locked();
            const std::string lower_key = ascii_lower(key);
            const std::string lower_raw = ascii_lower(track_id);
            std::erase_if(g_lyrics, [&](const auto& entry) {
                if (entry.first == key || entry.first == track_id) return true;
                const std::string cur_lower = ascii_lower(canonical_portable_key(entry.first, base_dir));
                return cur_lower == lower_key || cur_lower == lower_raw;
            });
            g_lyrics[key] = rel;
            snap = make_snapshot_locked();
        }
        writer().enqueue(std::move(snap));
        return true;
    } catch (...) {
        return false;
    }
}

namespace {

std::filesystem::path thumb_cache_path(const std::wstring& album_key) {
    auto dir = profile_dir();
    if (dir.empty() || album_key.empty()) return {};
    std::string raw(reinterpret_cast<const char*>(album_key.data()), album_key.size() * sizeof(wchar_t));
    return dir / "cache" / "thumbs" / (fnv1a_hex(raw) + ".jpg");
}

std::filesystem::path waveform_cache_path(const std::string& track_id) {
    auto dir = profile_dir();
    if (dir.empty() || track_id.empty()) return {};
    const std::string key = ascii_lower(canonical_portable_key(track_id, dir));
    return dir / "cache" / "waveforms" / (fnv1a_hex(key.empty() ? track_id : key) + ".awf");
}

struct WaveformFileHeader {
    uint32_t magic = 0x4657414Du; // "MAWF"
    uint32_t version = 1u;
    uint32_t columns = static_cast<uint32_t>(TrackWaveform::columns);
    uint32_t reserved = 0u;
    double duration = 0.0;
};

void trim_cache_folder(const std::filesystem::path& folder, size_t max_files, const std::atomic<bool>* cancel) {
    try {
        std::error_code ec;
        if (folder.empty() || !std::filesystem::is_directory(folder, ec)) return;
        struct Entry {
            std::filesystem::path path;
            std::filesystem::file_time_type mtime;
        };
        std::vector<Entry> entries;
        const auto now = std::filesystem::file_time_type::clock::now();
        std::filesystem::directory_iterator it(folder, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return;
            std::error_code item_ec;
            if (!it->is_regular_file(item_ec) || item_ec) continue;
            const auto p = it->path();
            const auto t = it->last_write_time(item_ec);
            if (item_ec) continue;
            // Clean up orphaned .tmp.* files left over by crashes without counting them as valid cache entries.
            const auto fname = p.filename().wstring();
            if (fname.find(L".tmp.") != std::wstring::npos) {
                if (now > t && (now - t) > std::chrono::minutes(5)) {
                    std::error_code rm_ec;
                    std::filesystem::remove(p, rm_ec);
                }
                continue;
            }
            entries.push_back({p, t});
        }
        if (entries.size() <= max_files) return;
        const size_t remove_count = entries.size() - max_files;
        std::nth_element(entries.begin(), entries.begin() + static_cast<ptrdiff_t>(remove_count), entries.end(),
            [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
        for (size_t i = 0; i < remove_count; ++i) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return;
            std::error_code rm_ec;
            std::filesystem::remove(entries[i].path, rm_ec);
        }
    } catch (...) {
    }
}

std::atomic<uint64_t> g_thumb_writes{0};
std::atomic<uint64_t> g_waveform_writes{0};
std::atomic_flag g_thumb_trim_busy = ATOMIC_FLAG_INIT;
std::atomic_flag g_waveform_trim_busy = ATOMIC_FLAG_INIT;

void atomic_replace_cache_file(const std::filesystem::path& tmp, const std::filesystem::path& target) {
    if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
    }
}

void ensure_cache_dir_once(const std::filesystem::path& dir, std::once_flag& flag) {
    std::call_once(flag, [&] {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    });
}

std::once_flag g_thumb_dir_once;
std::once_flag g_waveform_dir_once;

} // namespace

// Cache files are written to unique temp files and atomically swapped via MoveFileExW(MOVEFILE_REPLACE_EXISTING),
// so concurrent readers, parallel art workers, and background cache pruning operate lock-free with zero I/O stalls.
bool has_cached_thumb(const std::wstring& album_key) {
    try {
        auto path = thumb_cache_path(album_key);
        std::error_code ec;
        return !path.empty() && std::filesystem::is_regular_file(path, ec);
    } catch (...) {
        return false;
    }
}

std::vector<uint8_t> load_cached_thumb(const std::wstring& album_key) {
    try {
        auto path = thumb_cache_path(album_key);
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_regular_file(path, ec)) return {};
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        in.seekg(0, std::ios::end);
        auto sz = in.tellg();
        if (sz <= 0 || sz > 2 * 1024 * 1024) return {};
        std::vector<uint8_t> bytes(static_cast<size_t>(sz));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) return {};
        return bytes;
    } catch (...) {
        return {};
    }
}

void save_cached_thumb(const std::wstring& album_key, std::span<const uint8_t> bytes) {
    if (bytes.empty() || album_key.empty()) return;
    try {
        auto path = thumb_cache_path(album_key);
        if (path.empty()) return;
        ensure_cache_dir_once(path.parent_path(), g_thumb_dir_once);
        auto tmp = unique_tmp_path(path);
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            out.open(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
        }
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        const bool write_ok = static_cast<bool>(out);
        out.close();
        if (!write_ok) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp, rm_ec);
            return;
        }
        atomic_replace_cache_file(tmp, path);
        if ((g_thumb_writes.fetch_add(1, std::memory_order_relaxed) + 1) % 256 == 0 &&
            !g_shutting_down.load(std::memory_order_relaxed) &&
            !g_thumb_trim_busy.test_and_set(std::memory_order_acquire)) {
            struct Guard { ~Guard() { g_thumb_trim_busy.clear(std::memory_order_release); } } guard;
            trim_cache_folder(path.parent_path(), 2000, &g_shutting_down);
        }
    } catch (...) {
    }
}

void invalidate_cached_thumb(const std::wstring& album_key) {
    try {
        auto path = thumb_cache_path(album_key);
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::remove(path, ec);
    } catch (...) {
    }
}

std::shared_ptr<TrackWaveform> load_cached_waveform(const std::string& track_id, double duration) {
    try {
        auto path = waveform_cache_path(track_id);
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_regular_file(path, ec)) return nullptr;
        constexpr uintmax_t kExpectedBytes = sizeof(WaveformFileHeader) + sizeof(TrackWaveform::positive) * 3;
        if (std::filesystem::file_size(path, ec) != kExpectedBytes || ec) return nullptr;
        std::ifstream in(path, std::ios::binary);
        if (!in) return nullptr;
        WaveformFileHeader hdr{};
        if (!in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr))) return nullptr;
        if (hdr.magic != 0x4657414Du || hdr.version != 1u || hdr.columns != TrackWaveform::columns) return nullptr;
        if (duration > 0.0 && (!std::isfinite(hdr.duration) || std::abs(hdr.duration - duration) > 0.5)) return nullptr;
        auto wave = std::make_shared<TrackWaveform>();
        if (!in.read(reinterpret_cast<char*>(wave->positive.data()), sizeof(wave->positive)) ||
            !in.read(reinterpret_cast<char*>(wave->negative.data()), sizeof(wave->negative)) ||
            !in.read(reinterpret_cast<char*>(wave->rms.data()), sizeof(wave->rms))) {
            return nullptr;
        }
        for (size_t i = 0; i < TrackWaveform::columns; ++i) {
            if (!std::isfinite(wave->positive[i]) || !std::isfinite(wave->negative[i]) || !std::isfinite(wave->rms[i])) {
                return nullptr;
            }
            wave->positive[i] = std::clamp(wave->positive[i], 0.f, 1.f);
            wave->negative[i] = std::clamp(wave->negative[i], 0.f, 1.f);
            wave->rms[i] = std::clamp(wave->rms[i], 0.f, 1.f);
        }
        return wave;
    } catch (...) {
        return nullptr;
    }
}

void save_cached_waveform(const std::string& track_id, double duration, const TrackWaveform& waveform) {
    try {
        auto path = waveform_cache_path(track_id);
        if (path.empty()) return;
        ensure_cache_dir_once(path.parent_path(), g_waveform_dir_once);
        auto tmp = unique_tmp_path(path);
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            out.open(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return;
        }
        WaveformFileHeader hdr{};
        hdr.duration = duration;
        out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
        out.write(reinterpret_cast<const char*>(waveform.positive.data()), sizeof(waveform.positive));
        out.write(reinterpret_cast<const char*>(waveform.negative.data()), sizeof(waveform.negative));
        out.write(reinterpret_cast<const char*>(waveform.rms.data()), sizeof(waveform.rms));
        out.flush();
        const bool write_ok = static_cast<bool>(out);
        out.close();
        if (!write_ok) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp, rm_ec);
            return;
        }
        atomic_replace_cache_file(tmp, path);
        if ((g_waveform_writes.fetch_add(1, std::memory_order_relaxed) + 1) % 256 == 0 &&
            !g_shutting_down.load(std::memory_order_relaxed) &&
            !g_waveform_trim_busy.test_and_set(std::memory_order_acquire)) {
            struct Guard { ~Guard() { g_waveform_trim_busy.clear(std::memory_order_release); } } guard;
            trim_cache_folder(path.parent_path(), 2000, &g_shutting_down);
        }
    } catch (...) {
    }
}

void prune_disk_caches(const std::atomic<bool>* cancel) {
    auto dir = profile_dir();
    if (dir.empty()) return;
    if (cancel && cancel->load(std::memory_order_relaxed)) return;
    trim_cache_folder(dir / "cache" / "thumbs", 2000, cancel);
    if (cancel && cancel->load(std::memory_order_relaxed)) return;
    trim_cache_folder(dir / "cache" / "waveforms", 2000, cancel);
    // Sweep orphaned .tmp.* leftovers from interrupted saves in profile root & lyrics folder (>5 min old).
    auto sweep_stale_temps = [&](const std::filesystem::path& folder) {
        try {
            std::error_code ec;
            if (!std::filesystem::is_directory(folder, ec)) return;
            const auto now = std::filesystem::file_time_type::clock::now();
            auto it = std::filesystem::directory_iterator(folder, ec);
            auto end = std::filesystem::directory_iterator();
            for (; !ec && it != end; it.increment(ec)) {
                if (cancel && cancel->load(std::memory_order_relaxed)) return;
                std::error_code item_ec;
                if (!it->is_regular_file(item_ec) || item_ec) continue;
                const auto name = it->path().filename().wstring();
                if (name.find(L".tmp.") == std::wstring::npos) continue;
                const auto mtime = it->last_write_time(item_ec);
                if (!item_ec && now - mtime > std::chrono::minutes(5)) {
                    std::filesystem::remove(it->path(), item_ec);
                }
            }
        } catch (...) {
        }
    };
    sweep_stale_temps(dir);
    if (cancel && cancel->load(std::memory_order_relaxed)) return;
    sweep_stale_temps(dir / "lyrics");
}

FloatingWindowBounds load_floating_bounds() {
    FloatingWindowBounds bounds;
    if (auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        const auto raw = store->getConfigString("shix.floatingBounds");
        if (raw.is_valid() && raw->length() > 0) {
            int x = 0, y = 0, w = 0, h = 0;
            if (sscanf(raw->c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w >= 320 && h >= 280 && w <= 16384 && h <= 16384) {
                bounds.x = x;
                bounds.y = y;
                bounds.w = w;
                bounds.h = h;
                bounds.maximized = store->getConfigBool("shix.floatingMaximized", false);
                bounds.valid = true;
            }
        }
    }
    return bounds;
}

void save_floating_bounds(const FloatingWindowBounds& bounds) {
    if (!bounds.valid || bounds.w < 320 || bounds.h < 280) return;
    if (auto store = fb2k::configStore::tryGet(); store.is_valid()) {
        char buf[64]{};
        snprintf(buf, sizeof(buf), "%d,%d,%d,%d", bounds.x, bounds.y, bounds.w, bounds.h);
        store->setConfigString("shix.floatingBounds", buf);
        store->setConfigBool("shix.floatingMaximized", bounds.maximized);
    }
}

uint64_t revision() {
    return g_revision.load(std::memory_order_relaxed);
}

uint64_t favorites_revision() {
    return g_favorites_revision.load(std::memory_order_relaxed);
}

void register_notify_window(void* hwnd) {
    HWND w = static_cast<HWND>(hwnd);
    if (!w) return;
    std::lock_guard lock(g_notify_mutex);
    if (std::find(g_notify_windows.begin(), g_notify_windows.end(), w) == g_notify_windows.end()) {
        g_notify_windows.push_back(w);
    }
}

void unregister_notify_window(void* hwnd) {
    HWND w = static_cast<HWND>(hwnd);
    if (!w) return;
    std::lock_guard lock(g_notify_mutex);
    std::erase(g_notify_windows, w);
}

} // namespace amber::preferences
