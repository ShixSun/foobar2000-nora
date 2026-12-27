#include <foobar2000/SDK/foobar2000.h>
#include "eslyric.h"
#include "online_lyrics.h"
#include "../views/native_view.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace amber {
namespace {
using Microsoft::WRL::ComPtr;
// CLSID from ESLyric's embedded automation type library. Access the factory of
// the already-loaded component, without registry registration or fixed paths.
constexpr CLSID kESLyricClass = {0x9e089429, 0x58b3, 0x4f58, {0xbf, 0x47, 0xa7, 0x65, 0xec, 0x05, 0x38, 0xe6}};

HRESULT invoke(IDispatch* object, const wchar_t* name, WORD flags, VARIANT* args = nullptr,
               UINT count = 0, VARIANT* result = nullptr) {
    if (!object) return E_POINTER;
    DISPID id{};
    LPOLESTR names[] = {const_cast<LPOLESTR>(name)};
    HRESULT hr = object->GetIDsOfNames(IID_NULL, names, 1, LOCALE_USER_DEFAULT, &id);
    if (FAILED(hr)) return hr;
    DISPPARAMS parameters{args, nullptr, count, 0};
    EXCEPINFO exception{};
    hr = object->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &parameters, result, &exception, nullptr);
    if (exception.pfnDeferredFillIn) exception.pfnDeferredFillIn(&exception);
    SysFreeString(exception.bstrSource);
    SysFreeString(exception.bstrDescription);
    SysFreeString(exception.bstrHelpFile);
    return hr;
}

std::wstring property(IDispatch* object, const wchar_t* name) {
    VARIANT value{};
    std::wstring out;
    if (SUCCEEDED(invoke(object, name, DISPATCH_PROPERTYGET, nullptr, 0, &value)) && value.vt == VT_BSTR && value.bstrVal)
        out.assign(value.bstrVal, SysStringLen(value.bstrVal));
    VariantClear(&value);
    return out;
}

std::wstring normalized(std::wstring value) {
    return normalize_lyric_text(value);
}

bool fuzzy_match(std::wstring_view a, std::wstring_view b) {
    return lyric_titles_match(a, b);
}

std::string menu_name(const char* text) {
    std::string name = text ? text : "";
    std::erase(name, '&');
    const std::string ellipsis = "\xe2\x80\xa6";
    while (!name.empty()) {
        if (name.ends_with(ellipsis)) name.resize(name.size() - ellipsis.size());
        else if (name.back() == '.' || name.back() == ' ') name.pop_back();
        else break;
    }
    for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return name;
}

bool is_search(const std::string& name) {
    if (name.find("filter") != std::string::npos || name.find("setting") != std::string::npos ||
        name.find("过滤") != std::string::npos || name.find("過濾") != std::string::npos ||
        name.find("设置") != std::string::npos || name.find("設置") != std::string::npos) {
        return false;
    }
    return name == "搜索歌词" || name == "搜尋歌詞" || name == "歌词搜索" || name == "歌詞搜尋" ||
           name == "搜索" || name == "搜尋" || name == "在线搜索" || name == "手动搜索" ||
           name == "search" || name == "search lyric" || name == "lyric search" || name == "search lyrics";
}

bool is_other_window(const std::string& name) {
    return name.find("desktop") != std::string::npos || name.find("floating") != std::string::npos ||
        name.find("桌面") != std::string::npos || name.find("悬浮") != std::string::npos ||
        name.find("懸浮") != std::string::npos;
}
} // namespace

struct ESLyricBridge::Inbox {
    std::mutex mutex;
    HWND window = nullptr;
    std::string track_id;
    std::wstring title, artist, path;
    std::vector<std::wstring> recent_titles;
    std::optional<ESLyricResult> pending;
    uint64_t track_set_ms = 0;
    bool requested = false;
    bool manual = false;
    bool alive = true;
};

struct ESLyricBridge::Subscribers {
    std::mutex mutex;
    std::vector<std::weak_ptr<Inbox>> panels;
};

