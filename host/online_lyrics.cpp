#include "online_lyrics.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace amber {

struct OnlineLyricCancel::Impl {
    std::atomic<bool> cancelled{false};
    HANDLE cancel_event = nullptr;

    Impl() {
        cancel_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~Impl() {
        if (cancel_event) {
            CloseHandle(cancel_event);
            cancel_event = nullptr;
        }
    }

    void cancel_all() {
        cancelled.store(true, std::memory_order_release);
        if (cancel_event) SetEvent(cancel_event);
    }

    void reset() {
        cancelled.store(false, std::memory_order_release);
        if (cancel_event) ResetEvent(cancel_event);
    }
};

OnlineLyricCancel::OnlineLyricCancel() : impl(std::make_shared<Impl>()) {}
OnlineLyricCancel::~OnlineLyricCancel() { cancel(); }
void OnlineLyricCancel::cancel() { if (impl) impl->cancel_all(); }
void OnlineLyricCancel::reset() { if (impl) impl->reset(); }
bool OnlineLyricCancel::is_cancelled() const { return impl && impl->cancelled.load(std::memory_order_acquire); }

namespace {

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) return {};
    if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF &&
        static_cast<unsigned char>(utf8[1]) == 0xBB && static_cast<unsigned char>(utf8[2]) == 0xBF) {
        utf8.remove_prefix(3);
    }
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring trim_ws(std::wstring_view s) {
    const auto first = s.find_first_not_of(L" \t\r\n");
    if (first == std::wstring_view::npos) return {};
    const auto last = s.find_last_not_of(L" \t\r\n");
    return std::wstring(s.substr(first, last - first + 1));
}

bool has_cjk(std::wstring_view s) {
    for (wchar_t ch : s) {
        if ((ch >= 0x3040 && ch <= 0x30ff) || (ch >= 0x4e00 && ch <= 0x9fff) ||
            (ch >= 0xac00 && ch <= 0xd7af) || (ch >= 0x3400 && ch <= 0x4dbf)) {
            return true;
        }
    }
    return false;
}

bool has_synced_timestamps(std::wstring_view text) {
    int count = 0;
    for (size_t i = 0; i + 5 < text.size(); ++i) {
        if (text[i] == L'[' && std::iswdigit(text[i + 1]) && std::iswdigit(text[i + 2]) &&
            text[i + 3] == L':' && std::iswdigit(text[i + 4]) && std::iswdigit(text[i + 5])) {
            if (++count >= 2) return true;
        }
    }
    return false;
}

bool has_substantive_lyric_body(std::wstring_view text) {
    int non_empty_lines = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t end = text.find_first_of(L"\r\n", i);
        if (end == std::wstring_view::npos) end = text.size();
        std::wstring_view line = text.substr(i, end - i);
        // Strip leading [mm:ss.xx] tags
        while (!line.empty() && line.front() == L'[') {
            auto close = line.find(L']');
            if (close == std::wstring_view::npos) break;
            line.remove_prefix(close + 1);
        }
        if (!trim_ws(line).empty() && trim_ws(line) != L"//") {
            if (++non_empty_lines >= 2) return true;
        }
        i = end + 1;
    }
    return false;
}

bool contains_ascii_word(std::wstring_view text, std::wstring_view kw) {
    while (!kw.empty() && kw.front() == L' ') kw.remove_prefix(1);
    while (!kw.empty() && kw.back() == L' ') kw.remove_suffix(1);
    if (kw.empty()) return false;
    bool all_ascii = true;
    for (wchar_t c : kw) {
        if (c > 0x7F) { all_ascii = false; break; }
    }
    if (!all_ascii) return text.find(kw) != std::wstring_view::npos;
    auto is_alnum = [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9');
    };
    size_t pos = 0;
    while ((pos = text.find(kw, pos)) != std::wstring_view::npos) {
        const bool left_ok = (pos == 0) || !is_alnum(text[pos - 1]);
        const size_t end = pos + kw.size();
        const bool right_ok = (end >= text.size()) || !is_alnum(text[end]);
        if (left_ok && right_ok) return true;
        ++pos;
    }
    return false;
}

bool is_noise_tag(std::wstring_view inner) {
    const std::wstring norm = normalize_lyric_text(inner);
    if (norm.empty()) return false;
    static constexpr const wchar_t* kNoise[] = {
        L"remaster", L"remastered", L"live", L"feat", L"ft.", L"ft", L"version", L"ver.", L"ver",
        L"edit", L"edited", L"mix", L"remix", L"remixed", L"acoustic", L"instrumental", L"deluxe", L"bonus",
        L"explicit", L"mono", L"stereo", L"demo", L"single", L"radio", L"ost", L"tv size", L"off vocal",
        L"伴奏", L"纯音乐", L"现场", L"版", L"重制", L"精选", L"试听", L"合唱",
        L"主题曲", L"插曲", L"片尾曲", L"片头曲", L"电视剧", L"电影", L"综艺", L"原声"
    };
    for (const wchar_t* kw : kNoise) {
        if (contains_ascii_word(norm, kw)) return true;
    }
    // Pure 4-digit year like (2013) or (1999)
    if (norm.size() == 4 && std::all_of(norm.begin(), norm.end(), [](wchar_t c) { return std::iswdigit(c) != 0; })) {
        return true;
    }
    return false;
}

std::string url_encode_utf8(std::string_view utf8) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(utf8.size() * 2);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.append("%20");
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::string url_encode(std::wstring_view value) {
    return url_encode_utf8(wide_to_utf8(value));
}

std::string json_escape_utf8(std::string_view utf8) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(utf8.size() + 8);
    for (unsigned char c : utf8) {
        switch (c) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20) {
                out.append("\\u00");
                out.push_back(kHex[(c >> 4) & 0xF]);
                out.push_back(kHex[c & 0xF]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::string base64_decode(std::string_view input) {
    static constexpr int8_t kTable[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::string out;
    out.reserve((input.size() * 3) / 4);
    uint32_t val = 0;
    int bits = -8;
    for (unsigned char c : input) {
        const int8_t d = kTable[c];
        if (d == -1) continue;
        if (d == -2) break;
        val = (val << 6) | static_cast<uint32_t>(d);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<char>((val >> bits) & 0xFF));
            bits -= 8;
        }
    }
    return out;
}

// Minimal, safe, dependency-free JSON reader for API responses
struct JsonValue {
    enum class Type { null_t, bool_t, number_t, string_t, array_t, object_t } type = Type::null_t;
    double number = 0.0;
    std::string str;
    std::vector<JsonValue> arr;
    std::vector<std::pair<std::string, JsonValue>> obj;

    const JsonValue* get(std::string_view key) const {
        if (type != Type::object_t) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }
    std::string str_or(std::string_view key) const {
        const auto* v = get(key);
        return (v && v->type == Type::string_t) ? v->str : std::string{};
    }
    bool bool_or(std::string_view key, bool fallback = false) const {
        const auto* v = get(key);
        return (v && v->type == Type::bool_t) ? (v->number != 0.0) : fallback;
    }
    double num_or(std::string_view key, double fallback = 0.0) const {
        const auto* v = get(key);
        return (v && v->type == Type::number_t) ? v->number : fallback;
    }
};

struct JsonParser {
    std::string_view s;
    size_t i = 0;
    int depth = 0;

    void skip_ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }
    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool parse_hex4(uint32_t& out) {
        if (i + 4 > s.size()) return false;
        out = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s[i++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool parse_string(std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                char e = s[i++];
                switch (e) {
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
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                                const size_t saved = i;
                                i += 2;
                                uint32_t low = 0;
                                if (!parse_hex4(low)) return false;
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                    append_utf8(out, cp);
                                } else {
                                    // Unpaired high surrogate: emit replacement char and rewind to preserve following escape
                                    append_utf8(out, 0xFFFD);
                                    i = saved;
                                }
                            } else {
                                append_utf8(out, 0xFFFD);
                            }
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            append_utf8(out, 0xFFFD);
                        } else {
                            append_utf8(out, cp);
                        }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parse_value(JsonValue& out) {
        if (++depth > 32) { --depth; return false; }
        skip_ws();
        if (i >= s.size()) { --depth; return false; }
        const char c = s[i];
        bool ok = false;
        if (c == '"') {
            out.type = JsonValue::Type::string_t;
            ok = parse_string(out.str);
        } else if (c == '{') {
            out.type = JsonValue::Type::object_t;
            ++i;
            skip_ws();
            if (i < s.size() && s[i] == '}') { ++i; ok = true; }
            else {
                while (i < s.size()) {
                    skip_ws();
                    std::string key;
                    if (!parse_string(key)) break;
                    skip_ws();
                    if (i >= s.size() || s[i] != ':') break;
                    ++i;
                    JsonValue val;
                    if (!parse_value(val)) break;
                    out.obj.emplace_back(std::move(key), std::move(val));
                    skip_ws();
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    if (i < s.size() && s[i] == '}') { ++i; ok = true; }
                    break;
                }
            }
        } else if (c == '[') {
            out.type = JsonValue::Type::array_t;
            ++i;
            skip_ws();
            if (i < s.size() && s[i] == ']') { ++i; ok = true; }
            else {
                while (i < s.size()) {
                    JsonValue val;
                    if (!parse_value(val)) break;
                    out.arr.push_back(std::move(val));
                    skip_ws();
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    if (i < s.size() && s[i] == ']') { ++i; ok = true; }
                    break;
                }
            }
        } else if (c == 't' && s.substr(i, 4) == "true") {
            out.type = JsonValue::Type::bool_t;
            out.number = 1.0;
            i += 4;
            ok = true;
        } else if (c == 'f' && s.substr(i, 5) == "false") {
            out.type = JsonValue::Type::bool_t;
            out.number = 0.0;
            i += 5;
            ok = true;
        } else if (c == 'n' && s.substr(i, 4) == "null") {
            out.type = JsonValue::Type::null_t;
            i += 4;
            ok = true;
        } else if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            if (s[i] == '-') ++i;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            if (i < s.size() && s[i] == '.') {
                ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                ++i;
                if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            }
            double parsed = 0.0;
            const auto res = std::from_chars(s.data() + start, s.data() + i, parsed);
            if (res.ec == std::errc{} && res.ptr == s.data() + i && std::isfinite(parsed)) {
                out.type = JsonValue::Type::number_t;
                out.number = parsed;
                ok = true;
            } else {
                ok = false;
            }
        }
        --depth;
        return ok;
    }
};

