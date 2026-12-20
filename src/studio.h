#pragma once
#include "overlay.h"
#include "clipboard.h"
#include "update.h"
#include "board_jobs.h"
#include <WebView2.h>
#include <dcomp.h>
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
    enum class TrayChoice : UINT { focus = 1, quit, observe, history, settings, board };
    UINT taskbarCreated = 0;
    void installTray();
    void removeTray();
    HMENU trayMenu() const;
    void trayChoice(TrayChoice choice);
    void quitFromTray();
    bool canQuitFromTray() const;
    void bubbleMenu();
    void trayAction(WPARAM wp, LPARAM lp);
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
    // The singleton and tray endpoint are always the bubble. Each tool owns
    // a separate unowned HWND. Windowed tools share one browser environment.
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2CompositionController> composition;
    ComPtr<IDCompositionDevice> compositor;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    bool tracking = false;
    HRESULT attachBubble(ICoreWebView2CompositionController*);
    bool bubbleInput(UINT, WPARAM, LPARAM);
    void raiseBubble();
    void hint(const string& text);
    struct ToolWindow {
        Studio* host;
        const char* role;
        HWND hwnd = nullptr;
        ComPtr<ICoreWebView2Controller> controller;
        ComPtr<ICoreWebView2> web;
        bool ready = false, wanted = false, fullscreen = false, maximized = false;
        RECT beforeFullscreen{};
        json intent = json::object();
        bool visible() const;
    } prefs{this, "settings"}, library{this, "history"}, canvas{this, "board"};
    static LRESULT CALLBACK toolDispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT toolMessage(ToolWindow&, UINT, WPARAM, LPARAM);
    bool ensureTool(ToolWindow&);
    void toolReady(ToolWindow&);
    void presentTool(ToolWindow&);
    void concealTool(ToolWindow&);
    void closeTool(ToolWindow&);
    void fitTool(ToolWindow&);
    void fitToolVideo(ToolWindow&, bool);
    void disposeTool(ToolWindow&);
    void rememberTool(ToolWindow&);
    void openSettings(const json& intent = json::object());
    void openLibrary(bool resume = false);
    void openRequested();
    void initialize(ICoreWebView2*, const char* role, const string& mode = "home");
    void receiveWeb(ToolWindow*, const json&, ICoreWebView2WebMessageReceivedEventArgs*);
    void sendBoard(const json& j);
    static void deliver(ICoreWebView2*, const json&);
    bool protectTool() const;
    void restoreCaptureTools();
    void suspendCaptureTools();
    bool selectionOpenedLibrary = false;
    json pendingPreview;
    string ticket, mode = "home", readyName;
    Tick waitingSince = 0;
    Bindings bindings = getBindings();
    std::array<bool, std::tuple_size_v<Bindings>> owned{};
    static constexpr int idleSlots[] = {0, 1, recognizeSlot};
    bool testing = false, confirming = false, closing = false;
    Settings config;
    std::optional<Settings> launchConfig;
    bool waitingAck = false, draftDone = false, webReady = false;
    RECT launchArea{};
    std::optional<POINT> bubbleAnchor;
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
    std::jthread recognition;
    ULONGLONG feedbackUntil = 0;
    void recognizeClipboard();
    void finishRecognition(const json& result);
    void recognizeHint(const string& message);
    struct BoardView {
        bool active = false, loading = false, mounted = false, top = false, capture = false, dirty = false;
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
    HRESULT attach(ICoreWebView2Controller* instance, ToolWindow* tool = nullptr);
    void error(const string& reason);
    void setupFailure(const string& error);
    void receive(const json& j);
    bool canSwitch() const;
    bool activate(const string& id, bool asBubble = false);
    void post(json j);
    void send(const json& j);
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
    std::function<wstring()> testClipboardText;
    std::function<json(const string&, std::stop_token)> testLinkProbe;
    string recognitionMessage;
#endif
    void start(bool record, bool toBoard = false, const Settings* once = nullptr);
    void shutdown();
    void fitFrame();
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
