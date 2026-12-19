#include "window.h"
#include "fonts.h"
#include "theme.h"
#include "../resource.h"

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#include <d3d11.h>
#include <windowsx.h>
#include "app.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "shell32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
Window* Window::s_active_ = nullptr;

namespace
{
    constexpr COLORREF kMenuBg    = RGB(18, 20, 33);
    constexpr COLORREF kMenuHover = RGB(48, 54, 100);
    constexpr COLORREF kMenuText  = RGB(230, 232, 245);
    constexpr COLORREF kMenuLine  = RGB(60, 66, 100);

    // asks Windows to draw its own popup menus (border, shadow) in dark mode.
    void EnableDarkMenus()
    {
        HMODULE ux = LoadLibraryW(L"uxtheme.dll");
        if (!ux)
            return;
        using SetPreferredAppModeFn = int (WINAPI*)(int);
        using FlushMenuThemesFn = void (WINAPI*)();
        auto setMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(ux, MAKEINTRESOURCEA(135)));
        auto flush   = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(ux, MAKEINTRESOURCEA(136)));
        if (setMode) setMode(2);   // forcdeark
        if (flush)   flush();
    }
}

bool Window::Create(const wchar_t* title, int width, int height, bool startInTray)
{
    ImGui_ImplWin32_EnableDpiAwareness();

    const HICON appIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));

    wc_ = { sizeof(wc_), CS_CLASSDC, WndProc, 0, 0, GetModuleHandleW(nullptr),
            appIcon, LoadCursorW(nullptr, MAKEINTRESOURCEW(32512))  /* IDC_ARROW */, nullptr, nullptr, L"DiscolatorWindow", appIcon };
    RegisterClassExW(&wc_);

    const float dpiScale = ImGui_ImplWin32_GetDpiScaleForMonitor(
        MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));

    int w = (int)(width * dpiScale);
    int h = (int)(height * dpiScale);

    // Center inside the primary monitor's work area and never grow past it.
    RECT work = {};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int workW = work.right - work.left;
    const int workH = work.bottom - work.top;
    const int margin = (int)(20 * dpiScale);
    if (w > workW - margin * 2) w = workW - margin * 2;
    if (h > workH - margin * 2) h = workH - margin * 2;

    int x = work.left + (workW - w) / 2;
    int y = work.top + (workH - h) / 2;

    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    EnableDarkMenus();

    hwnd_ = CreateWindowW(wc_.lpszClassName, title, WS_POPUP, x, y, w, h, nullptr, nullptr, wc_.hInstance, this);
    if (!hwnd_)
        return false;

    // Rounded window corners on Windows 11 (silently ignored on Windows 10).
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
    {
        using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        auto setAttribute = reinterpret_cast<DwmSetWindowAttributeFn>(
            GetProcAddress(dwm, "DwmSetWindowAttribute"));
        if (setAttribute)
        {
            const DWORD kDwmwaWindowCornerPreference = 33;
            const int kDwmwcpRound = 2;
            setAttribute(hwnd_, kDwmwaWindowCornerPreference, &kDwmwcpRound, sizeof(kDwmwcpRound));
        }
        FreeLibrary(dwm);
    }

    s_active_ = this;

    if (!CreateDevice())
    {
        DestroyDevice();
        DestroyWindow(hwnd_);
        UnregisterClassW(wc_.lpszClassName, wc_.hInstance);
        hwnd_ = nullptr;
        return false;
    }

    if (startInTray)
    {
        // Autostart: never show the window
        AddTrayIcon();
        hidden_ = true;
    }
    else
    {
        ShowWindow(hwnd_, SW_SHOWDEFAULT);
        UpdateWindow(hwnd_);
    }

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;                              // no imgui.ini
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    ApplyTheme();                          // colors + rounding (before scaling for DPI)
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(dpiScale);
#if IMGUI_VERSION_NUM >= 19200
    style.FontScaleDpi = dpiScale;
#endif
    LoadFonts(dpiScale);   // Segoe UI (older ImGui versions bake the DPI scale into the font size)

    ImGui_ImplWin32_Init(hwnd_);
    ImGui_ImplDX11_Init(device_, context_);
    return true;
}

void Window::Destroy()
{
    if (!hwnd_)
        return;

    RemoveTrayIcon();

    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    DestroyDevice();
    DestroyWindow(hwnd_);
    UnregisterClassW(wc_.lpszClassName, wc_.hInstance);
    hwnd_ = nullptr;
}