bool parse_json(std::string_view text, JsonValue& out) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }
    JsonParser p{text, 0, 0};
    return p.parse_value(out);
}

struct WinHttpHandle {
    HINTERNET h = nullptr;
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET handle, OnlineLyricCancel::Impl* cancel_impl = nullptr)
        : h(handle) {
        if (h && cancel_impl && cancel_impl->cancelled.load(std::memory_order_acquire)) {
            WinHttpCloseHandle(h);
            h = nullptr;
        }
    }
    ~WinHttpHandle() { reset(); }
    void reset(HINTERNET next = nullptr, OnlineLyricCancel::Impl* next_cancel = nullptr) {
        if (h) WinHttpCloseHandle(h);
        h = next;
        if (h && next_cancel && next_cancel->cancelled.load(std::memory_order_acquire)) {
            WinHttpCloseHandle(h);
            h = nullptr;
        }
    }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    operator HINTERNET() const { return h; }
    explicit operator bool() const { return h != nullptr; }
};

struct AsyncReqState {
    std::atomic<int> refs{1};
    HANDLE step_event = nullptr;
    HANDLE closing_event = nullptr;
    std::atomic<DWORD> step_status{0};
    std::atomic<DWORD> bytes_avail{0};
    std::atomic<DWORD> bytes_read{0};
    std::atomic<bool> failed{false};
    std::string post_body;
    char read_buf[16384]{};

    AsyncReqState() {
        step_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        closing_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~AsyncReqState() {
        if (step_event) {
            CloseHandle(step_event);
            step_event = nullptr;
        }
        if (closing_event) {
            CloseHandle(closing_event);
            closing_event = nullptr;
        }
    }

    void add_ref() { refs.fetch_add(1, std::memory_order_relaxed); }
    void release() {
        if (refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete this;
        }
    }
};

void CALLBACK async_winhttp_callback(
    HINTERNET,
    DWORD_PTR context,
    DWORD internet_status,
    LPVOID status_info,
    DWORD status_info_len) {
    auto* st = reinterpret_cast<AsyncReqState*>(context);
    if (!st) return;
    if (internet_status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        HANDLE ev = st->closing_event;
        if (ev) SetEvent(ev);
        st->release();
        return;
    }
    switch (internet_status) {
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
        st->step_status.store(internet_status, std::memory_order_release);
        if (st->step_event) SetEvent(st->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
        if (status_info && status_info_len >= sizeof(DWORD)) {
            st->bytes_avail.store(*reinterpret_cast<const DWORD*>(status_info), std::memory_order_release);
        } else {
            st->bytes_avail.store(0, std::memory_order_release);
        }
        st->step_status.store(internet_status, std::memory_order_release);
        if (st->step_event) SetEvent(st->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        st->bytes_read.store(status_info_len, std::memory_order_release);
        st->step_status.store(internet_status, std::memory_order_release);
        if (st->step_event) SetEvent(st->step_event);
        break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
    case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE:
        st->failed.store(true, std::memory_order_release);
        st->step_status.store(internet_status, std::memory_order_release);
        if (st->step_event) SetEvent(st->step_event);
        break;
    default:
        break;
    }
}

struct HttpSessionPool {
    enum class TransportMode { unknown, auto_proxy, no_proxy, offline };
    OnlineLyricCancel::Impl* cancel = nullptr;
    WinHttpHandle auto_session;
    WinHttpHandle direct_session;
    TransportMode mode = TransportMode::unknown;
    std::map<std::wstring, int> host_failures;
    std::set<std::wstring> dead_hosts;
    std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    std::chrono::steady_clock::time_point provider_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);

    HINTERNET get_session(DWORD access_type) {
        WinHttpHandle& slot = (access_type == WINHTTP_ACCESS_TYPE_NO_PROXY) ? direct_session : auto_session;
        if (!slot) {
            HINTERNET raw = WinHttpOpen(L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) ShixAudio/0.2",
                access_type, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
            slot.reset(raw, cancel);
            if (slot) WinHttpSetTimeouts(slot, 1800, 2200, 2500, 2500);
        }
        return slot;
    }
};

thread_local HttpSessionPool* g_tls_http_pool = nullptr;

std::string http_request_text(
    const wchar_t* host,
    const std::wstring& path_and_query,
    bool https,
    const wchar_t* method,
    const wchar_t* extra_headers,
    std::string_view request_body,
    const std::function<bool()>& should_abort) {
    HttpSessionPool local_pool;
    HttpSessionPool* pool = g_tls_http_pool ? g_tls_http_pool : &local_pool;
    auto remaining_ms = [&](std::chrono::steady_clock::time_point req_deadline) -> DWORD {
        const auto now = std::chrono::steady_clock::now();
        const auto cap = std::min({pool->deadline, pool->provider_deadline, req_deadline});
        if (now >= cap) return 0;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(cap - now).count();
        return static_cast<DWORD>(std::clamp<int64_t>(ms, 1, 3500));
    };
    auto aborted = [&]() {
        const auto now = std::chrono::steady_clock::now();
        return (should_abort && should_abort()) ||
               (pool->cancel && pool->cancel->cancelled.load(std::memory_order_acquire)) ||
               now >= pool->deadline || now >= pool->provider_deadline;
    };
    const std::wstring host_key(host ? host : L"");
    if (aborted() || pool->mode == HttpSessionPool::TransportMode::offline ||
        pool->dead_hosts.count(host_key) != 0) return {};

    auto try_fetch = [&](DWORD access_type, bool& transport_failed) -> std::string {
        transport_failed = false;
        if (aborted()) return {};
        const auto req_deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
        HINTERNET session = pool->get_session(access_type);
        if (!session) {
            transport_failed = true;
            return {};
        }

        const INTERNET_PORT port = https ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
        WinHttpHandle connect(WinHttpConnect(session, host, port, 0), pool->cancel);
        if (!connect) {
            transport_failed = true;
            return {};
        }

        const DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
        WinHttpHandle req(WinHttpOpenRequest(connect, method, path_and_query.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags), pool->cancel);
        if (!req) {
            transport_failed = true;
            return {};
        }

        DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(req, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof(decomp));
        DWORD redirect_policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_policy, sizeof(redirect_policy));

        if (extra_headers && *extra_headers) {
            WinHttpAddRequestHeaders(req, extra_headers, static_cast<DWORD>(-1L),
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
        }

        auto* st = new AsyncReqState();
        bool callback_installed = false;
        struct StateReleaser {
            WinHttpHandle* req_ptr;
            AsyncReqState* ptr;
            bool* installed;
            ~StateReleaser() {
                if (req_ptr) req_ptr->reset();
                if (ptr && installed && *installed && ptr->closing_event) {
                    WaitForSingleObject(ptr->closing_event, 300);
                }
                if (ptr) ptr->release();
            }
        } st_guard{&req, st, &callback_installed};
        if (!st->step_event || !st->closing_event) {
            transport_failed = true;
            return {};
        }

        DWORD_PTR ctx = reinterpret_cast<DWORD_PTR>(st);
        if (!WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &ctx, sizeof(ctx))) {
            transport_failed = true;
            return {};
        }
        st->add_ref(); // Held by WinHTTP until WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING
        if (WinHttpSetStatusCallback(req, &async_winhttp_callback,
                WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES |
                WINHTTP_CALLBACK_FLAG_SECURE_FAILURE, 0) == WINHTTP_INVALID_STATUS_CALLBACK) {
            st->release();
            transport_failed = true;
            return {};
        }
        callback_installed = true;

        auto wait_for_status = [&](DWORD expected) -> bool {
            HANDLE cancel_ev = pool->cancel ? pool->cancel->cancel_event : nullptr;
            for (;;) {
                if (aborted()) return false;
                const DWORD timeout = remaining_ms(req_deadline);
                if (timeout == 0) {
                    transport_failed = true;
                    return false;
                }
                const DWORD slice = should_abort ? std::min<DWORD>(timeout, 150) : timeout;
                DWORD wr = WAIT_FAILED;
                if (cancel_ev) {
                    HANDLE handles[2] = {st->step_event, cancel_ev};
                    wr = WaitForMultipleObjects(2, handles, FALSE, slice);
                } else {
                    wr = WaitForSingleObject(st->step_event, slice);
                }
                if (wr == WAIT_OBJECT_0) {
                    if (st->failed.load(std::memory_order_acquire) ||
                        st->step_status.load(std::memory_order_acquire) != expected) {
                        transport_failed = true;
                        return false;
                    }
                    return true;
                }
                if (wr == WAIT_OBJECT_0 + 1) {
                    return false;
                }
                if (wr == WAIT_TIMEOUT) {
                    if (should_abort && should_abort()) return false;
                    if (remaining_ms(req_deadline) == 0) {
                        transport_failed = true;
                        return false;
                    }
                    continue;
                }
                transport_failed = true;
                return false;
            }
        };

        if (aborted()) return {};
        st->step_status.store(0, std::memory_order_release);
        if (!request_body.empty()) st->post_body.assign(request_body);
        LPVOID body_ptr = st->post_body.empty() ? WINHTTP_NO_REQUEST_DATA : st->post_body.data();
        const DWORD body_len = static_cast<DWORD>(st->post_body.size());
        if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, body_ptr, body_len, body_len, ctx) ||
            !wait_for_status(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE)) {
            if (!aborted()) transport_failed = true;
            return {};
        }

