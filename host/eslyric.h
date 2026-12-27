#pragma once

#include <windows.h>
#include <oaidl.h>
#include <wrl/client.h>
#include <memory>
#include <optional>
#include <string>

namespace amber {

struct ESLyricResult {
    std::string track_id;
    std::wstring title, artist, album, text, source, location;
    bool local = false;
    bool manual = false;
};

// ESLyric has one playing-lyric callback. A shared connection distributes
// copied results to each panel; State changes only on that panel's next tick.
class ESLyricBridge {
public:
    ESLyricBridge();
    ~ESLyricBridge();
    ESLyricBridge(const ESLyricBridge&) = delete;
    ESLyricBridge& operator=(const ESLyricBridge&) = delete;
    bool connect(HWND window);
    void disconnect();
    void track(std::string id, std::wstring title, std::wstring artist, std::wstring path);
    void set_manual(bool manual);
    bool request();
    bool request(std::wstring_view title_override, std::wstring_view artist_override);
    bool connected() const;
    std::optional<ESLyricResult> take();

private:
    struct Inbox;
    struct Subscribers;
    struct Connection;
    class Callback;
    std::shared_ptr<Inbox> inbox_;
    std::shared_ptr<Connection> connection_;
};

// Resolve only ESLyric's menu subtree, leaving other dynamic providers alone.
bool open_eslyric_search();

} // namespace amber