struct ESLyricBridge::Connection {
    ComPtr<IDispatch> control, callback;
    bool callback_registered = false;
    std::shared_ptr<Subscribers> subscribers = std::make_shared<Subscribers>();
    void teardown() {
        try {
            if (control && callback_registered) {
                callback_registered = false;
                VARIANT empty{};
                empty.vt = VT_DISPATCH;
                invoke(control.Get(), L"SetPlayingLyricChangedCallback", DISPATCH_METHOD, &empty, 1);
            }
        } catch (...) {
            callback_registered = false;
        }
        control.Reset();
        callback.Reset();
    }
    ~Connection() {
        teardown();
    }
};

namespace {
std::atomic<bool> g_eslyric_shutting_down{false};
std::mutex g_eslyric_teardown_mutex;
std::function<void()> g_eslyric_teardown_fn;

class ESLyricShutdown : public initquit {
    void on_quit() override {
        g_eslyric_shutting_down.store(true, std::memory_order_release);
        std::function<void()> fn;
        {
            std::lock_guard lock(g_eslyric_teardown_mutex);
            fn = std::move(g_eslyric_teardown_fn);
        }
        if (fn) fn();
    }
};
initquit_factory_t<ESLyricShutdown> g_eslyric_shutdown_factory;
} // namespace

class ESLyricBridge::Callback final : public IDispatch {
public:
    explicit Callback(std::shared_ptr<Subscribers> subscribers) : subscribers_(std::move(subscribers)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDispatch) return E_NOINTERFACE;
        *out = static_cast<IDispatch*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG refs = --refs_;
        if (!refs) delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count) override { if (!count) return E_POINTER; *count = 0; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR*, UINT count, LCID, DISPID* ids) override {
        if (!ids || count != 1) return DISP_E_UNKNOWNNAME;
        *ids = DISPID_VALUE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS* parameters,
                                      VARIANT* result, EXCEPINFO*, UINT*) override {
        if (result) VariantInit(result);
        if (g_eslyric_shutting_down.load(std::memory_order_acquire)) return S_OK;
        if (!parameters || parameters->cArgs != 1 || !parameters->rgvarg) return DISP_E_BADPARAMCOUNT;
        try {
            VARIANT value{};
            if (FAILED(VariantCopyInd(&value, &parameters->rgvarg[0]))) return DISP_E_TYPEMISMATCH;
            ComPtr<IDispatch> metadata;
            if (value.vt == VT_DISPATCH) metadata = value.pdispVal;
            else if (value.vt == VT_UNKNOWN && value.punkVal) value.punkVal->QueryInterface(IID_PPV_ARGS(&metadata));
            VariantClear(&value);
            if (!metadata) return S_OK;
            ESLyricResult lyric;
            lyric.title = property(metadata.Get(), L"title");
            lyric.artist = property(metadata.Get(), L"artist");
            lyric.album = property(metadata.Get(), L"album");
            lyric.text = property(metadata.Get(), L"lyricText");
            lyric.source = property(metadata.Get(), L"source");
            lyric.location = property(metadata.Get(), L"location");
            if (lyric.text.empty() || lyric.text.size() > 1024 * 1024) return S_OK;
            const bool has_non_space = std::any_of(lyric.text.begin(), lyric.text.end(),
                [](wchar_t ch) { return !std::iswspace(ch); });
            if (!has_non_space) return S_OK;
            VARIANT local{};
            if (SUCCEEDED(invoke(metadata.Get(), L"isLocal", DISPATCH_PROPERTYGET, nullptr, 0, &local)))
                lyric.local = local.vt == VT_BOOL && local.boolVal != VARIANT_FALSE;
            VariantClear(&local);
            std::vector<std::shared_ptr<Inbox>> panels;
            {
                std::lock_guard lock(subscribers_->mutex);
                for (const auto& weak : subscribers_->panels) if (auto panel = weak.lock()) panels.push_back(std::move(panel));
            }
            for (const auto& panel : panels) deliver(panel, lyric);
            return S_OK;
        } catch (...) { return E_FAIL; }
    }