        st->step_status.store(0, std::memory_order_release);
        if (!WinHttpReceiveResponse(req, nullptr) ||
            !wait_for_status(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)) {
            if (!aborted()) transport_failed = true;
            return {};
        }

        DWORD status = 0;
        DWORD status_size = sizeof(status);
        if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) ||
            status < 200 || status >= 300) {
            return {};
        }

        std::string body;
        constexpr size_t kMaxBytes = 512 * 1024;
        for (;;) {
            if (aborted()) return {};
            st->step_status.store(0, std::memory_order_release);
            st->bytes_avail.store(0, std::memory_order_release);
            if (!WinHttpQueryDataAvailable(req, nullptr) ||
                !wait_for_status(WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE)) {
                if (!aborted()) transport_failed = true;
                return {};
            }
            const DWORD avail = st->bytes_avail.load(std::memory_order_acquire);
            if (avail == 0) break;
            if (body.size() + avail > kMaxBytes) {
                return {};
            }
            DWORD remaining = avail;
            while (remaining > 0) {
                if (aborted()) return {};
                const DWORD chunk = std::min<DWORD>(remaining, static_cast<DWORD>(sizeof(st->read_buf)));
                st->step_status.store(0, std::memory_order_release);
                st->bytes_read.store(0, std::memory_order_release);
                if (!WinHttpReadData(req, st->read_buf, chunk, nullptr) ||
                    !wait_for_status(WINHTTP_CALLBACK_STATUS_READ_COMPLETE)) {
                    if (!aborted()) transport_failed = true;
                    return {};
                }
                const DWORD read = st->bytes_read.load(std::memory_order_acquire);
                if (read == 0) {
                    remaining = 0;
                    break;
                }
                if (body.size() + read > kMaxBytes) return {};
                body.append(st->read_buf, read);
                remaining = read >= remaining ? 0 : (remaining - read);
            }
        }
        return body;
    };

    auto record_host_failure = [&]() {
        if (aborted()) return;
        if (++pool->host_failures[host_key] >= 2) {
            pool->dead_hosts.insert(host_key);
            if (pool->dead_hosts.size() >= 2) {
                pool->mode = HttpSessionPool::TransportMode::offline;
            }
        }
    };
    auto record_host_success = [&]() {
        pool->host_failures.erase(host_key);
    };

    bool transport_failed = false;
    if (pool->mode == HttpSessionPool::TransportMode::no_proxy) {
        std::string body = try_fetch(WINHTTP_ACCESS_TYPE_NO_PROXY, transport_failed);
        if (!transport_failed) record_host_success();
        else record_host_failure();
        return body;
    }
    if (pool->mode == HttpSessionPool::TransportMode::auto_proxy) {
        std::string body = try_fetch(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, transport_failed);
        if (!transport_failed) record_host_success();
        else record_host_failure();
        return body;
    }

    std::string body = try_fetch(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, transport_failed);
    if (!transport_failed) {
        pool->mode = HttpSessionPool::TransportMode::auto_proxy;
        record_host_success();
        return body;
    }
    if (aborted()) return {};

    bool direct_failed = false;
    body = try_fetch(WINHTTP_ACCESS_TYPE_NO_PROXY, direct_failed);
    if (!direct_failed) {
        pool->mode = HttpSessionPool::TransportMode::no_proxy;
        record_host_success();
        return body;
    }
    record_host_failure();
    return {};
}

std::string http_get_text(
    const wchar_t* host,
    const std::wstring& path_and_query,
    bool https,
    const wchar_t* extra_headers,
    const std::function<bool()>& should_abort) {
    return http_request_text(host, path_and_query, https, L"GET", extra_headers, {}, should_abort);
}

std::string http_post_text(
    const wchar_t* host,
    const std::wstring& path_and_query,
    bool https,
    const wchar_t* extra_headers,
    std::string_view body,
    const std::function<bool()>& should_abort) {
    return http_request_text(host, path_and_query, https, L"POST", extra_headers, body, should_abort);
}

bool is_placeholder_lyric(std::wstring_view text) {
    return text.find(L"纯音乐，请欣赏") != std::wstring_view::npos ||
           text.find(L"纯音乐,请欣赏") != std::wstring_view::npos ||
           text.find(L"没有填词的纯音乐") != std::wstring_view::npos;
}

