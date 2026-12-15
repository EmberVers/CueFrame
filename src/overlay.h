#pragma once
#include "recorder.h"
#include "keys.h"
#include "capture_type.h"
#include "tool_hint.h"
namespace cf {
struct Result {
    fs::path path;
    string error;
    json detail = json::object();
};
class SelectionShade {
    HWND window = nullptr;

  public:
    static constexpr BYTE opacity = 135;
    static constexpr uint32_t color = 0x080b12;
    SelectionShade() = default;
    SelectionShade(const SelectionShade&) = delete;
    SelectionShade& operator=(const SelectionShade&) = delete;
    ~SelectionShade();
    void showBehind(HWND canvas, RECT bounds);
    HWND handle() const { return window; }
    void reset();
};
class Overlay {
  public:
    explicit Overlay(CaptureType& fonts) : type(fonts) {}
    ~Overlay();
    void begin(bool video, Settings s, std::function<void(Result)> cb);
    void observe(HWND subject, Settings s, std::function<void(const fs::path&)> copy, std::function<void(Result)> cb);
    void showObserver(bool visible, const Overlay* primary = nullptr);
    void excludeObserver(const Overlay* other);
    void requestClose();
    void pauseForLock();
    bool running() const { return rootWnd != nullptr; }
    bool selecting() const { return view == View::selection; }
    bool watching() const { return view == View::watching; }
    bool ready() const { return view == View::ready && !closing; }
    bool saving() const { return view == View::saving; }
    bool paused() const { return scene.paused; }
    bool parked() const { return parkedSelection; }
    void park();
    void resume();
    void revealTools();

  private:
    friend struct Harness;
    enum class View { selection, ready, watching, recording, saving };
    enum class Cmd {
        grip,
        level,
        point,
        pen,
        arrow,
        box,
        marker,
        laser,
        lens,
        color,
        chooseColor,
        undo,
        erase,
        includeBar,
        freeze,
        pause,
        stop,
        record,
        png,
        close,
        reselect,
        microphone,
        systemSound,
        fps15,
        fps30,
        fps45,
        fps60
    };
    struct Item {
        Cmd id;
        RECT box;
        wstring tip;
        wstring text;
        int sample = -1;
    };
    struct Candidate {
        HWND hwnd;
        RECT area;
    };
    Settings config;
    CaptureType& type;
    std::function<void(Result)> done;
    View view = View::selection;
    HWND rootWnd = nullptr, bar = nullptr;
    // The observer never owns the real launcher's shortcuts, selection or panel ticket.
    HWND subject = nullptr, subjectBar = nullptr;
    std::function<void(const fs::path&)> copyShot;
    bool shotKey = false;
    void watch();
    void snapshot();
    void readObservedFrame(Surface& frame);
    void raiseObserver();
    std::array<HWND, 3> surfaces() const { return {rootWnd, bar, tip.handle()}; }
    ToolHint tip;
    Surface sheet, selection, layer, strip, preview;
    SelectionShade shade;
    Scene scene;
    std::unique_ptr<Recorder> recorder;
    vector<Candidate> windows;
    vector<Item> items;
    vector<int> dividers;
    bool paletteOpen = false;
    bool includeToolbar = false;
    std::array<std::shared_ptr<ToolbarFrame>, 3> toolbarFrames;
    void publishToolbar();
    // In the prepared selection a click can still become a double click. Keep
    // it out of the ink history until a drag, another action or the timeout.
    struct Tap {
        POINT at;
        Tick due = 0;
        bool mark = false;
    };
    std::optional<Tap> tap;
    bool completingTap = false;
    bool nearTap(POINT p, POINT start) const;
    void commitTap();
    void dragTap();
    void resumeDrag();
    bool drag = false, wantVideo = true, follow = false, closing = false, customBar = false;
    bool frozenStart = false, visibleBoard = true, parkedSelection = false;
    int edge = 0, hover = -1, down = -1, ticks = 0, swatch = 0;
    std::array<bool, 4> keys{};
    Bindings bindings = getBindings();
    POINT origin{}, mouse{}, grip{};
    RECT world{}, choice{}, was{}, barRect{};
    HWND target = nullptr;
    float scale = 1;
    string notice;
    Tick noticeUntil = 0, pausedAt = 0;
    void setPaused(bool pause);
    int u(float v) const { return int(std::round(v * scale)); }
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(HWND, UINT, WPARAM, LPARAM);
    void choose(POINT pos);
    void drawSelection();
    void confirm();
    void selectAgain();
    SIZE measureTools(float factor);
    SIZE fitTools(int available, float factor);
    void layout();
    bool dismissPalette();
    RECT noticeBounds() const;
    void paintBar();
    void paintBoard();
    void changeTool(Tool t);
    void updateInput();
    void cursorPos(POINT local);
    void track();
    void handleKey(int key);
    void action(Cmd command, int sample = -1);
    wstring tooltip(const Item& item) const;
    void finish(Result result);
    void notify(string text);
    void hotkeys(bool on);
    bool disabled(Cmd command) const;
    static int frameRate(Cmd command);
    int hit(POINT p);
    int handleAt(POINT p);
    void adjust(RECT area);
    void hint(int index);
};
} // namespace cf