bool Window::PumpMessages()
{
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (msg.message == WM_QUIT)
            return false;
    }
    return true;
}

bool Window::BeginFrame()
{
    // Minimized: skip the whole frame (no NewFrame/Render), just don't burn CPU.
    if (minimized_ || hidden_)
    {
        Sleep(50);
        return false;
    }
    // Window fully covered / screen locked.
    if (occluded_ && swapChain_->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)
    {
        Sleep(10);
        return false;
    }
    occluded_ = false;

    if (resizeWidth_ != 0 && resizeHeight_ != 0)
    {
        DestroyRenderTarget();
        swapChain_->ResizeBuffers(0, resizeWidth_, resizeHeight_, DXGI_FORMAT_UNKNOWN, 0);
        resizeWidth_ = resizeHeight_ = 0;
        CreateRenderTarget();
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    return true;
}

void Window::EndFrame(const float clearColor[4])
{
    ImGui::Render();
    context_->OMSetRenderTargets(1, &targetView_, nullptr);
    context_->ClearRenderTargetView(targetView_, clearColor);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

    const HRESULT hr = swapChain_->Present(1, 0);   // vsync
    occluded_ = (hr == DXGI_STATUS_OCCLUDED);
}

bool Window::CreateDevice()
{
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd_;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    const D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, 2, D3D11_SDK_VERSION, &sd,
        &swapChain_, &device_, &got, &context_);
    if (hr == DXGI_ERROR_UNSUPPORTED)   // no GPU available -> software renderer
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            levels, 2, D3D11_SDK_VERSION, &sd,
            &swapChain_, &device_, &got, &context_);
    if (FAILED(hr))
        return false;

    CreateRenderTarget();
    return true;
}

void Window::DestroyDevice()
{
    if (s_active_ == this) s_active_ = nullptr;

    DestroyRenderTarget();
    if (swapChain_) { swapChain_->Release(); swapChain_ = nullptr; }
    if (context_) { context_->Release();   context_ = nullptr; }
    if (device_) { device_->Release();    device_ = nullptr; }
}

void Window::CreateRenderTarget()
{
    ID3D11Texture2D* backBuffer = nullptr;
    swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    device_->CreateRenderTargetView(backBuffer, nullptr, &targetView_);
    backBuffer->Release();
}

void Window::DestroyRenderTarget()
{
    if (targetView_) { targetView_->Release(); targetView_ = nullptr; }
}