std::wstring to_simplified_chinese(std::wstring_view value) {
    if (value.empty()) return {};
    int len = LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE,
        value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr, 0);
    if (len <= 0) return std::wstring(value);
    std::wstring buf(static_cast<size_t>(len), L'\0');
    if (LCMapStringEx(L"zh-CN", LCMAP_SIMPLIFIED_CHINESE,
            value.data(), static_cast<int>(value.size()), buf.data(), len, nullptr, nullptr, 0) > 0) {
        return buf;
    }
    return std::wstring(value);
}

std::wstring decode_html_entities(std::wstring_view text) {
    if (text.find(L'&') == std::wstring_view::npos) return std::wstring(text);
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (text[i] == L'&') {
            const size_t semi = text.find(L';', i + 1);
            if (semi != std::wstring_view::npos && semi - i <= 10) {
                const std::wstring_view ent = text.substr(i + 1, semi - i - 1);
                if (ent == L"apos") { out.push_back(L'\''); i = semi + 1; continue; }
                if (ent == L"quot") { out.push_back(L'"'); i = semi + 1; continue; }
                if (ent == L"amp") { out.push_back(L'&'); i = semi + 1; continue; }
                if (ent == L"lt") { out.push_back(L'<'); i = semi + 1; continue; }
                if (ent == L"gt") { out.push_back(L'>'); i = semi + 1; continue; }
                if (ent == L"nbsp") { out.push_back(L' '); i = semi + 1; continue; }
                if (!ent.empty() && ent[0] == L'#') {
                    uint32_t code = 0;
                    bool ok = false;
                    if (ent.size() > 2 && (ent[1] == L'x' || ent[1] == L'X')) {
                        ok = true;
                        for (size_t k = 2; k < ent.size(); ++k) {
                            wchar_t c = ent[k];
                            if (code > 0x10FFFFu) { ok = false; break; }
                            code <<= 4;
                            if (c >= L'0' && c <= L'9') code |= static_cast<uint32_t>(c - L'0');
                            else if (c >= L'a' && c <= L'f') code |= static_cast<uint32_t>(c - L'a' + 10);
                            else if (c >= L'A' && c <= L'F') code |= static_cast<uint32_t>(c - L'A' + 10);
                            else { ok = false; break; }
                        }
                    } else if (ent.size() > 1) {
                        ok = true;
                        for (size_t k = 1; k < ent.size(); ++k) {
                            if (ent[k] >= L'0' && ent[k] <= L'9' && code <= 0x10FFFFu) {
                                code = code * 10 + static_cast<uint32_t>(ent[k] - L'0');
                            } else {
                                ok = false;
                                break;
                            }
                        }
                    }
                    if (ok && code > 0 && code <= 0x10FFFFu && !(code >= 0xD800u && code <= 0xDFFFu)) {
                        if (code <= 0xFFFFu) {
                            out.push_back(static_cast<wchar_t>(code));
                        } else {
                            code -= 0x10000u;
                            out.push_back(static_cast<wchar_t>(0xD800u + (code >> 10)));
                            out.push_back(static_cast<wchar_t>(0xDC00u + (code & 0x3FFu)));
                        }
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        out.push_back(text[i++]);
    }
    return out;
}

bool has_derivative_marker(std::wstring_view text) {
    const std::wstring norm = normalize_lyric_text(text);
    if (norm.empty()) return false;
    static constexpr const wchar_t* kMarkers[] = {
        L"live", L"现场", L"演唱会", L"伴奏", L"纯音乐", L"消音", L"ktv", L"karaoke",
        L"翻唱", L"翻自", L"cover", L"remix", L"dj版", L" dj", L"dj ", L"串烧", L"合集",
        L"钢琴版", L"吉他版", L"女声版", L"男声版", L"变速", L"加速", L"降调", L"慢速",
        L"试听", L"铃声", L"fragment", L"instrumental",
    };
    for (const wchar_t* kw : kMarkers) {
        if (contains_ascii_word(norm, kw)) return true;
    }
    return false;
}

int score_candidate(
    std::wstring_view target_title,
    std::wstring_view target_artist,
    double target_duration,
    std::wstring_view cand_title,
    std::wstring_view cand_artist,
    double cand_duration,
    bool synced) {
    int score = 0;
    const std::wstring tt_clean = lyric_loose_key(clean_lyric_title(target_title));
    const std::wstring ct_clean = lyric_loose_key(clean_lyric_title(cand_title));
    const std::wstring tt_strip = lyric_loose_key(strip_lyric_brackets(target_title));
    const std::wstring ct_strip = lyric_loose_key(strip_lyric_brackets(cand_title));
    if (tt_clean.empty() || ct_clean.empty()) return -100;

    if (tt_clean == ct_clean || (!tt_strip.empty() && tt_strip == ct_strip)) {
        score += 60;
    } else if (lyric_titles_match(target_title, cand_title)) {
        score += 36;
    } else {
        return -100; // Title must match
    }

    if (!target_artist.empty() && !cand_artist.empty()) {
        if (lyric_artists_match(target_artist, cand_artist)) {
            score += 32;
        } else {
            // Allow translated / Romanized artist names (e.g. Jay Chou vs 周杰伦) when title + duration align strongly
            score -= 6;
        }
    }

    // Penalize unsolicited live / karaoke / DJ / cover derivatives when the target title did not request them
    if (!has_derivative_marker(target_title) && has_derivative_marker(cand_title)) {
        score -= 35;
    }

    if (target_duration > 10.0 && cand_duration > 10.0) {
        const double diff = std::abs(target_duration - cand_duration);
        if (diff <= 2.5) score += 26;
        else if (diff <= 6.0) score += 16;
        else if (diff <= 14.0) score += 4;
        else if (diff > 35.0) score -= 45;
        else if (diff > 20.0) score -= 22;
    }

    if (synced) score += 18;
    return score;
}

OnlineLyricResult query_lrclib(
    std::wstring_view title,
    std::wstring_view artist,
    std::wstring_view album,
    double duration_sec,
    const std::function<bool()>& should_abort) {
    OnlineLyricResult best;
    const std::wstring clean_t = clean_lyric_title(title);
    const std::wstring prim_a = primary_lyric_artist(artist);
    if (clean_t.empty()) return best;

    auto extract_item = [](const JsonValue& item, std::wstring& out_text, bool& out_synced) -> bool {
        if (item.bool_or("instrumental")) return false;
        const std::string synced = item.str_or("syncedLyrics");
        if (!synced.empty()) {
            std::wstring w = utf8_to_wide(synced);
            if (!is_placeholder_lyric(w) && has_synced_timestamps(w) && has_substantive_lyric_body(w)) {
                out_text = std::move(w);
                out_synced = true;
                return true;
            }
        }
        const std::string plain = item.str_or("plainLyrics");
        if (!plain.empty()) {
            std::wstring w = utf8_to_wide(plain);
            if (!is_placeholder_lyric(w) && has_substantive_lyric_body(w)) {
                out_text = std::move(w);
                out_synced = false;
                return true;
            }
        }
        return false;
    };

    // 1. Direct /api/get when artist & duration are available
    if (!prim_a.empty()) {
        std::string q = "/api/get?track_name=" + url_encode(clean_t) + "&artist_name=" + url_encode(prim_a);
        if (!album.empty()) q += "&album_name=" + url_encode(album);
        if (std::isfinite(duration_sec) && duration_sec > 5.0 && duration_sec < 86400.0) {
            q += "&duration=" + std::to_string(static_cast<int>(std::lround(duration_sec)));
        }
        const std::string body = http_get_text(L"lrclib.net", utf8_to_wide(q), true, nullptr, should_abort);
        JsonValue root;
        if (!body.empty() && parse_json(body, root) && root.type == JsonValue::Type::object_t) {
            std::wstring txt;
            bool synced = false;
            if (extract_item(root, txt, synced) && synced) {
                return {std::move(txt), L"LRCLIB", true};
            } else if (!txt.empty()) {
                best = {std::move(txt), L"LRCLIB", false};
            }
        }
    }

    // 2. Search /api/search with cleaned title + artist, then title-only fallback
    std::vector<std::string> queries;
    if (!prim_a.empty()) {
        queries.push_back("/api/search?track_name=" + url_encode(clean_t) + "&artist_name=" + url_encode(prim_a));
    }
    const std::wstring stripped_t = strip_lyric_brackets(title);
    if (!stripped_t.empty() && stripped_t != clean_t && !prim_a.empty()) {
        queries.push_back("/api/search?track_name=" + url_encode(stripped_t) + "&artist_name=" + url_encode(prim_a));
    }
    if (!prim_a.empty()) {
        queries.push_back("/api/search?q=" + url_encode(clean_t + L" " + prim_a));
    }
    queries.push_back("/api/search?q=" + url_encode(clean_t));

    int best_score = best.text.empty() ? 35 : 62;
    for (const auto& q : queries) {
        if (should_abort && should_abort()) return best;
        const std::string body = http_get_text(L"lrclib.net", utf8_to_wide(q), true, nullptr, should_abort);
        JsonValue root;
        if (body.empty() || !parse_json(body, root) || root.type != JsonValue::Type::array_t) continue;
        for (const auto& item : root.arr) {
            std::wstring txt;
            bool synced = false;
            if (!extract_item(item, txt, synced)) continue;
            const std::wstring ct = utf8_to_wide(item.str_or("trackName"));
            const std::wstring ca = utf8_to_wide(item.str_or("artistName"));
            const double cd = item.num_or("duration", 0.0);
            const int sc = score_candidate(title, artist, duration_sec, ct, ca, cd, synced);
            const int min_req = synced ? 45 : 70;
            if (sc >= min_req && sc > best_score) {
                best_score = sc;
                best = {std::move(txt), L"LRCLIB", synced};
                if (synced && sc >= 100) return best;
            }
        }
        if (best.synced && best_score >= 80) return best;
    }
    return best;
}

std::wstring filter_synced_lrc_track(std::wstring_view track_lrc) {
    if (track_lrc.empty() || !has_synced_timestamps(track_lrc)) return {};
    std::wstring out;
    out.reserve(track_lrc.size());
    size_t pos = 0;
    while (pos <= track_lrc.size()) {
        const size_t nl = track_lrc.find(L'\n', pos);
        auto line = nl == std::wstring_view::npos ? track_lrc.substr(pos) : track_lrc.substr(pos, nl - pos);
        if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
        const std::wstring trimmed = trim_ws(line);
        if (trimmed.size() >= 6 && trimmed[0] == L'[' && trimmed[1] >= L'0' && trimmed[1] <= L'9') {
            size_t body_pos = 0;
            bool has_ts = false;
            while (body_pos < trimmed.size() && trimmed[body_pos] == L'[') {
                const size_t close = trimmed.find(L']', body_pos + 1);
                if (close == std::wstring::npos) break;
                const auto tag = std::wstring_view(trimmed).substr(body_pos + 1, close - body_pos - 1);
                if (tag.size() >= 4 && tag[0] >= L'0' && tag[0] <= L'9' && tag.find(L':') != std::wstring_view::npos) {
                    has_ts = true;
                    body_pos = close + 1;
                } else {
                    break;
                }
            }
            if (has_ts) {
                const std::wstring body = trim_ws(std::wstring_view(trimmed).substr(body_pos));
                if (!body.empty() && body != L"//") {
                    if (!out.empty()) out.push_back(L'\n');
                    out.append(trimmed);
                }
            }
        }
        if (nl == std::wstring_view::npos) break;
        pos = nl + 1;
    }
    return out;
}

std::wstring merge_bilingual_lrc(std::wstring_view main_lrc, std::wstring_view trans_lrc, std::wstring_view roma_lrc = {}) {
    if (!has_synced_timestamps(main_lrc)) {
        return std::wstring(main_lrc);
    }
    // Keep only timestamped substantive romaji/translation lines so [offset:] metadata and "//" placeholders never pollute timing.
    // Order matches parse_lyrics() cluster convention: orig -> romaji -> translation.
    const std::wstring filtered_roma = filter_synced_lrc_track(roma_lrc);
    const std::wstring filtered_trans = filter_synced_lrc_track(trans_lrc);
    if (filtered_roma.empty() && filtered_trans.empty()) return std::wstring(main_lrc);
    std::wstring merged(main_lrc);
    if (!filtered_roma.empty()) {
        if (!merged.empty() && merged.back() != L'\n') merged.push_back(L'\n');
        merged.append(filtered_roma);
    }
    if (!filtered_trans.empty()) {
        if (!merged.empty() && merged.back() != L'\n') merged.push_back(L'\n');
        merged.append(filtered_trans);
    }
    return merged;
}

OnlineLyricResult query_netease(
    std::wstring_view title,
    std::wstring_view artist,
    double duration_sec,
    const std::function<bool()>& should_abort) {
    OnlineLyricResult best;
    const std::wstring clean_t = clean_lyric_title(title);
    const std::wstring prim_a = primary_lyric_artist(artist);
    if (clean_t.empty()) return best;

    const std::wstring simp_t = to_simplified_chinese(clean_t);
    const std::wstring simp_a = to_simplified_chinese(prim_a);
    const wchar_t* headers = L"Referer: https://music.163.com/\r\nCookie: os=pc; appver=2.9.7\r\nAccept: application/json\r\n";

    std::vector<std::wstring> searches;
    auto add_kw = [&](std::wstring kw) {
        kw = trim_ws(kw);
        if (!kw.empty() && std::find(searches.begin(), searches.end(), kw) == searches.end()) {
            searches.push_back(std::move(kw));
        }
    };
    if (!simp_a.empty()) add_kw(simp_t + L" " + simp_a);
    if (!prim_a.empty()) add_kw(clean_t + L" " + prim_a);
    const std::wstring stripped_t = to_simplified_chinese(strip_lyric_brackets(title));
    if (!stripped_t.empty() && stripped_t != simp_t) {
        add_kw(!simp_a.empty() ? (stripped_t + L" " + simp_a) : stripped_t);
    }
    add_kw(simp_t);

    struct SongCand {
        int64_t id = 0;
        int score = -100;
    };
    std::vector<SongCand> cands;

    auto collect_songs = [&](const JsonValue* songs) {
        if (!songs || songs->type != JsonValue::Type::array_t) return;
        for (const auto& song : songs->arr) {
            const double raw_id = song.num_or("id", 0.0);
            if (!std::isfinite(raw_id) || raw_id <= 0.0 || raw_id >= 9007199254740992.0) continue;
            const int64_t id = static_cast<int64_t>(raw_id);
            if (id <= 0) continue;
            const std::wstring ct = utf8_to_wide(song.str_or("name"));
            std::wstring ca;
            const JsonValue* artists = song.get("ar");
            if (!artists || artists->type != JsonValue::Type::array_t) artists = song.get("artists");
            if (artists && artists->type == JsonValue::Type::array_t) {
                for (const auto& a : artists->arr) {
                    const std::wstring name = utf8_to_wide(a.str_or("name"));
                    if (!name.empty()) {
                        if (!ca.empty()) ca += L" / ";
                        ca += name;
                    }
                }
            }
            double cd = song.num_or("dt", 0.0) / 1000.0;
            if (cd <= 0.0) cd = song.num_or("duration", 0.0) / 1000.0;
            const int sc = score_candidate(title, artist, duration_sec, ct, ca, cd, true);
            if (sc >= 50) {
                if (std::none_of(cands.begin(), cands.end(), [id](const SongCand& c) { return c.id == id; })) {
                    cands.push_back({id, sc});
                }
            }
        }
    };

    for (const auto& kw : searches) {
        if (should_abort && should_abort()) return best;
        // Prefer /api/cloudsearch/pc (avoids /api/search/get/web 406 throttling)
        const std::string pc_path = "/api/cloudsearch/pc?s=" + url_encode(kw) + "&type=1&limit=10";
        std::string body = http_get_text(L"music.163.com", utf8_to_wide(pc_path), true, headers, should_abort);
        JsonValue root;
        const JsonValue* songs = nullptr;
        if (!body.empty() && parse_json(body, root)) {
            const JsonValue* res = root.get("result");
            songs = res ? res->get("songs") : nullptr;
        }
        if (!songs || songs->type != JsonValue::Type::array_t || songs->arr.empty()) {
            const std::string web_path = "/api/search/get/web?s=" + url_encode(kw) + "&type=1&offset=0&total=true&limit=8";
            body = http_get_text(L"music.163.com", utf8_to_wide(web_path), true, headers, should_abort);
            root = {};
            if (!body.empty() && parse_json(body, root)) {
                const JsonValue* res = root.get("result");
                songs = res ? res->get("songs") : nullptr;
            }
        }
        collect_songs(songs);
        if (!cands.empty()) break;
    }

    std::sort(cands.begin(), cands.end(), [](const SongCand& a, const SongCand& b) { return a.score > b.score; });
    const size_t tries = std::min<size_t>(cands.size(), 4);
    for (size_t i = 0; i < tries; ++i) {
        if (should_abort && should_abort()) return best;
        const std::wstring lpath = L"/api/song/lyric?id=" + std::to_wstring(cands[i].id) + L"&lv=1&tv=1&rv=1";
        const std::string body = http_get_text(L"music.163.com", lpath, true, headers, should_abort);
        JsonValue root;
        if (body.empty() || !parse_json(body, root)) continue;
        const JsonValue* lrc = root.get("lrc");
        const std::wstring main_lrc = lrc ? utf8_to_wide(lrc->str_or("lyric")) : std::wstring{};
        if (is_placeholder_lyric(main_lrc) || !has_substantive_lyric_body(main_lrc)) continue;
        const JsonValue* tlrc = root.get("tlyric");
        const std::wstring trans_lrc = tlrc ? utf8_to_wide(tlrc->str_or("lyric")) : std::wstring{};
        const JsonValue* rlrc = root.get("romalrc");
        const std::wstring roma_lrc = rlrc ? utf8_to_wide(rlrc->str_or("lyric")) : std::wstring{};
        const bool synced = has_synced_timestamps(main_lrc);
        std::wstring combined = merge_bilingual_lrc(main_lrc, trans_lrc, roma_lrc);
        if (synced) {
            return {std::move(combined), L"网易云音乐", true};
        }
        if (best.text.empty()) {
            best = {std::move(combined), L"网易云音乐", false};
        }
    }
    return best;
}

OnlineLyricResult query_qqmusic(
    std::wstring_view title,
    std::wstring_view artist,
    double duration_sec,
    const std::function<bool()>& should_abort) {
    OnlineLyricResult best;
    const std::wstring clean_t = to_simplified_chinese(clean_lyric_title(title));
    const std::wstring prim_a = to_simplified_chinese(primary_lyric_artist(artist));
    if (clean_t.empty()) return best;

    const wchar_t* headers = L"Referer: https://y.qq.com/\r\nAccept: application/json\r\n";
    const wchar_t* post_headers =
        L"Referer: https://y.qq.com/\r\n"
        L"Origin: https://y.qq.com\r\n"
        L"Content-Type: application/json; charset=utf-8\r\n"
        L"Accept: application/json\r\n";
    std::vector<std::wstring> searches;
    if (!prim_a.empty()) searches.push_back(clean_t + L" " + prim_a);
    searches.push_back(clean_t);

    struct QqCand {
        std::string mid;
        int score = -100;
    };
    std::vector<QqCand> ranked;

    auto collect_qq_list = [&](const JsonValue* list) {
        if (!list || list->type != JsonValue::Type::array_t) return;
        for (const auto& item : list->arr) {
            std::string mid = item.str_or("mid");
            if (mid.empty()) mid = item.str_or("songmid");
            if (mid.empty()) continue;
            std::string raw_name = item.str_or("name");
            if (raw_name.empty()) raw_name = item.str_or("title");
            if (raw_name.empty()) raw_name = item.str_or("songname");
            const std::wstring ct = decode_html_entities(utf8_to_wide(raw_name));
            std::wstring ca;
            if (const JsonValue* singers = item.get("singer"); singers && singers->type == JsonValue::Type::array_t) {
                for (const auto& s : singers->arr) {
                    const std::wstring name = decode_html_entities(utf8_to_wide(s.str_or("name")));
                    if (!name.empty()) {
                        if (!ca.empty()) ca += L" / ";
                        ca += name;
                    }
                }
            }
            const double cd = item.num_or("interval", 0.0);
            const int sc = score_candidate(title, artist, duration_sec, ct, ca, cd, true);
            if (sc >= 50) {
                if (std::none_of(ranked.begin(), ranked.end(), [&](const QqCand& c) { return c.mid == mid; })) {
                    ranked.push_back({mid, sc});
                }
            }
        }
    };

    for (const auto& kw : searches) {
        if (should_abort && should_abort()) return best;
        const size_t before = ranked.size();

        // Primary path: u.y.qq.com/cgi-bin/musicu.fcg desktop search API
        const std::string payload =
            "{\"comm\":{\"ct\":\"19\",\"cv\":\"1859\",\"uin\":\"0\"},"
            "\"req\":{\"method\":\"DoSearchForQQMusicDesktop\",\"module\":\"music.search.SearchCgiService\","
            "\"param\":{\"grp\":1,\"num_per_page\":10,\"page_num\":1,\"query\":\"" +
            json_escape_utf8(wide_to_utf8(kw)) + "\",\"search_type\":0}}}";
        const std::string mbody = http_post_text(L"u.y.qq.com", L"/cgi-bin/musicu.fcg", true, post_headers, payload, should_abort);
        JsonValue mroot;
        if (!mbody.empty() && parse_json(mbody, mroot)) {
            const JsonValue* req_v = mroot.get("req");
            const JsonValue* data_v = req_v ? req_v->get("data") : nullptr;
            const JsonValue* body_v = data_v ? data_v->get("body") : nullptr;
            const JsonValue* song_v = body_v ? body_v->get("song") : nullptr;
            const JsonValue* list_v = song_v ? song_v->get("list") : nullptr;
            if (!list_v && body_v) list_v = body_v->get("item_song");
            collect_qq_list(list_v);
        }

        // Fallback path: legacy c.y.qq.com/soso/fcgi-bin/client_search_cp
        if (ranked.size() == before && !(should_abort && should_abort())) {
            const std::string path = "/soso/fcgi-bin/client_search_cp?w=" + url_encode(kw) + "&p=1&n=10&format=json";
            const std::string body = http_get_text(L"c.y.qq.com", utf8_to_wide(path), true, headers, should_abort);
            JsonValue root;
            if (!body.empty() && parse_json(body, root)) {
                const JsonValue* data = root.get("data");
                const JsonValue* song = data ? data->get("song") : nullptr;
                const JsonValue* list = song ? song->get("list") : nullptr;
                collect_qq_list(list);
            }
        }
        if (!ranked.empty()) break;
    }

    std::sort(ranked.begin(), ranked.end(), [](const QqCand& a, const QqCand& b) { return a.score > b.score; });
    const size_t tries = std::min<size_t>(ranked.size(), 3);
    for (size_t i = 0; i < tries; ++i) {
        if (should_abort && should_abort()) return best;
        const std::string lpath = "/lyric/fcgi-bin/fcg_query_lyric_new.fcg?songmid=" +
            url_encode_utf8(ranked[i].mid) + "&format=json&nobase64=1";
        const std::string lbody = http_get_text(L"c.y.qq.com", utf8_to_wide(lpath), true, headers, should_abort);
        JsonValue lroot;
        if (lbody.empty() || !parse_json(lbody, lroot)) continue;
        const std::wstring main_lrc = decode_html_entities(utf8_to_wide(lroot.str_or("lyric")));
        if (is_placeholder_lyric(main_lrc) || !has_substantive_lyric_body(main_lrc)) continue;
        const std::wstring trans_lrc = decode_html_entities(utf8_to_wide(lroot.str_or("trans")));
        const bool synced = has_synced_timestamps(main_lrc);
        std::wstring combined = merge_bilingual_lrc(main_lrc, trans_lrc);
        if (synced) {
            return {std::move(combined), L"QQ音乐", true};
        }
        if (best.text.empty()) {
            best = {std::move(combined), L"QQ音乐", false};
        }
    }
    return best;
}

OnlineLyricResult query_kugou(
    std::wstring_view title,
    std::wstring_view artist,
    double duration_sec,
    const std::function<bool()>& should_abort) {
    OnlineLyricResult best;
    const std::wstring clean_t = to_simplified_chinese(clean_lyric_title(title));
    const std::wstring prim_a = to_simplified_chinese(primary_lyric_artist(artist));
    if (clean_t.empty()) return best;

    std::vector<std::string> paths;
    if (!prim_a.empty()) {
        std::string p = "/search?ver=1&man=yes&client=pc&keyword=" + url_encode(prim_a + L" - " + clean_t);
        if (std::isfinite(duration_sec) && duration_sec > 5.0 && duration_sec < 86400.0) {
            p += "&duration=" + std::to_string(static_cast<int64_t>(std::llround(duration_sec * 1000.0)));
        }
        paths.push_back(std::move(p));
    }
    paths.push_back("/search?ver=1&man=yes&client=pc&keyword=" + url_encode(clean_t));

    struct KgCand {
        std::string id;
        std::string accesskey;
        int score = -100;
    };
    std::vector<KgCand> ranked;

    for (const auto& path : paths) {
        if (should_abort && should_abort()) return best;
        const std::string body = http_get_text(L"lyrics.kugou.com", utf8_to_wide(path), true, nullptr, should_abort);
        JsonValue root;
        if (body.empty() || !parse_json(body, root)) continue;
        const JsonValue* cands = root.get("candidates");
        if (!cands || cands->type != JsonValue::Type::array_t) continue;
        for (const auto& item : cands->arr) {
            const std::string id = item.str_or("id");
            const std::string key = item.str_or("accesskey");
            if (id.empty() || key.empty()) continue;
            const std::wstring ct = utf8_to_wide(item.str_or("song"));
            const std::wstring ca = utf8_to_wide(item.str_or("singer"));
            const double cd = item.num_or("duration", 0.0) / 1000.0;
            const int sc = score_candidate(title, artist, duration_sec, ct, ca, cd, true);
            if (sc >= 50) {
                if (std::none_of(ranked.begin(), ranked.end(), [&](const KgCand& c) { return c.id == id && c.accesskey == key; })) {
                    ranked.push_back({id, key, sc});
                }
            }
        }
        if (!ranked.empty()) break;
    }
    std::sort(ranked.begin(), ranked.end(), [](const KgCand& a, const KgCand& b) { return a.score > b.score; });

    const size_t tries = std::min<size_t>(ranked.size(), 3);
    for (size_t i = 0; i < tries; ++i) {
        if (should_abort && should_abort()) return best;
        const std::string dpath = "/download?ver=1&client=pc&id=" + url_encode_utf8(ranked[i].id) +
            "&accesskey=" + url_encode_utf8(ranked[i].accesskey) + "&fmt=lrc&charset=utf8";
        const std::string dbody = http_get_text(L"lyrics.kugou.com", utf8_to_wide(dpath), true, nullptr, should_abort);
        JsonValue droot;
        if (dbody.empty() || !parse_json(dbody, droot)) continue;
        const std::string b64 = droot.str_or("content");
        if (b64.empty()) continue;
        const std::wstring decoded = utf8_to_wide(base64_decode(b64));
        if (!has_substantive_lyric_body(decoded)) continue;
        const bool synced = has_synced_timestamps(decoded);
        if (synced) return {decoded, L"酷狗音乐", true};
        if (best.text.empty()) best = {decoded, L"酷狗音乐", false};
    }
    return best;
}

} // namespace

std::wstring normalize_lyric_text(std::wstring_view value) {
    if (value.empty()) return {};
    std::wstring mapped(value);
    const DWORD flags = LCMAP_SIMPLIFIED_CHINESE | LCMAP_HALFWIDTH | LCMAP_LOWERCASE;
    int len = LCMapStringEx(L"zh-CN", flags, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr, 0);
    if (len > 0) {
        std::wstring buf(static_cast<size_t>(len), L'\0');
        if (LCMapStringEx(L"zh-CN", flags, value.data(), static_cast<int>(value.size()), buf.data(), len, nullptr, nullptr, 0) > 0) {
            mapped = std::move(buf);
        }
    } else {
        int inv_len = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
            value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr, 0);
        if (inv_len > 0) {
            std::wstring buf(static_cast<size_t>(inv_len), L'\0');
            if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE,
                    value.data(), static_cast<int>(value.size()), buf.data(), inv_len, nullptr, nullptr, 0) > 0) {
                mapped = std::move(buf);
            }
        }
    }
    return trim_ws(mapped);
}