private:
    static void deliver(const std::shared_ptr<Inbox>& inbox, ESLyricResult lyric) {
        std::lock_guard lock(inbox->mutex);
        if (!inbox->alive || inbox->track_id.empty()) return;
        // ESLyric's file source can return a filename as its title. Match
        // that file to this track before applying the metadata check.
        bool matching_file = false;
        if (lyric.local && !lyric.location.empty()) {
            const size_t hash_pos = inbox->track_id.rfind('#');
            const bool has_subsong = hash_pos != std::string::npos && hash_pos + 1 < inbox->track_id.size() &&
                inbox->track_id.substr(hash_pos + 1) != "0";
            auto norm_path_str = [](std::wstring p) {
                for (auto& ch : p) if (ch == L'/') ch = L'\\';
                return normalized(std::move(p));
            };
            const std::filesystem::path loc_path(lyric.location);
            const auto filename = normalized(loc_path.stem().wstring());
            if (!has_subsong && !inbox->path.empty() && !filename.empty()) {
                const std::filesystem::path track_p(inbox->path);
                const auto track_dir = norm_path_str(track_p.parent_path().wstring());
                const auto loc_dir = norm_path_str(loc_path.parent_path().wstring());
                const auto track_stem = normalized(track_p.stem().wstring());
                if (!track_stem.empty() && track_dir == loc_dir && filename == track_stem) {
                    matching_file = true;
                }
            }
            auto safe_name = [](std::wstring name) {
                for (auto& ch : name) if (ch < 32 || std::wstring_view(L"<>:\"/\\|?*").find(ch) != std::wstring_view::npos) ch = L'_';
                return normalized(std::move(name));
            };
            if (!filename.empty() && !inbox->title.empty()) {
                const auto safe_title = safe_name(inbox->title);
                if ((!safe_title.empty() && filename == safe_title) || lyric_titles_match(filename, inbox->title)) {
                    matching_file = true;
                }
                if (!matching_file && !inbox->artist.empty()) {
                    const auto a_dash = safe_name(inbox->artist + L" - " + inbox->title);
                    const auto a_tight = safe_name(inbox->artist + L"-" + inbox->title);
                    if ((!a_dash.empty() && filename == a_dash) || (!a_tight.empty() && filename == a_tight)) {
                        matching_file = true;
                    }
                }
            }
        }
        // Accept genuine ESLyric matches across Traditional/Simplified Chinese, version suffixes,
        // Romanized/localized artist aliases, or tagless script results, while still rejecting
        // late async callbacks that clearly belong to a previously played track.
        const bool settled_selection = inbox->track_set_ms > 0 && (GetTickCount64() - inbox->track_set_ms) >= 1200;
        const std::wstring norm_lyric_title = lyric.title.empty() ? std::wstring{} : normalized(lyric.title);
        const std::wstring norm_inbox_title = inbox->title.empty() ? std::wstring{} : normalized(inbox->title);
        const bool title_ok = !norm_lyric_title.empty() &&
            (norm_lyric_title == norm_inbox_title || lyric_titles_match(lyric.title, inbox->title));
        const bool artist_ok = lyric.artist.empty() || inbox->artist.empty() ||
            normalized(lyric.artist) == normalized(inbox->artist) || lyric_artists_match(lyric.artist, inbox->artist);
        bool matches_previous = false;
        if (!title_ok && !norm_lyric_title.empty()) {
            for (const auto& prev : inbox->recent_titles) {
                const auto norm_prev = normalized(prev);
                if (norm_lyric_title == norm_prev || lyric_titles_match(lyric.title, prev)) {
                    matches_previous = true;
                    break;
                }
            }
        }
        if (!inbox->manual && !matching_file && matches_previous) return;
        const bool tagless_ok = norm_lyric_title.empty() && (lyric.local || settled_selection || inbox->requested);
        const bool settled_relaxed = settled_selection && !inbox->artist.empty() && !lyric.artist.empty() && artist_ok;
        if (!inbox->manual && !matching_file && !title_ok && !tagless_ok && !settled_relaxed) return;
        lyric.track_id = inbox->track_id;
        lyric.manual = inbox->manual;
        if (lyric.local && inbox->pending && inbox->pending->text == lyric.text && !inbox->pending->local)
            lyric.source = inbox->pending->source;
        inbox->pending = std::move(lyric);
        if (inbox->window) PostMessageW(inbox->window, kHostNotifyMessage, 0, 0);
    }
    std::atomic<ULONG> refs_{1};
    std::shared_ptr<Subscribers> subscribers_;
};

ESLyricBridge::ESLyricBridge() : inbox_(std::make_shared<Inbox>()) {}
ESLyricBridge::~ESLyricBridge() { disconnect(); }

bool ESLyricBridge::connected() const {
    return connection_ && connection_->control != nullptr;
}

