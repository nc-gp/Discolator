#include "fonts.h"

#include "imgui.h"
#include "../config/paths.h"

#include <windows.h>
#include <string>

namespace
{
    constexpr float kBodySize = 17.0f; // base px at 100% DPI

    ImFont* g_regular = nullptr;
    ImFont* g_bold = nullptr;
    float   g_uiScale = 1.0f;

    // Full path of a font in the Windows Fonts folder, or empty if it isn't there.
    std::string WindowsFontPath(const wchar_t* fileName)
    {
        wchar_t dir[MAX_PATH] = {};
        const UINT n = GetWindowsDirectoryW(dir, MAX_PATH);
        if (n == 0 || n >= MAX_PATH)
            return {};
        const std::wstring path = std::wstring(dir, n) + L"\\Fonts\\" + fileName;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            return {};
        return paths::ToUtf8(path);
    }

    ImFont* AddFont(ImGuiIO& io, const std::string& path, float size)
    {
        if (path.empty())
            return nullptr;
        return io.Fonts->AddFontFromFileTTF(path.c_str(), size);
    }
}

float UiScale()
{
    return g_uiScale;
}

void LoadFonts(float dpiScale)
{
    g_uiScale = dpiScale;
    g_regular = nullptr;
    g_bold = nullptr;

    ImGuiIO& io = ImGui::GetIO();

    const std::string regular = WindowsFontPath(L"segoeui.ttf");
    std::string semibold = WindowsFontPath(L"seguisb.ttf");   // Segoe UI Semibold
    if (semibold.empty())
        semibold = WindowsFontPath(L"segoeuib.ttf");          // fallback: Bold
    if (regular.empty())
        return;                                               // keep ImGui's default font

#if IMGUI_VERSION_NUM >= 19200
    // ImGui 1.92+: sizes are base sizes, scaled for DPI automatically (style.FontScaleDpi).
    g_regular = AddFont(io, regular, kBodySize);
    g_bold = AddFont(io, semibold, kBodySize);
#else
    // Older ImGui: fonts are baked at a fixed pixel size, so include the DPI scale here.
    g_regular = AddFont(io, regular, kBodySize * dpiScale);
    g_bold = AddFont(io, semibold, kBodySize * dpiScale);
#endif
}

ScopedFont::ScopedFont(bool bold, float sizePx)
{
    ImFont* font = bold ? g_bold : g_regular;
    if (!font)
        font = g_regular;
    if (!font)
        return;

#if IMGUI_VERSION_NUM >= 19200
    ImGui::PushFont(font, sizePx);
#else
    (void)sizePx;
    ImGui::PushFont(font);
#endif
    pushed_ = true;
}

ScopedFont::~ScopedFont()
{
    if (pushed_)
        ImGui::PopFont();
}