std::wstring lyric_loose_key(std::wstring_view value) {
    std::wstring low = normalize_lyric_text(value);
    if (low.empty()) return {};
    std::vector<WORD> types(low.size(), 0);
    const bool has_types = GetStringTypeW(CT_CTYPE1, low.data(), static_cast<int>(low.size()), types.data()) != FALSE;
    std::wstring out;
    out.reserve(low.size());
    for (size_t i = 0; i < low.size(); ++i) {
        const wchar_t ch = low[i];
        const bool keep = has_types
            ? ((types[i] & (C1_ALPHA | C1_DIGIT)) != 0)
            : (std::iswalnum(ch) || ch >= 0x2e80);
        if (keep) out.push_back(ch);
    }
    return out;
}

std::wstring strip_lyric_brackets(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    int depth_round = 0, depth_sq = 0, depth_cn = 0, depth_cnsq = 0;
    for (wchar_t ch : raw) {
        if (ch == L'(') { ++depth_round; continue; }
        if (ch == L')' && depth_round > 0) { --depth_round; continue; }
        if (ch == L'[') { ++depth_sq; continue; }
        if (ch == L']' && depth_sq > 0) { --depth_sq; continue; }
        if (ch == L'（') { ++depth_cn; continue; }
        if (ch == L'）' && depth_cn > 0) { --depth_cn; continue; }
        if (ch == L'【') { ++depth_cnsq; continue; }
        if (ch == L'】' && depth_cnsq > 0) { --depth_cnsq; continue; }
        if (depth_round == 0 && depth_sq == 0 && depth_cn == 0 && depth_cnsq == 0) {
            out.push_back(ch);
        }
    }
    std::wstring trimmed = trim_ws(out);
    return trimmed.empty() ? trim_ws(raw) : trimmed;
}