bool ESLyricBridge::connect(HWND window) {
    {
        std::lock_guard lock(inbox_->mutex);
        inbox_->window = window;
        inbox_->alive = true;
    }
    if (g_eslyric_shutting_down.load(std::memory_order_acquire)) return false;
    if (connection_) return true;
    // All panel lifecycle operations happen on the foobar UI thread.
    static std::weak_ptr<Connection> shared;
    auto connection = shared.lock();
    if (!connection) {
        const HMODULE module = GetModuleHandleW(L"foo_uie_eslyric.dll");
        if (!module) return false;
        using Factory = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, LPVOID*);
        const auto get_factory = reinterpret_cast<Factory>(GetProcAddress(module, "DllGetClassObject"));
        if (!get_factory) return false;
        connection = std::make_shared<Connection>();
        ComPtr<IClassFactory> factory;
        if (FAILED(get_factory(kESLyricClass, IID_PPV_ARGS(&factory))) ||
            FAILED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&connection->control)))) return false;
        connection->callback.Attach(new Callback(connection->subscribers));
        VARIANT callback{};
        callback.vt = VT_DISPATCH;
        callback.pdispVal = connection->callback.Get();
        if (FAILED(invoke(connection->control.Get(), L"SetPlayingLyricChangedCallback", DISPATCH_METHOD, &callback, 1))) return false;
        connection->callback_registered = true;
        shared = connection;
        std::weak_ptr<Connection> weak_conn = connection;
        std::lock_guard lock(g_eslyric_teardown_mutex);
        g_eslyric_teardown_fn = [weak_conn] {
            if (auto c = weak_conn.lock()) c->teardown();
            shared.reset();
        };
    }
    connection_ = std::move(connection);
    std::lock_guard lock(connection_->subscribers->mutex);
    connection_->subscribers->panels.push_back(inbox_);
    return true;
}

void ESLyricBridge::disconnect() {
    {
        std::lock_guard lock(inbox_->mutex);
        inbox_->alive = false;
        inbox_->window = nullptr;
        inbox_->pending.reset();
    }
    if (connection_) {
        std::lock_guard lock(connection_->subscribers->mutex);
        std::erase_if(connection_->subscribers->panels, [&](const auto& weak) {
            const auto panel = weak.lock();
            return !panel || panel == inbox_;
        });
    }
    connection_.reset();
}

void ESLyricBridge::track(std::string id, std::wstring title, std::wstring artist, std::wstring path) {
    std::lock_guard lock(inbox_->mutex);
    if (id != inbox_->track_id || title != inbox_->title || artist != inbox_->artist) {
        if (!inbox_->title.empty() && inbox_->title != title) {
            inbox_->recent_titles.push_back(inbox_->title);
            if (inbox_->recent_titles.size() > 8) inbox_->recent_titles.erase(inbox_->recent_titles.begin());
        }
        inbox_->pending.reset();
        inbox_->requested = false;
        inbox_->manual = false;
        inbox_->track_set_ms = GetTickCount64();
    }
    inbox_->track_id = std::move(id);
    inbox_->title = std::move(title);
    inbox_->artist = std::move(artist);
    inbox_->path = std::move(path);
}

void ESLyricBridge::set_manual(bool manual) {
    std::string active_id;
    {
        std::lock_guard lock(inbox_->mutex);
        inbox_->manual = manual;
        active_id = inbox_->track_id;
    }
    if (connection_ && connection_->subscribers && !active_id.empty()) {
        std::vector<std::shared_ptr<Inbox>> peers;
        {
            std::lock_guard lock(connection_->subscribers->mutex);
            for (const auto& weak : connection_->subscribers->panels) {
                if (auto p = weak.lock(); p && p != inbox_) peers.push_back(std::move(p));
            }
        }
        for (const auto& peer : peers) {
            std::lock_guard lock(peer->mutex);
            if (peer->track_id == active_id) peer->manual = manual;
        }
    }
}

bool ESLyricBridge::request() {
    if (!connection_) return false;
    std::wstring title, artist;
    {
        std::lock_guard lock(inbox_->mutex);
        if (inbox_->track_id.empty()) return false;
        title = inbox_->title;
        artist = inbox_->artist;
    }
    return request(title, artist);
}

