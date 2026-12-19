#include "theme.h"

#include "imgui.h"

void ApplyTheme()
{
    ImGui::StyleColorsDark();

    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding      = 16.0f;
    s.ChildRounding       = 16.0f;
    s.FrameRounding       = 11.0f;
    s.PopupRounding       = 18.0f;
    s.GrabRounding        = 8.0f;
    s.ScrollbarRounding   = 8.0f;
    s.WindowPadding       = ImVec2(18.0f, 18.0f);
    s.FramePadding        = ImVec2(14.0f, 11.0f);
    s.ItemSpacing         = ImVec2(8.0f, 7.0f);
    s.ItemInnerSpacing    = ImVec2(8.0f, 6.0f);
    s.FrameBorderSize     = 1.0f;
    s.PopupBorderSize     = 1.0f;
    s.ChildBorderSize     = 1.0f;
    s.ScrollbarSize       = 6.0f;
    s.DisabledAlpha       = 0.45f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg]              = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_ChildBg]               = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_PopupBg]               = ImVec4(0.075f, 0.090f, 0.155f, 1.00f);   // modal panels
    c[ImGuiCol_Border]                = ImVec4(0.18f, 0.21f, 0.37f, 1.00f);     // inputs, separators
    c[ImGuiCol_Text]                  = ImVec4(0.94f, 0.95f, 0.99f, 1.00f);
    c[ImGuiCol_TextDisabled]          = ImVec4(0.55f, 0.59f, 0.73f, 1.00f);

    c[ImGuiCol_FrameBg]               = ImVec4(0.047f, 0.059f, 0.110f, 1.00f);
    c[ImGuiCol_FrameBgHovered]        = ImVec4(0.067f, 0.082f, 0.155f, 1.00f);
    c[ImGuiCol_FrameBgActive]         = ImVec4(0.082f, 0.100f, 0.188f, 1.00f);

    c[ImGuiCol_Header]                = ImVec4(0.545f, 0.576f, 1.00f, 0.24f);
    c[ImGuiCol_HeaderHovered]         = ImVec4(0.545f, 0.576f, 1.00f, 0.16f);
    c[ImGuiCol_HeaderActive]          = ImVec4(0.545f, 0.576f, 1.00f, 0.34f);

    // Standard buttons are drawn by our own helpers; these colors only style the combo arrow area.
    c[ImGuiCol_Button]                = c[ImGuiCol_FrameBg];
    c[ImGuiCol_ButtonHovered]         = c[ImGuiCol_FrameBgHovered];
    c[ImGuiCol_ButtonActive]          = c[ImGuiCol_FrameBgActive];

    c[ImGuiCol_CheckMark]             = ImVec4(0.545f, 0.576f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab]            = ImVec4(0.545f, 0.576f, 1.00f, 1.00f);

    c[ImGuiCol_ScrollbarBg]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    c[ImGuiCol_ScrollbarGrab]         = ImVec4(0.30f, 0.34f, 0.55f, 0.45f);
    c[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.38f, 0.43f, 0.68f, 0.70f);
    c[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.545f, 0.576f, 1.00f, 0.85f);

    c[ImGuiCol_Separator]             = ImVec4(0.18f, 0.21f, 0.37f, 1.00f);
    c[ImGuiCol_SeparatorHovered]      = ImVec4(0.30f, 0.34f, 0.58f, 1.00f);
    c[ImGuiCol_SeparatorActive]       = ImVec4(0.545f, 0.576f, 1.00f, 1.00f);

    c[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.008f, 0.010f, 0.024f, 0.74f);
    c[ImGuiCol_NavCursor]             = ImVec4(0.545f, 0.576f, 1.00f, 1.00f);
}