std::wstring clean_lyric_title(std::wstring_view raw) {
    std::wstring s = trim_ws(raw);
    if (s.empty()) return {};

    // Strip leading track-number prefixes like "01. ", "01 - ", "01、"
    size_t p = 0;
    while (p < s.size() && p < 3 && std::iswdigit(s[p])) ++p;
    if (p > 0 && p < s.size()) {
        size_t q = p;
        while (q < s.size() && s[q] == L' ') ++q;
        if (q < s.size() && (s[q] == L'.' || s[q] == L'-' || s[q] == L'、')) {
            ++q;
            while (q < s.size() && s[q] == L' ') ++q;
            if (q < s.size() && s.size() - q >= 2) {
                s = s.substr(q);
            }
        }
    }

    // Remove noise parenthetical / bracket segments anywhere in title
    std::wstring cleaned;
    cleaned.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        wchar_t open = s[i];
        wchar_t close = 0;
        if (open == L'(') close = L')';
        else if (open == L'[') close = L']';
        else if (open == L'（') close = L'）';
        else if (open == L'【') close = L'】';
        if (close != 0) {
            size_t end = s.find(close, i + 1);
            if (end != std::wstring::npos) {
                std::wstring_view inner(s.data() + i + 1, end - i - 1);
                if (is_noise_tag(inner)) {
                    i = end + 1;
                    continue;
                }
            }
        }
        cleaned.push_back(s[i++]);
    }
    s = trim_ws(cleaned);

    // Strip trailing " - Remastered..." / " - Live..." / " - feat...."
    for (const wchar_t* sep : {L" - ", L" – ", L" — "}) {
        size_t pos = s.rfind(sep);
        if (pos != std::wstring::npos && pos >= 2) {
            std::wstring_view tail(s.data() + pos + 3, s.size() - pos - 3);
            if (is_noise_tag(tail)) {
                s = trim_ws(std::wstring_view(s.data(), pos));
                break;
            }
        }
    }

    // Strip trailing " feat. ..." / " ft. ..." directly on s to avoid index drift from LCMAP_HALFWIDTH expansion
    auto find_feat_pos = [](std::wstring_view sv) -> size_t {
        auto fold = [](wchar_t c) -> wchar_t {
            if (c == L'　') return L' ';
            if (c >= L'Ａ' && c <= L'Ｚ') return static_cast<wchar_t>(c - L'Ａ' + L'a');
            if (c >= L'ａ' && c <= L'ｚ') return static_cast<wchar_t>(c - L'ａ' + L'a');
            if (c == L'．') return L'.';
            if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c - L'A' + L'a');
            return c;
        };
        auto match_at = [&](size_t pos, std::wstring_view lit) {
            if (pos + lit.size() > sv.size()) return false;
            for (size_t k = 0; k < lit.size(); ++k) {
                if (fold(sv[pos + k]) != lit[k]) return false;
            }
            return true;
        };
        for (size_t i = 2; i < sv.size(); ++i) {
            if (fold(sv[i]) != L' ') continue;
            if (match_at(i, L" feat.") || match_at(i, L" feat ") ||
                match_at(i, L" ft.") || match_at(i, L" ft ")) {
                return i;
            }
        }
        return std::wstring_view::npos;
    };
    if (size_t pos = find_feat_pos(s); pos != std::wstring_view::npos) {
        s = trim_ws(std::wstring_view(s.data(), pos));
    }

    return s.empty() ? trim_ws(raw) : s;
}

