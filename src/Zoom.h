#pragma once
#include <windows.h>
#include <dcomp.h>
#include <wrl/client.h>

// Super zoom: a round window in the middle of the game that shows the same spot bigger. Windows itself draws the picture, live from
// the game's window, the way it draws the previews of the taskbar (a DWM thumbnail), and cuts it into a circle. So there is no screen capture, nothing
// is injected into, read from or sent to the game, and clicks go through it.
class ZoomCircle {
public:
    // from: inside the game's picture, to: the window on the screen, draw: where the picture goes in that window. All square, with the same middle.
    struct Place { RECT from{}, to{}, draw{}; };
    // client: the inside of the game's window on the screen. size: the circle in % of its height. zoom: in tenths, 30 = 3x
    static Place Where(const RECT& client, int size, int zoom);

    ~ZoomCircle() { Close(); }
    bool Show(HWND game, int size, int zoom);   // call it again at any time, it only does what changed. False: Windows refused
    void Hide();
    void Close();
    bool Visible() const { return thumb_ != nullptr; }
    ULONGLONG Raised() const { return onTop_; }  // when it last went over everything else

private:
    bool Open();
    void Cut(int d);
    void DrawRim(int d);
    HWND hwnd_ = nullptr, rim_ = nullptr;       // rim_: a thin soft ring over the edge, so it stands out from the game
    Microsoft::WRL::ComPtr<IDCompositionDesktopDevice> device_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> target_;
    Microsoft::WRL::ComPtr<IDCompositionVisual2> frame_, picture_;
    Microsoft::WRL::ComPtr<IDCompositionRectangleClip> circle_;
    HANDLE thumb_ = nullptr;
    HWND game_ = nullptr;
    Place at_;
    ULONGLONG onTop_ = 0;
};
