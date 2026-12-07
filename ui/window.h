#pragma once

#include <windows.h>
#include <shellapi.h>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct IDXGISwapChain;
struct ID3D11RenderTargetView;

class Window
{
public:
    bool Create(const wchar_t* title, int width, int height, bool startInTray = false);
    void Destroy();

    // Handles Windows messages. Returns false once the window was closed.
    bool PumpMessages();

    // Starts an ImGui frame. Returns false if nothing should be drawn this frame
    // (window minimized or hidden) - in that case do NOT call EndFrame().
    bool BeginFrame();
    void EndFrame(const float clearColor[4]);

    static Window* Active() { return s_active_; }

    void StartDrag();   // remember cursor/window origin
    void UpdateDrag();  // move OS window to follow cursor
    void EndDrag();     // done
    void Minimize();    // hide to tray
    void Restore();     // restore from tray

private:
    bool CreateDevice();
    void DestroyDevice();
    void CreateRenderTarget();
    void DestroyRenderTarget();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void MeasureTrayMenuItem(MEASUREITEMSTRUCT* mis);
    void DrawTrayMenuItem(const DRAWITEMSTRUCT* dis);

    static constexpr UINT WM_TRAYICON = WM_APP +1;
    static constexpr UINT TRAY_ID_SHOW = 1;
    static constexpr UINT TRAY_ID_EXIT = 2;

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND                    hwnd_ = nullptr;
    WNDCLASSEXW             wc_ = {};
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext* context_ = nullptr;
    IDXGISwapChain* swapChain_ = nullptr;
    ID3D11RenderTargetView* targetView_ = nullptr;

    bool         minimized_ = false;
    bool         occluded_ = false;
    bool         hidden_ = false;
    bool         trayAdded_ = false;
    UINT         taskbarCreatedMsg_ = 0;
    HFONT        trayFont_ = nullptr;
    unsigned int resizeWidth_ = 0;
    unsigned int resizeHeight_ = 0;

    static Window* s_active_;
    bool   dragging_ = false;
    POINT  dragCursorStart_{};
    RECT   dragWindowStart_{};
};