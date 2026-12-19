#include "app.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "../ui/window.h"

#include "../config/paths.h"
#include "../config/config.h"
#include "../downloader.h"
#include "../ui/fonts.h"
#include "../game/games.h"
#include "../game/simulator.h"

#pragma comment(lib, "advapi32.lib")

namespace
{
    struct AppState
    {
        bool                initialized = false;
        Config              config;
        Simulator           sim;
        ListDownloader      downloader;

        std::vector<Game>   games;
        std::string         loadError;
        size_t              loadFileBytes = 0;
        std::vector<int>    filtered;          // indices into games that match the search
        char                search[128] = {};
        bool                filterDirty = true;
        int                 selected = -1;     // index into games (not into filtered)

        bool                autostart = false; // "start with Windows" (stored in the registry, not in config)
        char                customName[128] = {};
        char                customExe[128] = {};
        bool                customExeHasFolder = false;
        bool                customManifest = false;
        char                customAppId[16] = {};
        char                customManifestText[1024] = {};
        std::string         customError;

        bool                requestSettingsPopup = false;
        bool                requestCustomPopup = false;
        float               headerBottomY = 0.0f;
    };
    AppState g;

    // ---- UI scale helpers (all raw pixel values are at 100% DPI)
    float U() { return UiScale(); }
    float Px(float v) { return v * UiScale(); }

    // ---- palette
    const ImU32 kColCardBg       = IM_COL32(17, 22, 39, 255);
    const ImU32 kColCardBorder   = IM_COL32(40, 49, 88, 255);
    const ImU32 kColInnerCard    = IM_COL32(12, 17, 32, 255);
    const ImU32 kColRowSelected  = IM_COL32(25, 30, 62, 255);
    const ImU32 kColRowHover     = IM_COL32(255, 255, 255, 10);
    const ImU32 kColIconBg       = IM_COL32(31, 38, 72, 255);
    const ImU32 kColAccent       = IM_COL32(139, 147, 255, 255);
    const ImU32 kColAccentHover  = IM_COL32(165, 172, 255, 255);
    const ImU32 kColAccentActive = IM_COL32(117, 125, 232, 255);
    const ImU32 kColOnAccent     = IM_COL32(13, 16, 30, 255);
    const ImU32 kColText         = IM_COL32(240, 242, 252, 255);
    const ImU32 kColTextSoft     = IM_COL32(190, 196, 224, 255);
    const ImU32 kColMuted        = IM_COL32(152, 160, 195, 255);
    const ImU32 kColFaint        = IM_COL32(112, 120, 158, 255);
    const ImU32 kColGreen        = IM_COL32(88, 220, 136, 255);
    const ImU32 kColRed          = IM_COL32(255, 118, 132, 255);
    const ImU32 kColRedBg        = IM_COL32(255, 90, 110, 22);
    const ImU32 kColRedBgHover   = IM_COL32(255, 90, 110, 44);
    const ImU32 kColDivider      = IM_COL32(34, 42, 74, 255);
    const ImU32 kColBadgeBg      = IM_COL32(139, 147, 255, 48);
    const ImU32 kColBadgeText    = IM_COL32(186, 192, 255, 255);

    // ---- autostart (HKCU Run)
    const wchar_t* const kRunKey   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    const wchar_t* const kRunValue = L"Discolator";

    bool IsAutostartEnabled()
    {
        return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ,
                        nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    }

    void SetAutostart(bool enable)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
            return;

        if (enable)
        {
            const std::wstring cmd = L"\"" + paths::ExePath().wstring() + L"\" --tray";
            RegSetValueExW(key, kRunValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                           (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
        }
        else
        {
            RegDeleteValueW(key, kRunValue);
        }
        RegCloseKey(key);
    }

    // ---- formatting
    std::string FormatCount(size_t value)
    {
        const std::string raw = std::to_string(value);
        std::string out;
        const int n = (int)raw.size();
        for (int i = 0; i < n; ++i)
        {
            if (i > 0 && (n - i) % 3 == 0)
                out += ',';
            out += raw[i];
        }
        return out;
    }

    std::string BuildDate()
    {
        const std::string d = __DATE__;
        std::string out;
        bool prevSpace = false;
        for (char c : d)
        {
            if (c == ' ')
            {
                if (!prevSpace)
                    out += c;
                prevSpace = true;
            }
            else
            {
                out += c;
                prevSpace = false;
            }
        }
        return out;
    }

    // ---- data / actions
    void ReloadGames()
    {
        GameListResult r = LoadGameList(paths::GameListCacheFile());
        AddCustomGames(r, paths::CustomGamesFile());
        g.games = std::move(r.games);
        g.loadError = std::move(r.error);
        g.loadFileBytes = r.fileBytes;
        g.selected = g.games.empty() ? -1 : 0;
        g.filterDirty = true;
    }

    void RebuildFilter()
    {
        const std::string q = ToLowerAscii(g.search);
        g.filtered.clear();
        for (int i = 0; i < (int)g.games.size(); ++i)
            if (g.games[i].MatchesSearch(q))
                g.filtered.push_back(i);
        g.filterDirty = false;
    }

    void StartGame(int gameIndex)
    {
        if (gameIndex >= 0 && gameIndex < (int)g.games.size())
            g.sim.Start(g.games[gameIndex], g.config.AutoStopSeconds(), g.config.hideTaskbar);
    }

    // ---- drawing helpers
    ImVec2 TextSize(const char* text, bool bold, float sizePx)
    {
        ScopedFont f(bold, sizePx);
        return ImGui::CalcTextSize(text);
    }

    void DrawText(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* text, bool bold, float sizePx)
    {
        ScopedFont f(bold, sizePx);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, col, text);
    }

