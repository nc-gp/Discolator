#include <windows.h>

#include "ui/app.h"
#include "game/stub.h"
#include "ui/window.h"

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    // Started as a fake game? Then only run the tiny stub window, no UI.
    const StubOptions stub = ParseStubCommandLine();
    if (stub.stub)
        return RunStub(stub);

    const bool startInTray = wcsstr(GetCommandLineW(), L"--tray") != nullptr;

    Window window;
    if (!window.Create(L"Discolator", 920, 880, startInTray))
    {
        MessageBoxW(nullptr, L"Could not create the window / Direct3D device.", L"Discolator", MB_ICONERROR);
        return 1;
    }

    AppInit();

    const float clearColor[4] = { 0.039f, 0.043f, 0.082f, 1.0f };

    while (window.PumpMessages())
    {
        if (!window.BeginFrame())
        {
            AppBackgroundTick();    // minimized or hidden: no drawing, but keep sessions/timers running
            continue;
        }
        AppFrame();
        window.EndFrame(clearColor);
    }

    AppShutdown();
    window.Destroy();
    return 0;
}