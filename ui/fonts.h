#pragma once

void  LoadFonts(float dpiScale);
float UiScale();

// Pushes the regular or semibold font at a base size (in px at 100% DPI).
// Falls back to the default ImGui font when Segoe UI is not available.
class ScopedFont
{
public:
    ScopedFont(bool bold, float sizePx = 16.0f);
    ~ScopedFont();
    ScopedFont(const ScopedFont&) = delete;
    ScopedFont& operator=(const ScopedFont&) = delete;

private:
    bool pushed_ = false;
};