    ImVec2 DrawTextWrapped(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* text, bool bold, float sizePx, float wrapWidth)
    {
        ScopedFont f(bold, sizePx);
        const ImVec2 sz = ImGui::CalcTextSize(text, nullptr, false, wrapWidth);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), pos, col, text, nullptr, wrapWidth);
        return sz;
    }

    void DrawPanel(ImDrawList* dl, ImVec2 min, ImVec2 max, float rounding, ImU32 bg, ImU32 border, float borderThickness = 0.0f)
    {
        dl->AddRectFilled(min, max, bg, rounding);
        if (border)
            dl->AddRect(min, max, border, rounding, 0, borderThickness > 0.0f ? borderThickness : Px(1.0f));
    }

    enum class Icon { Gear, Minimize, Plus, Play, Stop, Close, Search };

    void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col, float thickness)
    {
        const float h = size * 0.5f;
        switch (icon)
        {
        case Icon::Minimize:
            dl->AddLine(ImVec2(c.x - h * 0.85f, c.y), ImVec2(c.x + h * 0.85f, c.y), col, thickness);
            break;
        case Icon::Plus:
            dl->AddLine(ImVec2(c.x - h * 0.72f, c.y), ImVec2(c.x + h * 0.72f, c.y), col, thickness);
            dl->AddLine(ImVec2(c.x, c.y - h * 0.72f), ImVec2(c.x, c.y + h * 0.72f), col, thickness);
            break;
        case Icon::Close:
            dl->AddLine(ImVec2(c.x - h * 0.5f, c.y - h * 0.5f), ImVec2(c.x + h * 0.5f, c.y + h * 0.5f), col, thickness);
            dl->AddLine(ImVec2(c.x + h * 0.5f, c.y - h * 0.5f), ImVec2(c.x - h * 0.5f, c.y + h * 0.5f), col, thickness);
            break;
        case Icon::Search:
        {
            const ImVec2 cc(c.x - size * 0.08f, c.y - size * 0.08f);
            const float r = size * 0.28f;
            dl->AddCircle(cc, r, col, 20, thickness);
            dl->AddLine(ImVec2(cc.x + r * 0.72f, cc.y + r * 0.72f), ImVec2(c.x + size * 0.36f, c.y + size * 0.36f), col, thickness);
            break;
        }
        case Icon::Play:
            dl->AddTriangleFilled(
                ImVec2(c.x - size * 0.18f, c.y - size * 0.34f),
                ImVec2(c.x - size * 0.18f, c.y + size * 0.34f),
                ImVec2(c.x + size * 0.34f, c.y), col);
            break;
        case Icon::Stop:
            dl->AddRectFilled(ImVec2(c.x - size * 0.28f, c.y - size * 0.28f),
                ImVec2(c.x + size * 0.28f, c.y + size * 0.28f), col, Px(2.4f));
            break;
        case Icon::Gear:
        {
            const float outer = size * 0.30f;
            dl->AddCircle(c, outer, col, 28, thickness * 1.45f);
            const float toothLen = size * 0.13f;
            const float halfW = size * 0.085f;
            const float innerR = outer + thickness * 0.35f;
            for (int i = 0; i < 8; ++i)
            {
                const float a = (float)i * 0.785398f;
                const float ca = std::cos(a), sa = std::sin(a);
                const float tx = -sa, ty = ca;
                const ImVec2 p0(c.x + ca * innerR + tx * halfW, c.y + sa * innerR + ty * halfW);
                const ImVec2 p1(c.x + ca * innerR - tx * halfW, c.y + sa * innerR - ty * halfW);
                const float tw = halfW * 0.72f;
                const ImVec2 p2(c.x + ca * (innerR + toothLen) - tx * tw, c.y + sa * (innerR + toothLen) - ty * tw);
                const ImVec2 p3(c.x + ca * (innerR + toothLen) + tx * tw, c.y + sa * (innerR + toothLen) + ty * tw);
                dl->AddQuadFilled(p0, p1, p2, p3, col);
            }
            break;
        }
        }
    }

    void DrawLogo(ImDrawList* dl, ImVec2 min, float size)
    {
        const ImVec2 maxPt(min.x + size, min.y + size);
        dl->AddRectFilled(min, maxPt, kColAccent, size * 0.28f);

        const ImVec2 c(min.x + size * 0.5f, min.y + size * 0.5f);
        const ImU32 ink = kColOnAccent;
        const float w = size * 0.52f, h = size * 0.34f;
        dl->AddRectFilled(ImVec2(c.x - w * 0.42f, c.y - h * 0.5f), ImVec2(c.x + w * 0.42f, c.y + h * 0.5f), ink, h * 0.45f);
        dl->AddCircleFilled(ImVec2(c.x - w * 0.47f, c.y + h * 0.16f), h * 0.56f, ink);
        dl->AddCircleFilled(ImVec2(c.x + w * 0.47f, c.y + h * 0.16f), h * 0.56f, ink);

        const float t = size * 0.033f;
        const float dx = c.x - w * 0.29f;
        dl->AddRectFilled(ImVec2(dx - t, c.y - t * 2.7f), ImVec2(dx + t, c.y + t * 2.7f), kColAccent, t);
        dl->AddRectFilled(ImVec2(dx - t * 2.7f, c.y - t), ImVec2(dx + t * 2.7f, c.y + t), kColAccent, t);
        dl->AddCircleFilled(ImVec2(c.x + w * 0.16f, c.y - t * 1.6f), size * 0.032f, kColAccent);
        dl->AddCircleFilled(ImVec2(c.x + w * 0.29f, c.y + t * 1.2f), size * 0.032f, kColAccent);
    }

    enum class ButtonStyle { Primary, Secondary, Danger };

    bool DrawButton(const char* id, const char* label, ImVec2 size, ButtonStyle style,
        bool enabled = true, float sizePx = 16.0f, bool bold = true)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        bool clicked = false, hovered = false, active = false;
        if (enabled)
        {
            clicked = ImGui::InvisibleButton(id, size);
            hovered = ImGui::IsItemHovered();
            active = ImGui::IsItemActive();
        }
        else
        {
            ImGui::Dummy(size);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 q(p.x + size.x, p.y + size.y);
        const float r = Px(10.0f);
        ImU32 bg = 0, border = 0, txt = kColText;
        switch (style)
        {
        case ButtonStyle::Primary:
            bg = !enabled ? IM_COL32(139, 147, 255, 65)
                          : (active ? kColAccentActive : (hovered ? kColAccentHover : kColAccent));
            txt = enabled ? kColOnAccent : IM_COL32(20, 24, 46, 130);
            break;
        case ButtonStyle::Secondary:
            bg = hovered ? IM_COL32(255, 255, 255, 14) : IM_COL32(255, 255, 255, 4);
            border = hovered ? IM_COL32(62, 72, 124, 255) : kColCardBorder;
            txt = enabled ? kColText : kColFaint;
            break;
        case ButtonStyle::Danger:
            bg = !enabled ? IM_COL32(255, 90, 110, 8)
                          : (active ? IM_COL32(255, 90, 110, 55) : (hovered ? kColRedBgHover : kColRedBg));
            border = enabled ? IM_COL32(255, 100, 120, 145) : IM_COL32(255, 100, 120, 50);
            txt = enabled ? kColRed : IM_COL32(255, 118, 132, 95);
            break;
        }
        if (bg)
            dl->AddRectFilled(p, q, bg, r);
        if (border)
            dl->AddRect(p, q, border, r, 0, Px(1.0f));
        {
            ScopedFont f(bold, sizePx);
            const ImVec2 ts = ImGui::CalcTextSize(label);
            const ImVec2 tp(p.x + (size.x - ts.x) * 0.5f, p.y + (size.y - ts.y) * 0.5f);
            dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), tp, txt, label);
        }
        return clicked;
    }

    enum class IconButtonStyle { Surface, Filled, Ghost };

    bool IconButton(const char* id, Icon icon, ImVec2 size, IconButtonStyle style, ImU32 iconCol,
        bool enabled = true, bool selected = false)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        bool clicked = false, hovered = false, active = false;
        if (enabled)
        {
            clicked = ImGui::InvisibleButton(id, size);
            hovered = ImGui::IsItemHovered();
            active = ImGui::IsItemActive();
        }
        else
        {
            ImGui::Dummy(size);
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 q(p.x + size.x, p.y + size.y);
        const float r = Px(10.0f);
        const bool filled = (style == IconButtonStyle::Filled) || (style == IconButtonStyle::Surface && selected);
        ImU32 bg = 0, border = 0, col = iconCol;
        if (filled)
        {
            bg = !enabled ? IM_COL32(139, 147, 255, 65)
                          : (active ? kColAccentActive : (hovered ? kColAccentHover : kColAccent));
            col = kColOnAccent;
        }
        else if (style == IconButtonStyle::Ghost)
        {
            bg = hovered ? IM_COL32(255, 255, 255, 12) : 0;
            col = hovered ? kColText : iconCol;
        }
        else
        {
            bg = active ? IM_COL32(45, 52, 95, 255) : (hovered ? IM_COL32(35, 41, 76, 255) : IM_COL32(21, 26, 48, 255));
            border = hovered ? IM_COL32(58, 67, 118, 255) : kColCardBorder;
            if (!enabled)
                col = kColFaint;
        }
        if (bg)
            dl->AddRectFilled(p, q, bg, r);
        if (border)
            dl->AddRect(p, q, border, r, 0, Px(1.0f));
        DrawIcon(dl, icon, ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), size.x * 0.44f, col, Px(1.9f));
        return clicked;
    }

    bool ToggleSwitch(const char* id, bool* value, float widthPx = 50.0f, float heightPx = 28.0f)
    {
        const ImVec2 size(Px(widthPx), Px(heightPx));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, size);
        const bool hovered = ImGui::IsItemHovered();
        bool changed = false;
        if (clicked)
        {
            *value = !*value;
            changed = true;
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 q(p.x + size.x, p.y + size.y);
        const bool on = *value;
        const ImU32 bg = on ? (hovered ? kColAccentHover : kColAccent)
                            : (hovered ? IM_COL32(43, 49, 86, 255) : IM_COL32(32, 38, 68, 255));
        dl->AddRectFilled(p, q, bg, size.y * 0.5f);
        const float r = size.y * 0.5f - Px(3.5f);
        const float cy = (p.y + q.y) * 0.5f;
        const float cx = on ? (q.x - size.y * 0.5f) : (p.x + size.y * 0.5f);
        dl->AddCircleFilled(ImVec2(cx, cy), r, on ? IM_COL32(248, 249, 255, 255) : IM_COL32(126, 136, 178, 255));
        return changed;
    }

    ImVec2 BadgeSize(const char* text)
    {
        const ImVec2 ts = TextSize(text, true, 12.5f);
        return ImVec2(ts.x + Px(18.0f), ts.y + Px(8.0f));
    }

    void DrawBadge(ImDrawList* dl, ImVec2 pos, const char* text)
    {
        const ImVec2 sz = BadgeSize(text);
        dl->AddRectFilled(pos, ImVec2(pos.x + sz.x, pos.y + sz.y), kColBadgeBg, sz.y * 0.5f);
        const ImVec2 ts = TextSize(text, true, 12.5f);
        DrawText(dl, ImVec2(pos.x + (sz.x - ts.x) * 0.5f, pos.y + (sz.y - ts.y) * 0.5f), kColBadgeText, text, true, 12.5f);
    }

    bool BeginCard(const char* id, ImVec2 size, float paddingPx)
    {
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        DrawPanel(ImGui::GetWindowDrawList(), pos, ImVec2(pos.x + size.x, pos.y + size.y), Px(14.0f), kColCardBg, kColCardBorder);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(paddingPx), Px(paddingPx)));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        return ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    }

    void EndCard()
    {
        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    void PushInputFrame(float heightPx, float leftPadPx)
    {
        const float lineH = ImGui::GetFontSize();
        float padY = (Px(heightPx) - lineH) * 0.5f;
        if (padY < Px(4.0f))
            padY = Px(4.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(leftPadPx), padY));
    }

    // Shared auto-stop combo (+ custom minutes input when "Custom..." is selected).
    bool DrawAutoStopWidgets(const char* comboId, const char* inputId, ImVec2 rightCenter, float comboW, float heightPx)
    {
        Config& c = g.config;
        const bool custom = kAutoStopPresets[c.autoStopIndex].minutes < 0;
        const float inputW = Px(68.0f);
        const float gap = Px(10.0f);
        const float comboWpx = Px(comboW);
        const float h = Px(heightPx);
        const float totalW = comboWpx + (custom ? inputW + gap : 0.0f);
        float x = rightCenter.x - totalW;
        const float y = rightCenter.y - h * 0.5f;
        bool changed = false;

        PushInputFrame(heightPx, 12.0f);
        if (custom)
        {
            ImGui::SetCursorScreenPos(ImVec2(x, y));
            ImGui::SetNextItemWidth(inputW);
            if (ImGui::InputScalar(inputId, ImGuiDataType_S32, &c.autoStopCustomMinutes, nullptr, nullptr, "%d"))
            {
                c.Sanitize();
                changed = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Minutes (1 - 1440)");
            x += inputW + gap;
        }
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::SetNextItemWidth(comboWpx);
        if (ImGui::BeginCombo(comboId, kAutoStopPresets[c.autoStopIndex].label))
        {
            for (int i = 0; i < kAutoStopPresetCount; ++i)
            {
                if (ImGui::Selectable(kAutoStopPresets[i].label, i == c.autoStopIndex))
                {
                    c.autoStopIndex = i;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopStyleVar();
        return changed;
    }

    // ---------------------------------------------------------------- header
    void DrawHeader(ImVec2 winPos, ImVec2 winSize, float marginX, float marginY, float headerH)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 origin(winPos.x + marginX, winPos.y + marginY);

        const float logo = Px(44.0f);
        const ImVec2 logoPos(origin.x, origin.y + (headerH - logo) * 0.5f);
        DrawLogo(dl, logoPos, logo);

        const char* title = "Discolator";
        const char* subtitle = "Fake game activity for Discord Quests";
        const ImVec2 titleSz = TextSize(title, true, 25.0f);
        const ImVec2 subSz = TextSize(subtitle, false, 15.0f);
        const float textGap = Px(2.0f);
        const float blockH = titleSz.y + textGap + subSz.y;
        const float textX = logoPos.x + logo + Px(14.0f);
        const float blockTop = origin.y + (headerH - blockH) * 0.5f;
        DrawText(dl, ImVec2(textX, blockTop), kColText, title, true, 25.0f);
        DrawText(dl, ImVec2(textX, blockTop + titleSz.y + textGap), kColMuted, subtitle, false, 15.0f);

        const float btn = Px(40.0f);
        const float btnGap = Px(10.0f);
        const float btnY = origin.y + (headerH - btn) * 0.5f;
        float x = winPos.x + winSize.x - marginX - btn;

        ImGui::SetCursorScreenPos(ImVec2(x, btnY));
        if (IconButton("##minimize", Icon::Minimize, ImVec2(btn, btn), IconButtonStyle::Surface, kColText))
        {
            if (Window* w = Window::Active())
                w->Minimize();
        }
        x -= btn + btnGap;
        ImGui::SetCursorScreenPos(ImVec2(x, btnY));
        if (IconButton("##settings", Icon::Gear, ImVec2(btn, btn), IconButtonStyle::Surface, kColText))
            g.requestSettingsPopup = true;
        x -= btnGap;

        const int running = (int)g.sim.Sessions().size();
        char chip[32];
        if (running > 0)
            std::snprintf(chip, sizeof(chip), "%d running", running);
        else
            std::snprintf(chip, sizeof(chip), "idle");
        const ImVec2 chipTextSz = TextSize(chip, false, 14.0f);
        const float dot = Px(9.0f);
        const float chipH = Px(36.0f);
        const float chipW = Px(16.0f) + dot + Px(9.0f) + chipTextSz.x + Px(18.0f);
        const ImVec2 cp(x - chipW, origin.y + (headerH - chipH) * 0.5f);
        DrawPanel(dl, cp, ImVec2(cp.x + chipW, cp.y + chipH), chipH * 0.5f, kColInnerCard, kColCardBorder);
        const ImU32 dotCol = running > 0 ? kColGreen : IM_COL32(135, 145, 190, 255);
        dl->AddCircleFilled(ImVec2(cp.x + Px(16.0f) + dot * 0.5f, cp.y + chipH * 0.5f), dot * 0.5f, dotCol);
        DrawText(dl, ImVec2(cp.x + Px(16.0f) + dot + Px(9.0f), cp.y + (chipH - chipTextSz.y) * 0.5f),
            kColTextSoft, chip, false, 14.0f);

        g.headerBottomY = origin.y + headerH + Px(6.0f);
    }

    // ------------------------------------------------------------ status bar
    void DrawStatusBar(ImVec2 pos, ImVec2 size)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        DrawPanel(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), Px(12.0f), kColCardBg, kColCardBorder);

        std::string text;
        ImU32 col = kColTextSoft;
        if (g.downloader.IsRunning())
        {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "Downloading game list...  %.1f MB",
                (double)g.downloader.BytesReceived() / (1024.0 * 1024.0));
            text = buf;
            col = IM_COL32(125, 155, 255, 255);
        }
        else if (!g.sim.status.empty())
        {
            text = g.sim.status;
            col = g.sim.statusIsError ? kColRed : kColTextSoft;
        }
        else if (!g.loadError.empty())
        {
            text = g.loadError;
            col = kColRed;
        }
        else
        {
            text = "Ready.";
            col = kColFaint;
        }

        const ImVec2 ts = TextSize(text.c_str(), false, 15.0f);
        dl->PushClipRect(pos, ImVec2(pos.x + size.x - Px(12.0f), pos.y + size.y), true);
        DrawText(dl, ImVec2(pos.x + Px(18.0f), pos.y + (size.y - ts.y) * 0.5f), col, text.c_str(), false, 15.0f);
        dl->PopClipRect();
    }

    // ---------------------------------------------------------- game library
    void DrawGameRows(float rowW)
    {
        const int count = (int)g.filtered.size();
        if (count == 0)
        {
            const char* hint = g.search[0] ? "No games match your search."
                : (g.loadError.empty() ? "No games loaded." : "No game list yet - open Settings to download it.");
            const ImVec2 ts = TextSize(hint, false, 15.0f);
            const ImVec2 avail = ImGui::GetContentRegionAvail();
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            DrawText(ImGui::GetWindowDrawList(),
                ImVec2(origin.x + (avail.x - ts.x) * 0.5f, origin.y + (avail.y - ts.y) * 0.5f),
                kColMuted, hint, false, 15.0f);
            return;
        }

        const float rowH = Px(54.0f);
        const float gapY = Px(10.0f);
        const float pitch = rowH + gapY;
        const float totalH = count * pitch - gapY;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        ImGui::SetCursorScreenPos(origin);
        ImGuiListClipper clipper;
        clipper.Begin(count, pitch);

        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            {
                const int idx = g.filtered[row];
                const Game& game = g.games[idx];
                const bool running = g.sim.IsRunning(game.name);
                const bool selected = (g.selected == idx);

                const float y = origin.y + row * pitch;
                const ImVec2 p(origin.x, y);
                const ImVec2 q(p.x + rowW, p.y + rowH);
                const float actionSize = Px(34.0f);
                const float actionPad = Px(12.0f);
                const ImVec2 actionMin(q.x - actionPad - actionSize, p.y + (rowH - actionSize) * 0.5f);
                const float clickW = running ? rowW : rowW - actionPad - actionSize - Px(6.0f);

                ImGui::PushID(idx);
                ImGui::SetCursorScreenPos(p);
                ImGui::InvisibleButton("##row", ImVec2(clickW > Px(10.0f) ? clickW : Px(10.0f), rowH));
                const bool rowHovered = ImGui::IsItemHovered();
                const bool rowClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
                const bool rowDouble = rowHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                if (rowClicked)
                    g.selected = idx;
                if (rowDouble && !running)
                    StartGame(idx);

                if (selected)
                {
                    dl->AddRectFilled(p, q, kColRowSelected, Px(12.0f));
                    dl->AddRect(p, q, kColAccent, Px(12.0f), 0, Px(1.4f));
                }
                else if (rowHovered)
                {
                    dl->AddRectFilled(p, q, kColRowHover, Px(12.0f));
                }

                const float tile = Px(36.0f);
                const ImVec2 tileMin(p.x + Px(10.0f), p.y + (rowH - tile) * 0.5f);
                dl->AddRectFilled(tileMin, ImVec2(tileMin.x + tile, tileMin.y + tile), kColIconBg, Px(10.0f));
                char initial[2] = { '?', 0 };
                if (!game.name.empty())
                {
                    unsigned char first = (unsigned char)game.name[0];
                    if (first > 32 && first < 127)
                    {
                        if (first >= 'a' && first <= 'z')
                            first = (unsigned char)(first - 'a' + 'A');
                        initial[0] = (char)first;
                    }
                }
                const ImVec2 initSz = TextSize(initial, true, 15.5f);
                DrawText(dl, ImVec2(tileMin.x + (tile - initSz.x) * 0.5f, tileMin.y + (tile - initSz.y) * 0.5f),
                    kColText, initial, true, 15.5f);

                const float textX = tileMin.x + tile + Px(15.0f);
                const char* runningBadge = "Running";
                const ImVec2 badgeSz = running ? TextSize(runningBadge, false, 14.0f) : ImVec2(0, 0);
                const float badgeX = q.x - Px(16.0f) - badgeSz.x;
                const float textMaxX = running ? (badgeX - Px(10.0f)) : (actionMin.x - Px(10.0f));

                dl->PushClipRect(ImVec2(textX, p.y), ImVec2(textMaxX, q.y), true);
                const ImVec2 nameSz = TextSize(game.name.c_str(), true, 17.0f);
                DrawText(dl, ImVec2(textX, p.y + (rowH - nameSz.y) * 0.5f), kColText, game.name.c_str(), true, 17.0f);
                dl->PopClipRect();

                if (running)
                    DrawText(dl, ImVec2(badgeX, p.y + (rowH - badgeSz.y) * 0.5f), kColGreen, runningBadge, false, 14.0f);
                else
                {
                    ImGui::SetCursorScreenPos(actionMin);
                    if (IconButton("##play", Icon::Play, ImVec2(actionSize, actionSize), IconButtonStyle::Surface, kColText, true, selected))
                        StartGame(idx);
                }
                ImGui::PopID();
            }
        }

        // Establish the full scroll height after the clipper has finished.
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + totalH));
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    }

    void DrawLibraryCard(ImVec2 pos, ImVec2 size)
    {
        ImGui::SetCursorScreenPos(pos);
        if (BeginCard("##libraryCard", size, 20.0f))
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float innerW = ImGui::GetContentRegionAvail().x;
            const float pad = Px(20.0f);

            const ImVec2 headerPos = ImGui::GetCursorScreenPos();
            {
                ScopedFont f(true, 21.0f);
                ImGui::TextUnformatted("Game library");
            }
            const ImVec2 hMin = ImGui::GetItemRectMin();
            const ImVec2 hMax = ImGui::GetItemRectMax();

            char countLabel[96];
            if (g.search[0])
                std::snprintf(countLabel, sizeof(countLabel), "%s of %s games",
                    FormatCount(g.filtered.size()).c_str(), FormatCount(g.games.size()).c_str());
            else
                std::snprintf(countLabel, sizeof(countLabel), "%s games", FormatCount(g.games.size()).c_str());
            const ImVec2 csz = TextSize(countLabel, false, 15.0f);
            DrawText(dl, ImVec2(headerPos.x + innerW - csz.x, hMin.y + (hMax.y - hMin.y - csz.y) * 0.5f),
                kColMuted, countLabel, false, 15.0f);

            // Search field + add button
            const float fieldH = 44.0f;
            const float plus = Px(fieldH);
            const float searchW = innerW - plus - Px(10.0f);
            ImGui::SetCursorScreenPos(ImVec2(headerPos.x, hMax.y + Px(14.0f)));
            PushInputFrame(fieldH, 38.0f);
            ImGui::SetNextItemWidth(searchW);
            if (ImGui::InputTextWithHint("##search", "Search games", g.search, sizeof(g.search)))
                g.filterDirty = true;
            ImGui::PopStyleVar();
            const ImVec2 sMin = ImGui::GetItemRectMin();
            const ImVec2 sMax = ImGui::GetItemRectMax();
            DrawIcon(dl, Icon::Search, ImVec2(sMin.x + Px(18.0f), (sMin.y + sMax.y) * 0.5f), Px(17.0f), kColMuted, Px(2.0f));

            ImGui::SetCursorScreenPos(ImVec2(sMax.x + Px(10.0f), sMin.y));
            if (IconButton("##addCustom", Icon::Plus, ImVec2(plus, plus), IconButtonStyle::Surface, kColText))
            {
                g.customError.clear();
                g.requestCustomPopup = true;
            }
            if (g.filterDirty)
                RebuildFilter();

            // Game rows
            const float listTop = sMax.y + Px(14.0f);
            const float bottomBtnH = Px(48.0f);
            const float cardBottom = pos.y + size.y - pad;
            float listH = cardBottom - listTop - bottomBtnH - Px(14.0f);
            if (listH < Px(40.0f))
                listH = Px(40.0f);
            ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, listTop));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
            if (ImGui::BeginChild("##gameList", ImVec2(innerW, listH), 0))
                DrawGameRows(ImGui::GetContentRegionAvail().x);
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();

            // Start selected button
            ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, cardBottom - bottomBtnH));
            const bool canStart = g.selected >= 0 && g.selected < (int)g.games.size();
            if (DrawButton("##startSelected", "Start simulating selected", ImVec2(innerW, bottomBtnH),
                    ButtonStyle::Primary, canStart, 17.0f, true))
                StartGame(g.selected);
        }
        EndCard();
    }

    // --------------------------------------------------------------- running
    void DrawRunningRows(float rowW)
    {
        const auto& sessions = g.sim.Sessions();
        const int count = (int)sessions.size();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();

        if (count == 0)
        {
            const char* hint = "Nothing running";
            const ImVec2 ts = TextSize(hint, false, 15.0f);
            const ImVec2 area = ImGui::GetContentRegionAvail();
            DrawText(dl, ImVec2(origin.x + (rowW - ts.x) * 0.5f, origin.y + (area.y - ts.y) * 0.5f),
                kColFaint, hint, false, 15.0f);
            return;
        }

        const float rowH = Px(64.0f);
        const float gapY = Px(10.0f);
        const float pitch = rowH + gapY;
        const float totalH = count * pitch - gapY;
        ImGui::Dummy(ImVec2(rowW, totalH));

        const auto now = std::chrono::steady_clock::now();
        int stopIndex = -1;
        for (int i = 0; i < count; ++i)
        {
            const Session& sess = sessions[i];
            const float y = origin.y + i * pitch;
            const ImVec2 p(origin.x, y);
            const ImVec2 q(p.x + rowW, y + rowH);
            const float stopSize = Px(36.0f);
            const ImVec2 stopMin(q.x - Px(14.0f) - stopSize, y + (rowH - stopSize) * 0.5f);

            DrawPanel(dl, p, q, Px(12.0f), kColInnerCard, IM_COL32(36, 44, 78, 255));

            const float textX = p.x + Px(38.0f);
            const ImVec2 nameSz = TextSize(sess.gameName.c_str(), true, 17.0f);
            const ImVec2 dotCenter(p.x + Px(21.0f), y + Px(12.0f) + nameSz.y * 0.5f);
            dl->AddCircleFilled(dotCenter, Px(5.0f), kColGreen);

            dl->PushClipRect(ImVec2(textX, p.y), ImVec2(stopMin.x - Px(10.0f), q.y), true);
            DrawText(dl, ImVec2(textX, y + Px(12.0f)), kColText, sess.gameName.c_str(), true, 17.0f);
            const long long played = std::chrono::duration_cast<std::chrono::seconds>(now - sess.started).count();
            std::string timeLine = FormatHMS(played);
            if (sess.hasEnd)
            {
                long long left = std::chrono::duration_cast<std::chrono::seconds>(sess.endAt - now).count();
                if (left < 0)
                    left = 0;
                timeLine += "  \xC2\xB7  stops in " + FormatHMS(left);
            }
            DrawText(dl, ImVec2(textX, y + Px(36.0f)), kColMuted, timeLine.c_str(), false, 14.0f);
            dl->PopClipRect();

            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(stopMin);
            if (IconButton("##stopSession", Icon::Stop, ImVec2(stopSize, stopSize), IconButtonStyle::Surface, kColRed))
                stopIndex = i;
            ImGui::PopID();
        }
        if (stopIndex >= 0)
            g.sim.Stop((size_t)stopIndex);
    }

    void DrawRunningCard(ImVec2 pos, ImVec2 size)
    {
        ImGui::SetCursorScreenPos(pos);
        if (BeginCard("##runningCard", size, 20.0f))
        {
            const float pad = Px(20.0f);
            const float innerW = ImGui::GetContentRegionAvail().x;
            const ImVec2 headerPos = ImGui::GetCursorScreenPos();
            {
                ScopedFont f(true, 21.0f);
                ImGui::TextUnformatted("Running");
            }
            const ImVec2 hMin = ImGui::GetItemRectMin();
            const ImVec2 hMax = ImGui::GetItemRectMax();

            const float stopW = Px(102.0f);
            const float stopH = Px(34.0f);
            ImGui::SetCursorScreenPos(ImVec2(headerPos.x + innerW - stopW, hMin.y + (hMax.y - hMin.y - stopH) * 0.5f));
            if (DrawButton("##stopAll", "Stop all", ImVec2(stopW, stopH), ButtonStyle::Danger,
                    !g.sim.Sessions().empty(), 14.5f, true))
                g.sim.StopAll();

            const float listTop = hMax.y + Px(14.0f);
            float listH = (pos.y + size.y - pad) - listTop;
            if (listH < Px(40.0f))
                listH = Px(40.0f);
            ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, listTop));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
            if (ImGui::BeginChild("##runningList", ImVec2(innerW, listH), 0))
                DrawRunningRows(ImGui::GetContentRegionAvail().x);
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
        EndCard();
    }

    // -------------------------------------------------------------- auto-stop
    void DrawAutoStopCard(ImVec2 pos, ImVec2 size)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        DrawPanel(dl, pos, ImVec2(pos.x + size.x, pos.y + size.y), Px(14.0f), kColCardBg, kColCardBorder);
        const char* label = "Auto-stop after";
        const ImVec2 labelSz = TextSize(label, true, 16.0f);
        DrawText(dl, ImVec2(pos.x + Px(20.0f), pos.y + (size.y - labelSz.y) * 0.5f), kColText, label, true, 16.0f);

        if (DrawAutoStopWidgets("##autoStopMain", "##autoStopMainCustom",
                ImVec2(pos.x + size.x - Px(18.0f), pos.y + size.y * 0.5f), 112.0f, 40.0f))
            g.config.Save();
    }

    // --------------------------------------------------------------- settings
    void DrawSettingLabels(ImVec2 start, const char* title, const char* desc, float rowH, const char* badge = nullptr)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 titleSz = TextSize(title, true, 17.0f);
        const ImVec2 descSz = (desc && *desc) ? TextSize(desc, false, 14.0f) : ImVec2(0, 0);
        const float gap = (desc && *desc) ? Px(5.0f) : 0.0f;
        const float total = titleSz.y + gap + descSz.y;
        const float top = start.y + (rowH - total) * 0.5f;
        DrawText(dl, ImVec2(start.x, top), kColText, title, true, 17.0f);
        if (badge && *badge)
        {
            const ImVec2 bsz = BadgeSize(badge);
            DrawBadge(dl, ImVec2(start.x + titleSz.x + Px(12.0f), top + (titleSz.y - bsz.y) * 0.5f), badge);
        }
        if (desc && *desc)
            DrawText(dl, ImVec2(start.x, top + titleSz.y + gap), kColMuted, desc, false, 14.0f);
    }

    void DrawDivider(ImDrawList* dl, float x0, float x1, float y)
    {
        dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), kColDivider, Px(1.0f));
    }

    void DrawSettingsModal()
    {
        const float width = Px(660.0f);
        const float padX = Px(30.0f);
        const float padY = Px(26.0f);
        const float rowH = Px(80.0f);
        const float rowHCompact = Px(70.0f);
        const float rowHAuto = Px(78.0f);

        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, padY));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, Px(18.0f));
        if (ImGui::BeginPopupModal("Settings", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 contentTop = ImGui::GetCursorScreenPos();
            const float contentW = ImGui::GetContentRegionAvail().x;
            const float right = contentTop.x + contentW;
            bool close = false;
            bool changed = false;
            Config& c = g.config;

            const ImVec2 titleSz = TextSize("Settings", true, 25.0f);
            DrawText(dl, contentTop, kColText, "Settings", true, 25.0f);
            const float xBtn = Px(32.0f);
            ImGui::SetCursorScreenPos(ImVec2(right - xBtn, contentTop.y + (titleSz.y - xBtn) * 0.5f));
            if (IconButton("##settingsClose", Icon::Close, ImVec2(xBtn, xBtn), IconButtonStyle::Ghost, kColMuted))
                close = true;

            float y = contentTop.y + titleSz.y + Px(20.0f);
            auto sectionLabel = [&](const char* text)
            {
                const ImVec2 ts = TextSize(text, true, 12.5f);
                DrawText(dl, ImVec2(contentTop.x, y), kColMuted, text, true, 12.5f);
                y += ts.y + Px(8.0f);
            };

            sectionLabel("BEHAVIOR");

            // Row: delete fake exe + Clean folder
            {
                const ImVec2 rowStart(contentTop.x, y);
                DrawSettingLabels(rowStart, "Delete fake exe when a game stops",
                    "Removes the temporary executable after the session.", rowH);
                const ImVec2 toggleSize(Px(50.0f), Px(28.0f));
                const float toggleX = right - toggleSize.x;
                ImGui::SetCursorScreenPos(ImVec2(toggleX, rowStart.y + (rowH - toggleSize.y) * 0.5f));
                if (ToggleSwitch("##optDelete", &c.deleteOnStop))
                    changed = true;

                const char* cleanLabel = "Clean folder";
                const float cleanW = TextSize(cleanLabel, true, 14.0f).x + Px(30.0f);
                const float cleanH = Px(38.0f);
                ImGui::SetCursorScreenPos(ImVec2(toggleX - Px(20.0f) - cleanW, rowStart.y + (rowH - cleanH) * 0.5f));
                if (DrawButton("##cleanFolder", cleanLabel, ImVec2(cleanW, cleanH), ButtonStyle::Secondary, true, 14.0f, true))
                    g.sim.CleanFolder();
                DrawDivider(dl, contentTop.x, right, rowStart.y + rowH - Px(2.0f));
                y += rowH;
            }
            // Row: hide taskbar button
            {
                const ImVec2 rowStart(contentTop.x, y);
                DrawSettingLabels(rowStart, "Hide taskbar button", nullptr, rowHCompact, "Experimental");
                const ImVec2 toggleSize(Px(50.0f), Px(28.0f));
                ImGui::SetCursorScreenPos(ImVec2(right - toggleSize.x, rowStart.y + (rowHCompact - toggleSize.y) * 0.5f));
                if (ToggleSwitch("##optTaskbar", &c.hideTaskbar))
                    changed = true;
                DrawDivider(dl, contentTop.x, right, rowStart.y + rowHCompact - Px(2.0f));
                y += rowHCompact;
            }
            // Row: start with Windows
            {
                const ImVec2 rowStart(contentTop.x, y);
                DrawSettingLabels(rowStart, "Start with Windows", "Launches minimized to the tray.", rowH);
                const ImVec2 toggleSize(Px(50.0f), Px(28.0f));
                ImGui::SetCursorScreenPos(ImVec2(right - toggleSize.x, rowStart.y + (rowH - toggleSize.y) * 0.5f));
                if (ToggleSwitch("##optAutostart", &g.autostart))
                    SetAutostart(g.autostart);
                DrawDivider(dl, contentTop.x, right, rowStart.y + rowH - Px(2.0f));
                y += rowH;
            }
            // Row: auto-stop
            {
                const ImVec2 rowStart(contentTop.x, y);
                DrawSettingLabels(rowStart, "Auto-stop after", nullptr, rowHAuto);
                if (DrawAutoStopWidgets("##autoStopSettings", "##autoStopSettingsCustom",
                        ImVec2(right, rowStart.y + rowHAuto * 0.5f), 118.0f, 40.0f))
                    changed = true;
                y += rowHAuto + Px(12.0f);
            }

            sectionLabel("GAME LIST");
            {
                const ImVec2 panelPos(contentTop.x, y);
                const float panelH = Px(92.0f);
                const ImVec2 panelMax(panelPos.x + contentW, panelPos.y + panelH);
                DrawPanel(dl, panelPos, panelMax, Px(14.0f), kColInnerCard, kColCardBorder);

                const char* b1 = "Reload list";
                const char* b2 = "Download fresh list";
                const float btnH = Px(40.0f);
                const float bw1 = TextSize(b1, true, 14.5f).x + Px(30.0f);
                const float bw2 = TextSize(b2, true, 14.5f).x + Px(30.0f);
                const float btnY = panelPos.y + (panelH - btnH) * 0.5f;
                const float b2x = panelMax.x - Px(18.0f) - bw2;
                const float b1x = b2x - Px(12.0f) - bw1;

                const float p = Px(18.0f);
                char title[64];
                std::snprintf(title, sizeof(title), "%s games", FormatCount(g.games.size()).c_str());
                const ImVec2 tsz = TextSize(title, true, 18.0f);
                DrawText(dl, ImVec2(panelPos.x + p, panelPos.y + Px(18.0f)), kColText, title, true, 18.0f);

                std::string sub;
                ImU32 subCol = kColMuted;
                if (!g.loadError.empty())
                {
                    sub = g.loadError;
                    subCol = kColRed;
                }
                else
                {
                    sub = FormatCount(g.loadFileBytes / 1024) + " KB  \xC2\xB7  Build " + BuildDate();
                }
                const float subY = panelPos.y + Px(18.0f) + tsz.y + Px(5.0f);
                dl->PushClipRect(ImVec2(panelPos.x + p, panelPos.y), ImVec2(b1x - Px(12.0f), panelMax.y), true);
                DrawText(dl, ImVec2(panelPos.x + p, subY), subCol, sub.c_str(), false, 14.0f);
                dl->PopClipRect();

                ImGui::SetCursorScreenPos(ImVec2(b1x, btnY));
                if (DrawButton("##reloadList", b1, ImVec2(bw1, btnH), ButtonStyle::Secondary, true, 14.5f, true))
                    ReloadGames();
                ImGui::SetCursorScreenPos(ImVec2(b2x, btnY));
                const bool downloading = g.downloader.IsRunning();
                if (DrawButton("##downloadList", b2, ImVec2(bw2, btnH), ButtonStyle::Secondary, !downloading, 14.5f, true))
                    g.downloader.Start(paths::GameListCacheFile());
                y += panelH + Px(22.0f);
            }

            const float doneW = Px(108.0f);
            const float doneH = Px(46.0f);
            ImGui::SetCursorScreenPos(ImVec2(right - doneW, y));
            if (DrawButton("##settingsDone", "Done", ImVec2(doneW, doneH), ButtonStyle::Primary, true, 16.5f, true))
                close = true;
            ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y + doneH));
            ImGui::Dummy(ImVec2(1.0f, 1.0f));

            if (changed)
                g.config.Save();
            if (close || (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    }

    // --------------------------------------------------------- add custom game
    void DrawCustomGameModal()
    {
        const float width = Px(590.0f);
        const float padX = Px(30.0f);
        const float padY = Px(26.0f);

        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padX, padY));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, Px(18.0f));
        if (ImGui::BeginPopupModal("Add custom game", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 contentTop = ImGui::GetCursorScreenPos();
            const float contentW = ImGui::GetContentRegionAvail().x;
            const float right = contentTop.x + contentW;
            bool close = false;
            bool submitted = false;
            bool edited = false;

            const ImVec2 tsz = TextSize("Add custom game", true, 24.0f);
            DrawText(dl, contentTop, kColText, "Add custom game", true, 24.0f);
            const char* subtitle = "Register a game that isn't in the list.";
            const ImVec2 ssz = TextSize(subtitle, false, 14.5f);
            DrawText(dl, ImVec2(contentTop.x, contentTop.y + tsz.y + Px(4.0f)), kColMuted, subtitle, false, 14.5f);

            const float xBtn = Px(32.0f);
            ImGui::SetCursorScreenPos(ImVec2(right - xBtn, contentTop.y + (tsz.y - xBtn) * 0.5f));
            if (IconButton("##customClose", Icon::Close, ImVec2(xBtn, xBtn), IconButtonStyle::Ghost, kColMuted))
                close = true;

            float y = contentTop.y + tsz.y + Px(4.0f) + ssz.y + Px(20.0f);
            auto label = [&](const char* text)
            {
                const ImVec2 lsz = TextSize(text, true, 15.0f);
                DrawText(dl, ImVec2(contentTop.x, y), kColText, text, true, 15.0f);
                y += lsz.y + Px(8.0f);
            };
            const float fieldH = 44.0f;

            label("Game name");
            ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y));
            ImGui::SetNextItemWidth(contentW);
            PushInputFrame(fieldH, 16.0f);
            if (ImGui::InputTextWithHint("##customName", "Marathon", g.customName, sizeof(g.customName)))
                edited = true;
            ImGui::PopStyleVar();
            y += Px(fieldH) + Px(16.0f);

            label("Exe path");
            ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y));
            ImGui::SetNextItemWidth(contentW);
            PushInputFrame(fieldH, 16.0f);
            const char* exeHint = g.customExeHasFolder
                ? "Game folder\\game.exe (e.g. Marathon\\Marathon.exe)"
                : "Marathon.exe or x64\\Marathon.exe";
            if (ImGui::InputTextWithHint("##customExe", exeHint, g.customExe, sizeof(g.customExe)))
                edited = true;
            ImGui::PopStyleVar();
            y += Px(fieldH) + Px(14.0f);

            // Option: the exe path already contains the game folder
            {
                ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y));
                if (ToggleSwitch("##customExeHasFolder", &g.customExeHasFolder, 42.0f, 24.0f))
                    edited = true;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("When on, the exe path must start with the game folder, e.g. GameFolder\\game.exe.");
                const char* optLabel = "Exe path includes the game folder";
                const ImVec2 optSz = TextSize(optLabel, true, 14.5f);
                const float optY = y + (Px(24.0f) - optSz.y) * 0.5f;
                DrawText(dl, ImVec2(contentTop.x + Px(42.0f) + Px(10.0f), optY), kColText, optLabel, true, 14.5f);
                y += Px(24.0f) + Px(16.0f);
            }

            // Manifest toggle card
            const float toggleCardH = Px(74.0f);
            DrawPanel(dl, ImVec2(contentTop.x, y), ImVec2(right, y + toggleCardH), Px(14.0f), kColInnerCard, kColCardBorder);
            {
                const ImVec2 t1 = TextSize("Create Steam manifest", true, 16.0f);
                const ImVec2 t2 = TextSize("Needed by some quests.", false, 14.0f);
                const float blockH = t1.y + Px(4.0f) + t2.y;
                const float top = y + (toggleCardH - blockH) * 0.5f;
                DrawText(dl, ImVec2(contentTop.x + Px(18.0f), top), kColText, "Create Steam manifest", true, 16.0f);
                DrawText(dl, ImVec2(contentTop.x + Px(18.0f), top + t1.y + Px(4.0f)), kColMuted, "Needed by some quests.", false, 14.0f);
                const ImVec2 toggleSize(Px(50.0f), Px(28.0f));
                ImGui::SetCursorScreenPos(ImVec2(right - Px(18.0f) - toggleSize.x, y + (toggleCardH - toggleSize.y) * 0.5f));
                if (ToggleSwitch("##customSteam", &g.customManifest))
                    edited = true;
            }
            y += toggleCardH + Px(16.0f);

            if (g.customManifest)
            {
                label("Steam AppID");
                ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y));
                ImGui::SetNextItemWidth(contentW);
                PushInputFrame(fieldH, 16.0f);
                if (ImGui::InputTextWithHint("##customAppId", "3065800", g.customAppId, sizeof(g.customAppId)))
                    edited = true;
                ImGui::PopStyleVar();
                y += Px(fieldH) + Px(16.0f);

                DrawText(dl, ImVec2(contentTop.x, y), kColText, "Manifest template", true, 15.0f);
                const char* insertLabel = "Insert template";
                const float insertW = TextSize(insertLabel, true, 14.0f).x + Px(28.0f);
                const float insertH = Px(34.0f);
                ImGui::SetCursorScreenPos(ImVec2(right - insertW, y - Px(6.0f)));
                if (DrawButton("##insertTemplate", insertLabel, ImVec2(insertW, insertH), ButtonStyle::Secondary, true, 14.0f, true))
                {
                    Game tmp;
                    tmp.name = g.customName;
                    tmp.executables.push_back(g.customExe);
                    tmp.exeHasFolder = g.customExeHasFolder;
                    tmp.steamAppId = g.customAppId;
                    std::snprintf(g.customManifestText, sizeof(g.customManifestText), "%s", tmp.DefaultManifest().c_str());
                    edited = true;
                }
                y += insertH + Px(10.0f);
                ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y));
                ImGui::SetNextItemWidth(contentW);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(14.0f), Px(10.0f)));
                if (ImGui::InputTextMultiline("##customManifest", g.customManifestText, sizeof(g.customManifestText),
                        ImVec2(contentW, Px(112.0f))))
                    edited = true;
                if (g.customManifestText[0] == '\0' && !ImGui::IsItemActive())
                {
                    const ImVec2 mm = ImGui::GetItemRectMin();
                    DrawText(dl, ImVec2(mm.x + Px(16.0f), mm.y + Px(12.0f)), kColFaint,
                        "Leave empty to use the default template", false, 14.0f);
                }
                ImGui::PopStyleVar();
                y += Px(112.0f) + Px(16.0f);
            }

            if (edited && !g.customError.empty())
                g.customError.clear();

            if (!g.customError.empty())
            {
                const ImVec2 esz = DrawTextWrapped(dl, ImVec2(contentTop.x, y), kColRed,
                    g.customError.c_str(), false, 14.0f, contentW);
                y += esz.y + Px(12.0f);
            }

            const float btnH = Px(46.0f);
            const float cancelW = Px(110.0f);
            const float addW = Px(126.0f);
            ImGui::SetCursorScreenPos(ImVec2(right - addW, y));
            if (DrawButton("##addGame", "Add game", ImVec2(addW, btnH), ButtonStyle::Primary, true, 16.5f, true))
                submitted = true;
            ImGui::SetCursorScreenPos(ImVec2(right - addW - Px(12.0f) - cancelW, y));
            if (DrawButton("##cancelGame", "Cancel", ImVec2(cancelW, btnH), ButtonStyle::Secondary, true, 16.5f, true))
                close = true;
            ImGui::SetCursorScreenPos(ImVec2(contentTop.x, y + btnH));
            ImGui::Dummy(ImVec2(1.0f, 1.0f));

            if (submitted)
            {
                std::string error;
                if (SaveCustomGame(paths::CustomGamesFile(), g.customName, g.customExe,
                        g.customManifest ? g.customAppId : "",
                        g.customManifest ? g.customManifestText : "",
                        g.customExeHasFolder, error))
                {
                    const std::string added = g.customName;
                    ReloadGames();
                    g.sim.SetStatus("Added " + added + ".", false);
                    g.customName[0] = '\0';
                    g.customExe[0] = '\0';
                    g.customExeHasFolder = false;
                    g.customAppId[0] = '\0';
                    g.customManifestText[0] = '\0';
                    g.customManifest = false;
                    g.customError.clear();
                    close = true;
                }
                else
                {
                    g.customError = error;
                }
            }
            if (close || (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape)))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
    }
}