bool ESLyricBridge::request(std::wstring_view title_override, std::wstring_view artist_override) {
    if (!connection_ || !connection_->control || g_eslyric_shutting_down.load(std::memory_order_acquire)) return false;
    {
        std::lock_guard lock(inbox_->mutex);
        if (inbox_->track_id.empty()) return false;
    }
    const std::wstring title(title_override);
    const std::wstring artist(artist_override);
    VARIANT args[2]{};
    args[0].vt = args[1].vt = VT_BSTR;
    args[0].bstrVal = SysAllocStringLen(artist.data(), static_cast<UINT>(artist.size()));
    args[1].bstrVal = SysAllocStringLen(title.data(), static_cast<UINT>(title.size()));
    const bool ok = SUCCEEDED(invoke(connection_->control.Get(), L"RequestLyric", DISPATCH_METHOD, args, 2));
    VariantClear(&args[0]);
    VariantClear(&args[1]);
    if (ok) {
        std::lock_guard lock(inbox_->mutex);
        if (!inbox_->track_id.empty()) inbox_->requested = true;
    }
    return ok;
}

std::optional<ESLyricResult> ESLyricBridge::take() {
    std::lock_guard lock(inbox_->mutex);
    return std::exchange(inbox_->pending, std::nullopt);
}

bool open_eslyric_search() {
    if (!core_api::are_services_available()) return false;
    struct Group { GUID id, parent; std::string name; };
    std::vector<Group> groups;
    try {
        for (service_enum_t<mainmenu_group> e; !e.finished(); ++e) {
            try {
                const auto group = *e;
                mainmenu_group_popup::ptr popup;
                pfc::string8 name;
                if (group->service_query_t(popup)) popup->get_display_string(name);
                groups.push_back({group->get_guid(), group->get_parent(), menu_name(name)});
            } catch (...) {
            }
        }
    } catch (...) {
        return false;
    }
    auto owns = [&](GUID id) {
        for (int depth = 0; depth < 16; ++depth) {
            const auto found = std::find_if(groups.begin(), groups.end(), [&](const Group& g) { return g.id == id; });
            if (found == groups.end() || is_other_window(found->name)) return false;
            if (found->name.find("eslyric") != std::string::npos) return true;
            id = found->parent;
        }
        return false;
    };
    std::function<bool(mainmenu_node::ptr, int)> visit = [&](mainmenu_node::ptr node, int depth) -> bool {
        if (node.is_empty() || depth > 10) return false;
        try {
            pfc::string8 text;
            t_uint32 flags{};
            node->get_display(text, flags);
            const auto name = menu_name(text);
            if ((flags & mainmenu_commands::flag_disabled) || is_other_window(name)) return false;
            if (node->get_type() == mainmenu_node::type_command && is_search(name)) {
                node->execute(nullptr);
                return true;
            }
            if (node->get_type() == mainmenu_node::type_group)
                for (size_t i = 0, count = std::min<size_t>(256, node->get_children_count()); i < count; ++i)
                    if (visit(node->get_child(i), depth + 1)) return true;
        } catch (...) {
        }
        return false;
    };
    try {
        for (service_enum_t<mainmenu_commands> e; !e.finished(); ++e) {
            try {
                const auto provider = *e;
                const bool owned = owns(provider->get_parent());
                for (t_uint32 i = 0; i < provider->get_command_count(); ++i) {
                    pfc::string8 text;
                    provider->get_name(i, text);
                    const auto name = menu_name(text);
                    if (!owned && name.find("eslyric") == std::string::npos) continue;
                    if (is_other_window(name)) continue;
                    mainmenu_commands_v2::ptr dynamic;
                    if (provider->service_query_t(dynamic) && dynamic->is_command_dynamic(i)) {
                        if (visit(dynamic->dynamic_instantiate(i), 0)) return true;
                    } else {
                        t_uint32 flags{};
                        pfc::string8 display;
                        const bool has_display = provider->get_display(i, display, flags);
                        const auto disp_name = has_display ? menu_name(display) : name;
                        if (has_display && !(flags & mainmenu_commands::flag_disabled) &&
                            !is_other_window(disp_name) && (is_search(name) || is_search(disp_name))) {
                            provider->execute(i, nullptr);
                            return true;
                        }
                    }
                }
            } catch (...) {
            }
        }
    } catch (...) {
    }
    return false;
}

} // namespace amber