LRESULT CALLBACK Window::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }

    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));

    if (self && self->taskbarCreatedMsg_ && msg == self->taskbarCreatedMsg_)
    {
        if (self->hidden_) self->AddTrayIcon();
        return 0;
    }

    switch (msg)
    {
    case WM_GETMINMAXINFO:   // don't let the window get smaller than the UI needs
    {
        const float scale = ImGui_ImplWin32_GetDpiScaleForHwnd(hWnd);
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize.x = (LONG)(500 * scale);
        info->ptMinTrackSize.y = (LONG)(640 * scale);
        return 0;
    }
    case WM_SIZE:
        if (self)
        {
            self->minimized_ = (wParam == SIZE_MINIMIZED);
            if (wParam != SIZE_MINIMIZED)
            {
                self->resizeWidth_ = (UINT)LOWORD(lParam);
                self->resizeHeight_ = (UINT)HIWORD(lParam);
            }
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU)   // disable ALT menu beep
            return 0;
        if ((wParam & 0xfff0) == SC_MINIMIZE && self)
        {
            self->Minimize();
            return 0;
        }
        break;
    case WM_TRAYICON:
        if (self)
        {
            if (lParam == WM_LBUTTONUP) self->Restore();
            else if (lParam == WM_RBUTTONUP) self->ShowTrayMenu();
        }
        return 0;
    case WM_MEASUREITEM:
    if (self && wParam == 0)   // 0 = a menu item (not a control)
    {
        self->MeasureTrayMenuItem(reinterpret_cast<MEASUREITEMSTRUCT*>(lParam));
        return TRUE;
    }
    break;
    case WM_DRAWITEM:
    if (self && wParam == 0)
    {
        self->DrawTrayMenuItem(reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    break;
    case WM_ENDSESSION:
        if (wParam)   // TRUE = the session really is ending
            AppShutdown();
        return 0;
    case WM_DESTROY:
    if (self) self->RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void Window::StartDrag()
{
    dragging_ = true;
    GetCursorPos(&dragCursorStart_);
    GetWindowRect(hwnd_, &dragWindowStart_);
}

void Window::UpdateDrag()
{
    if (!dragging_) return;
    POINT p; GetCursorPos(&p);
    SetWindowPos(hwnd_, nullptr,
        dragWindowStart_.left + (p.x - dragCursorStart_.x),
        dragWindowStart_.top + (p.y - dragCursorStart_.y),
        0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Window::EndDrag() { dragging_ = false; }

void Window::AddTrayIcon()
{
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APPICON));
    wcscpy_s(nid.szTip, L"Discolator");
    trayAdded_ = Shell_NotifyIconW(NIM_ADD, &nid) == TRUE;
}

void Window::RemoveTrayIcon()
{
    if (!trayAdded_) return;
    NOTIFYICONDATAW nid = { sizeof(nid) };
    nid.hWnd = hwnd_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

void Window::Minimize()
{
    if (hidden_) return;
    AddTrayIcon();
    ShowWindow(hwnd_, SW_HIDE);
    hidden_ = true;
}

void Window::Restore()
{
    if (!hidden_) return;
    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    RemoveTrayIcon();
    hidden_ = false;
}

void Window::ShowTrayMenu()
{
    const UINT dpi = GetDpiForWindow(hwnd_);

    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(10, dpi, 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    trayFont_ = CreateFontIndirectW(&lf);

    HBRUSH bgBrush = CreateSolidBrush(kMenuBg);

    HMENU menu = CreatePopupMenu();
    MENUINFO mi = { sizeof(mi) };
    mi.fMask = MIM_BACKGROUND;
    mi.hbrBack = bgBrush;
    SetMenuInfo(menu, &mi);

    AppendMenuW(menu, MF_OWNERDRAW, TRAY_ID_SHOW, L"Show");
    AppendMenuW(menu, MF_OWNERDRAW | MF_DISABLED, 0, nullptr);
    AppendMenuW(menu, MF_OWNERDRAW, TRAY_ID_EXIT, L"Exit");

    POINT p; GetCursorPos(&p);
    SetForegroundWindow(hwnd_);
    const UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, p.x, p.y, 0, hwnd_, nullptr);
    PostMessageW(hwnd_, WM_NULL, 0, 0);

    DestroyMenu(menu);
    DeleteObject(bgBrush);
    DeleteObject(trayFont_);
    trayFont_ = nullptr;

    if (cmd == TRAY_ID_SHOW) Restore();
    else if (cmd == TRAY_ID_EXIT) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
}

void Window::MeasureTrayMenuItem(MEASUREITEMSTRUCT* mis)
{
    const UINT dpi = GetDpiForWindow(hwnd_);
    auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };

    const wchar_t* text = reinterpret_cast<const wchar_t*>(mis->itemData);
    if (!text)   // separator
    {
        mis->itemWidth = 0;
        mis->itemHeight = px(9);
        return;
    }

    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, trayFont_);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);

    const int width = sz.cx + px(40);
    mis->itemWidth = width > px(150) ? width : px(150);
    mis->itemHeight = px(30);
}

void Window::DrawTrayMenuItem(const DRAWITEMSTRUCT* dis)
{
    const UINT dpi = GetDpiForWindow(hwnd_);
    auto px = [dpi](int v) { return MulDiv(v, dpi, 96); };

    HDC dc = dis->hDC;
    const RECT rc = dis->rcItem;
    const wchar_t* text = reinterpret_cast<const wchar_t*>(dis->itemData);
    const bool selected = (dis->itemState & ODS_SELECTED) != 0;

    // background
    HBRUSH bg = CreateSolidBrush(kMenuBg);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);

    if (!text)   // separatore
    {
        RECT line = { rc.left + px(10), rc.top + (rc.bottom - rc.top) / 2, rc.right - px(10), 0 };
        line.bottom = line.top + 1;
        HBRUSH lb = CreateSolidBrush(kMenuLine);
        FillRect(dc, &line, lb);
        DeleteObject(lb);
        return;
    }

    // rounded hover lightining
    if (selected)
    {
        RECT r = rc;
        InflateRect(&r, -px(4), -px(2));
        HBRUSH hb = CreateSolidBrush(kMenuHover);
        HGDIOBJ oldBrush = SelectObject(dc, hb);
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, px(8), px(8));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(hb);
    }

    // texxt
    HGDIOBJ oldFont = SelectObject(dc, trayFont_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, selected ? RGB(255, 255, 255) : kMenuText);
    RECT tr = rc;
    tr.left += px(16);
    DrawTextW(dc, text, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}