void AppInit()
{
    if (g.initialized)
        return;                // safe to call more than once
    g.initialized = true;

    g.config = Config::Load();
    g.autostart = IsAutostartEnabled();
    if (g.autostart)
        SetAutostart(true);   // refresh the path in case the exe was moved
    ReloadGames();
}

void AppShutdown()
{
    g.downloader.Cancel();     // don't leave a download thread behind
    g.sim.StopAll();           // also removes the fake exes if "delete on stop" is on
    g.config.Save();
}

void AppBackgroundTick()
{
    AppInit();

    g.sim.deleteOnStop = g.config.deleteOnStop;
    g.sim.Update();            // exited processes + auto-stop timers

    std::string message;
    bool        success = false;
    if (g.downloader.PollFinished(message, success))
    {
        if (success)
            ReloadGames();
        g.sim.SetStatus(message, !success);
    }
}

void AppFrame()
{
    AppInit();

    g.sim.deleteOnStop = g.config.deleteOnStop;
    g.sim.Update();

    {
        std::string message;
        bool        success = false;
        if (g.downloader.PollFinished(message, success))
        {
            if (success)
                ReloadGames();
            g.sim.SetStatus(message, !success);
        }
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::Begin("##main", nullptr, flags);

    const ImVec2 winPos = ImGui::GetWindowPos();
    const ImVec2 winSize = ImGui::GetWindowSize();
    const float marginX = Px(28.0f);
    const float marginY = Px(22.0f);
    const float headerH = Px(64.0f);
    const float statusH = Px(48.0f);

    DrawHeader(winPos, winSize, marginX, marginY, headerH);

    const ImVec2 statusPos(winPos.x + marginX, winPos.y + winSize.y - marginY - statusH);
    const ImVec2 statusSize(winSize.x - marginX * 2.0f, statusH);
    DrawStatusBar(statusPos, statusSize);

    const float gap = Px(20.0f);
    const float contentTop = winPos.y + marginY + headerH + Px(16.0f);
    float contentH = (statusPos.y - Px(16.0f)) - contentTop;
    if (contentH < Px(200.0f))
        contentH = Px(200.0f);
    const float contentW = winSize.x - marginX * 2.0f;

    float rightW = contentW * 0.44f;
    if (rightW < Px(300.0f)) rightW = Px(300.0f);
    if (rightW > Px(430.0f)) rightW = Px(430.0f);
    if (contentW - gap - rightW < Px(350.0f))
    {
        const float fallback = contentW - gap - Px(350.0f);
        rightW = fallback > Px(240.0f) ? fallback : Px(240.0f);
    }
    const float leftW = contentW - gap - rightW;

    const ImVec2 leftPos(winPos.x + marginX, contentTop);
    const ImVec2 rightPos(leftPos.x + leftW + gap, contentTop);
    const float autoH = Px(70.0f);
    float runningH = contentH - autoH - gap;
    if (runningH < Px(150.0f))
        runningH = Px(150.0f);
    const ImVec2 autoPos(rightPos.x, rightPos.y + runningH + gap);

    DrawLibraryCard(leftPos, ImVec2(leftW, contentH));
    DrawRunningCard(rightPos, ImVec2(rightW, runningH));
    DrawAutoStopCard(autoPos, ImVec2(rightW, autoH));

    // Drag the window from the header bar.
    if (Window* w = Window::Active())
    {
        static bool draggingWindow = false;
        const ImGuiIO& io = ImGui::GetIO();
        if (!draggingWindow && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
            !ImGui::IsAnyItemHovered() &&
            io.MousePos.y >= winPos.y && io.MousePos.y <= g.headerBottomY)
        {
            draggingWindow = true;
            w->StartDrag();
        }
        if (draggingWindow)
        {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
                w->UpdateDrag();
            else
            {
                w->EndDrag();
                draggingWindow = false;
            }
        }
    }

    if (g.requestSettingsPopup)
    {
        ImGui::OpenPopup("Settings");
        g.requestSettingsPopup = false;
    }
    if (g.requestCustomPopup)
    {
        ImGui::OpenPopup("Add custom game");
        g.requestCustomPopup = false;
    }
    DrawSettingsModal();
    DrawCustomGameModal();

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}