std::vector<std::wstring> split_lyric_artists(std::wstring_view raw) {
    std::vector<std::wstring> out;
    std::wstring s = trim_ws(raw);
    if (s.empty()) return out;

    auto push = [&](std::wstring_view piece) {
        std::wstring t = trim_ws(piece);
        if (!t.empty()) out.push_back(std::move(t));
    };

    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        const wchar_t ch = s[i];
        bool split = (ch == L'/' || ch == L';' || ch == L'、' || ch == L'×' || ch == L'&' || ch == L',' || ch == L'，');
        if (split) {
            push(std::wstring_view(s.data() + start, i - start));
            start = i + 1;
        }
    }
    push(std::wstring_view(s.data() + start, s.size() - start));

    // Also strip "feat. ..." from each token directly on tok (safe against LCMAP_HALFWIDTH expansion)
    auto fold = [](wchar_t c) -> wchar_t {
        if (c == L'　') return L' ';
        if (c >= L'Ａ' && c <= L'Ｚ') return static_cast<wchar_t>(c - L'Ａ' + L'a');
        if (c >= L'ａ' && c <= L'ｚ') return static_cast<wchar_t>(c - L'ａ' + L'a');
        if (c == L'．') return L'.';
        if (c >= L'A' && c <= L'Z') return static_cast<wchar_t>(c - L'A' + L'a');
        return c;
    };
    for (auto& tok : out) {
        auto match_at = [&](size_t pos, std::wstring_view lit) {
            if (pos + lit.size() > tok.size()) return false;
            for (size_t k = 0; k < lit.size(); ++k) {
                if (fold(tok[pos + k]) != lit[k]) return false;
            }
            return true;
        };
        for (size_t i = 2; i < tok.size(); ++i) {
            if (fold(tok[i]) == L' ' &&
                (match_at(i, L" feat.") || match_at(i, L" feat ") || match_at(i, L" ft.") || match_at(i, L" ft "))) {
                tok = trim_ws(std::wstring_view(tok.data(), i));
                break;
            }
        }
    }
    return out;
}

