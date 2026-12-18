#pragma once
#include "overlay.h"
#include "clipboard.h"
#include "update.h"
#include "board_jobs.h"
#include <WebView2.h>
#include <wrl/event.h>
namespace cf {
class Studio {
    friend struct StudioProbe;
    friend struct ClipboardProbe;
    friend struct Harness;
    MediaClipboard clipboard;
    ToolHint bubbleTip;
    HWND hwnd = nullptr;
    static constexpr UINT exitNow = WM_APP + 28;
    static constexpr UINT trayMessage = WM_APP + 36, trayTimer = 6;
    bool trayActive = false, trayV4 = false, quitPending = false;
    enum class TrayChoice : UINT { toggle = 1, quit, observe };
    UINT taskbarCreated = 0;
    void installTray();
    void removeTray();
    HMENU trayMenu() const;
    void trayChoice(TrayChoice choice);
    void quitFromTray();
    bool canQuitFromTray() const;
    void trayAction(WPARAM wp, LPARAM lp);
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    string ticket, mode = "home", readyName;
    Tick waitingSince = 0;
    Bindings bindings = getBindings();
    bool owned[2] = {};
    bool testing = false, confirming = false, closing = false;
    Settings config;
    bool compact = false, initial = true, waitingAck = false, draftDone = false, webReady = false;
    RECT expanded{}, beforeFullscreen{};
    std::optional<POINT> bubbleAnchor;
    bool fullscreen = false, requestBubble = false, reopening = false;
    std::optional<CaptureType> captureFonts;
    std::unique_ptr<Overlay> overlay;
    std::unique_ptr<Overlay> observer;
    std::optional<Result> observed;
    struct Delivery {
        fs::path path;
        string error;
        bool saved = false;
    };
    Delivery saveAndCopy(const fs::path& file, bool announceHistory);
    void startObserver();
    bool canStartObserver() const;
    void endObserver();
    void copyObserved(const fs::path& file);
    Audition audition;
    std::unique_ptr<Sound> fixture;
    std::mutex inboxLock;
    std::deque<json> inbox;
    struct BoardView {
        bool active = false, loading = false, mounted = false, top = false, capture = false, dirty = false;
        RECT previous{}, bounds{};
        int captureId = 0;
        size_t networkJobs = 0;
        fs::path file, requested;
        json intent;
        std::deque<board::Request> queue;
        std::map<int, std::jthread> workers;
        bool busy() const { return !workers.empty() || !queue.empty() || loading; }
    } desk;
    void showBoard(json intent = json::object());
    void hideBoard();
    void receiveBoard(const json& j, vector<fs::path> files = {});
    void boardResult(json j);
    void queueBoard(board::Request request);
    void pumpBoard();
    void returnToBoard();
    void boardTop();
    void boardWebMessage(const json& j, ICoreWebView2WebMessageReceivedEventArgs* args);
    std::optional<Result> result;
    fs::path current;
    struct UpdateState {
        bool loaded = false, automatic = true;
        int width = 0, progress = 0;
        int64_t nextCheck = 0;
        string phase = "idle", available, stable, error;
        bool development = false;
        updates::Release local;
        bool working() const { return phase == "checking" || phase == "fetching"; }
    } update;
    // Declared after the inbox so a worker cannot outlive its delivery queue.
    std::jthread updateWorker;
    HANDLE updateProcess = nullptr;
    ULONGLONG updateDeadline = 0;
    void checkUpdateProcess();
    static constexpr UINT updateTimer = 7, updateHintTimer = 8;
    void initUpdates();
    void notifyUpdate();
    void saveUpdatePolicy();
    void pollUpdates();
    bool refreshOffer(bool discover = true);
    void requestUpdate(bool install);
    void receiveUpdate(const json& event);
    void updateError(const string& reason);
    bool safeToRestart() const;
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    HRESULT attach(ICoreWebView2Controller* instance);
    void error(const string& reason);
    void setupFailure(const string& error);
    void receive(const json& j);
    bool canSwitch() const;
    bool activate(const string& id, bool asBubble = false);
    void revealLauncher(bool asBubble);
    void post(json j);
    void send(const json& j);
    void collapse(bool asBubble, bool dismiss = false);
    RECT bubbleRect() const;
    void placeBubble();
    void ensureFloating();
    void rememberBubble();
    void loadBubble();
    void display(const fs::path& p, json info = json::object());
    void history(const string& changed = {});
    std::unique_ptr<Overlay> makeOverlay();
#ifdef CUEFRAME_CHECKS
    // Test seams: capture outbound events and replace the real tray notification.
    std::function<void(const json&)> sent;
    std::function<void(const string&)> observerNotice;
    std::function<void(Overlay&)> seedPicker;
#endif
    void start(bool record);
    void shutdown();
    void fitFrame();
    void fitVideo(bool full);
    enum class KeyMode { offline, normal, editing, capturing };
    KeyMode keyMode = KeyMode::offline;
    bool launcher = false;
    void routeKeys(KeyMode mode);
    void refreshKeys();
    void releaseKeys();
    void syncTicket();
    void keepCurrent(bool pinned);
    void updateClip();
    void save();
    void completeCopy();
    void endCapture();
    void launchWeb();

  public:
    int run(string id, bool asBubble = false, bool updating = false, const fs::path& board = {});
};
} // namespace cf
