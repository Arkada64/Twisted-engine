#pragma once

// Twisted Engine's look on Dear ImGui, in an SDL3 window (window.h): a dark garage lit by a fire behind a slowly rolling
// tyre, a menu rail on the left, flat scorched panels. Special Elite (headings) and Barlow (everything else).

#include "imgui.h"

#include <string>

namespace ui
{
    // cross, circle, triangle, square keep their names from the launcher this one is built on: flame, red, green, sand.
    namespace color
    {
        constexpr unsigned bg = 0x090706, ink = 0xf3e9dc, inkDim = 0xc2b3a1, inkFaint = 0x978877, accent = 0xe0431f;
        constexpr unsigned cross = 0xff9a3c, circle = 0xff6a55, triangle = 0xa6c96f, square = 0xd9b98f;
        constexpr unsigned good = 0xa6c96f, wip = 0xf4bf4f, early = 0xff6a55, link = 0xf0b98c, focus = 0xffd9b0;
    }
    ImU32 rgba(unsigned rgb, float alpha = 1.0f);
    ImVec4 vec(unsigned rgb, float alpha = 1.0f);

    extern float scale; // the monitor's DPI scale
    inline float S(float v) { return v * scale; }

    struct Fonts
    {
        ImFont *text = nullptr; // Barlow
        ImFont *head = nullptr; // Special Elite (headings, the wordmark), else the text font
        ImFont *mono = nullptr; // Cascadia Mono or Consolas (logs), else the text font
    };
    extern Fonts fonts;
    // After win::open: the two fonts from the exe's resources, the monospace font from Windows, the style.
    void setup();

    // The background, on ImGui's background draw list (after win::beginFrame): the firelight, the tyre and the embers
    // (still when motion is off).
    void drawBackground(double time, bool motion);
    void releaseBackground();
    // The menu rail on the left: its panel (call first), and an entry (true when pressed).
    inline constexpr float railWidth = 218;
    void drawRailPanel(float height);
    bool railItem(const char *label, bool selected, ImVec2 size);

    // Text helpers (sizes before the DPI scale).
    void text(const char *s, float size, unsigned rgb, float alpha = 1.0f);
    void textWrapped(const char *s, float size, unsigned rgb, float alpha = 1.0f);
    // Glowing text with a faux-bold weight and letter spacing (the wordmark, the title).
    // Set in the heading font.
    void glowText(ImVec2 pos, const char *s, float size, unsigned rgb, float spacing, bool bold, float glow);
    ImVec2 measure(const char *s, float size, float spacing = 0.0f, bool head = false);

    enum class Kind
    {
        Primary, // the flame-to-red gradient, glowing
        Normal,  // a dark plate
        Danger,  // a dark plate with red text
        Quiet,   // text only (links, tabs)
    };
    bool button(const char *label, ImVec2 size, Kind kind = Kind::Normal, bool enabled = true, float textSize = 20.0f);
    // A pill that is selected or not (tabs, segmented choices).
    bool pill(const char *label, bool selected, float textSize = 17.0f, bool enabled = true);
    void progressBar(float fraction, ImVec2 size, double time);
    // A panel from the cursor: begin returns its inner origin; end closes it at the content's height.
    void beginCard(float width, float padding = 28.0f);
    void endCard();
    // A status dot (Pending, Running, Done, Skipped, Failed: 0..4).
    void statusDot(ImVec2 centre, int state, double time);
    void spinner(ImVec2 centre, float radius, double time);
}