std::wstring primary_lyric_artist(std::wstring_view raw) {
    auto parts = split_lyric_artists(raw);
    if (!parts.empty()) return parts.front();
    return trim_ws(raw);
}

namespace {
bool loose_fuzzy_pair(std::wstring_view a, std::wstring_view b) {
    const auto ka = lyric_loose_key(a);
    const auto kb = lyric_loose_key(b);
    if (ka.empty() || kb.empty()) return false;
    if (ka == kb) return true;
    const auto& shorter = ka.size() <= kb.size() ? ka : kb;
    if (shorter.size() < 2) return false;
    bool ascii_only = true;
    for (wchar_t ch : shorter) {
        if (ch >= 0x80) { ascii_only = false; break; }
    }
    if (ascii_only && shorter.size() < 3) return false;
    return ka.find(kb) != std::wstring::npos || kb.find(ka) != std::wstring::npos;
}
} // namespace

bool lyric_titles_match(std::wstring_view a, std::wstring_view b) {
    if (loose_fuzzy_pair(a, b)) return true;
    const auto ca = clean_lyric_title(a);
    const auto cb = clean_lyric_title(b);
    if (loose_fuzzy_pair(ca, cb)) return true;
    const auto sa = strip_lyric_brackets(a);
    const auto sb = strip_lyric_brackets(b);
    return loose_fuzzy_pair(sa, sb);
}

bool lyric_artists_match(std::wstring_view a, std::wstring_view b) {
    if (loose_fuzzy_pair(a, b)) return true;
    const auto pa = split_lyric_artists(a);
    const auto pb = split_lyric_artists(b);
    for (const auto& xa : pa) {
        for (const auto& xb : pb) {
            if (loose_fuzzy_pair(xa, xb)) return true;
        }
    }
    return false;
}

OnlineLyricResult fetch_online_lyrics(
    std::wstring_view title,
    std::wstring_view artist,
    std::wstring_view album,
    double duration_sec,
    const std::function<bool()>& should_abort,
    OnlineLyricCancel* cancel) {
    if (title.empty() || (should_abort && should_abort()) || (cancel && cancel->is_cancelled())) return {};

    HttpSessionPool pool;
    pool.cancel = cancel ? cancel->impl.get() : nullptr;
    struct PoolGuard {
        HttpSessionPool* prev;
        explicit PoolGuard(HttpSessionPool* p) : prev(g_tls_http_pool) { g_tls_http_pool = p; }
        ~PoolGuard() { g_tls_http_pool = prev; }
    } pool_guard(&pool);

    auto aborted = [&]() {
        return (should_abort && should_abort()) || (cancel && cancel->is_cancelled());
    };

    // Split untagged "Artist - Title" filenames when artist metadata is empty
    std::wstring eff_title(title);
    std::wstring eff_artist(artist);
    if (trim_ws(eff_artist).empty()) {
        for (const wchar_t* sep : {L" - ", L" – ", L" — "}) {
            const size_t pos = eff_title.find(sep);
            if (pos != std::wstring::npos && pos >= 1 && pos + 3 < eff_title.size()) {
                const std::wstring left = trim_ws(std::wstring_view(eff_title.data(), pos));
                const std::wstring right = trim_ws(std::wstring_view(eff_title.data() + pos + 3, eff_title.size() - pos - 3));
                if (!left.empty() && !right.empty() && !is_noise_tag(right)) {
                    eff_artist = left;
                    eff_title = right;
                    break;
                }
            }
        }
    }

    const bool cjk_first = has_cjk(eff_title) || has_cjk(eff_artist);
    OnlineLyricResult fallback_plain;

    auto try_result = [&](OnlineLyricResult r) -> bool {
        if (r.text.empty()) return false;
        if (r.synced) {
            fallback_plain = std::move(r);
            return true;
        }
        if (fallback_plain.text.empty()) fallback_plain = std::move(r);
        return false;
    };

    auto run_provider = [&](auto fn) -> bool {
        if (g_tls_http_pool) {
            g_tls_http_pool->provider_deadline = std::min(
                g_tls_http_pool->deadline,
                std::chrono::steady_clock::now() + std::chrono::seconds(4));
        }
        return try_result(fn());
    };
    if (cjk_first) {
        if (run_provider([&] { return query_netease(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_qqmusic(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_kugou(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_lrclib(eff_title, eff_artist, album, duration_sec, aborted); })) return fallback_plain;
    } else {
        if (run_provider([&] { return query_lrclib(eff_title, eff_artist, album, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_netease(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_qqmusic(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
        if (aborted()) return {};
        if (run_provider([&] { return query_kugou(eff_title, eff_artist, duration_sec, aborted); })) return fallback_plain;
    }
    return fallback_plain;
}

} // namespace amber
