#include "ui.h"
#include "platform.h"
#include "window.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace ui
{
    float scale = 1.0f;
    Fonts fonts;

    ImU32 rgba(unsigned rgb, float alpha)
    {
        return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255));
    }

    ImVec4 vec(unsigned rgb, float alpha)
    {
        return ImVec4(((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha);
    }

    void setup()
    {
        ImGuiIO &io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard; // Tab, arrows, Enter, Space, Esc as usual

        size_t size = 0;
        const void *exo = plat::resource("TEXTFONT", size);
        if (exo && size)
        {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false; // the exe's resource, read only
            std::snprintf(cfg.Name, sizeof(cfg.Name), "Barlow");
            fonts.text = io.Fonts->AddFontFromMemoryTTF(const_cast<void *>(exo), static_cast<int>(size), S(20), &cfg);
        }
        const void *head = plat::resource("HEADFONT", size);
        if (head && size)
        {
            ImFontConfig cfg;
            cfg.FontDataOwnedByAtlas = false;
            std::snprintf(cfg.Name, sizeof(cfg.Name), "Special Elite");
            fonts.head = io.Fonts->AddFontFromMemoryTTF(const_cast<void *>(head), static_cast<int>(size), S(40), &cfg);
        }
#ifdef _WIN32
        const std::string windir = plat::getEnv("WINDIR").empty() ? "C:\\Windows" : plat::getEnv("WINDIR");
        std::vector<std::string> monoFiles;
        for (const char *name : {"CascadiaMono.ttf", "CascadiaCode.ttf", "consola.ttf"})
            monoFiles.push_back(windir + "\\Fonts\\" + name);
#else
        const std::vector<std::string> monoFiles = {
            "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
            "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf", "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
            "/usr/share/fonts/liberation-mono/LiberationMono-Regular.ttf", "/usr/share/fonts/TTF/LiberationMono-Regular.ttf",
            "/usr/share/fonts/noto/NotoSansMono-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf"};
#endif
        for (const std::string &file : monoFiles)
        {
            std::error_code ec;
            if (std::filesystem::exists(plat::path(file), ec))
            {
                fonts.mono = io.Fonts->AddFontFromFileTTF(file.c_str(), S(16));
                if (fonts.mono)
                    break;
            }
        }
        if (!fonts.text)
            fonts.text = io.Fonts->Fonts[0];
        if (!fonts.mono)
            fonts.mono = fonts.text;
        if (!fonts.head)
            fonts.head = fonts.text;
        io.FontDefault = fonts.text;

        ImGuiStyle &st = ImGui::GetStyle();
        st.FontSizeBase = S(20);
        st.WindowPadding = ImVec2(0, 0);
        st.WindowBorderSize = 0;
        st.FramePadding = ImVec2(S(14), S(9));
        st.ItemSpacing = ImVec2(S(12), S(12));
        st.ItemInnerSpacing = ImVec2(S(10), S(8));
        st.FrameRounding = S(3);
        st.PopupRounding = S(4);
        st.GrabRounding = S(3);
        st.WindowRounding = S(4);
        st.ChildRounding = S(4);
        st.ScrollbarRounding = S(10);
        st.ScrollbarSize = S(12);
        st.FrameBorderSize = 1;
        st.PopupBorderSize = 1;
        st.PopupRounding = S(4);
        st.SelectableTextAlign = ImVec2(0, 0.5f);

        ImVec4 *c = st.Colors;
        const ImVec4 none(0, 0, 0, 0);
        c[ImGuiCol_Text] = vec(color::ink);
        c[ImGuiCol_TextDisabled] = vec(color::inkFaint);
        c[ImGuiCol_WindowBg] = none;
        c[ImGuiCol_ChildBg] = none;
        c[ImGuiCol_PopupBg] = ImVec4(20 / 255.0f, 15 / 255.0f, 13 / 255.0f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(230 / 255.0f, 190 / 255.0f, 150 / 255.0f, 0.22f);
        c[ImGuiCol_BorderShadow] = none;
        c[ImGuiCol_FrameBg] = ImVec4(58 / 255.0f, 42 / 255.0f, 34 / 255.0f, 0.75f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(84 / 255.0f, 58 / 255.0f, 42 / 255.0f, 0.85f);
        c[ImGuiCol_FrameBgActive] = ImVec4(104 / 255.0f, 68 / 255.0f, 44 / 255.0f, 0.9f);
        c[ImGuiCol_Button] = c[ImGuiCol_FrameBg];
        c[ImGuiCol_ButtonHovered] = c[ImGuiCol_FrameBgHovered];
        c[ImGuiCol_ButtonActive] = c[ImGuiCol_FrameBgActive];
        c[ImGuiCol_Header] = vec(color::accent, 0.22f);
        c[ImGuiCol_HeaderHovered] = vec(color::cross, 0.28f);
        c[ImGuiCol_HeaderActive] = vec(color::accent, 0.4f);
        c[ImGuiCol_CheckMark] = vec(color::triangle);
        c[ImGuiCol_SliderGrab] = vec(color::cross);
        c[ImGuiCol_SliderGrabActive] = vec(color::accent);
        c[ImGuiCol_ScrollbarBg] = none;
        c[ImGuiCol_ScrollbarGrab] = ImVec4(180 / 255.0f, 130 / 255.0f, 95 / 255.0f, 0.5f);
        c[ImGuiCol_ScrollbarGrabHovered] = vec(color::cross, 0.7f);
        c[ImGuiCol_ScrollbarGrabActive] = vec(color::accent, 0.8f);
        c[ImGuiCol_Separator] = c[ImGuiCol_Border];
        c[ImGuiCol_TextSelectedBg] = ImVec4(1.0f, 130 / 255.0f, 50 / 255.0f, 0.4f);
        c[ImGuiCol_NavCursor] = vec(color::focus);
        c[ImGuiCol_ModalWindowDimBg] = ImVec4(5 / 255.0f, 3 / 255.0f, 2 / 255.0f, 0.78f);
        c[ImGuiCol_PlotHistogram] = vec(color::cross);
    }

    // ---- background ----

    namespace
    {
        constexpr float kTau = 6.28318531f;

        float smoothstep(float a, float b, float x)
        {
            const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        }

        float hash(float n)
        {
            const float s = std::sin(n * 12.9898f) * 43758.5453f;
            return s - std::floor(s);
        }

        // The fire behind the tyre, as a mesh of coloured quads (the GPU interpolates between the vertices: no texture).
        void drawFirelight(ImDrawList *dl, float W, float H, ImVec2 fire, float reach, float flicker)
        {
            constexpr int cols = 56, rows = 38;
            const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
            dl->PrimReserve(cols * rows * 6, (cols + 1) * (rows + 1));
            const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
            for (int y = 0; y <= rows; ++y)
                for (int x = 0; x <= cols; ++x)
                {
                    const ImVec2 p(W * x / cols, H * y / rows);
                    const float d = std::sqrt((p.x - fire.x) * (p.x - fire.x) + (p.y - fire.y) * (p.y - fire.y)) / reach;
                    const float far = std::exp(-d * d * 1.5f) * flicker, near = std::exp(-d * d * 5.5f) * flicker;
                    const float r = 9 + 96 * far + 118 * near, g = 7 + 20 * far + 58 * near, b = 6 + 7 * far + 12 * near;
                    dl->PrimWriteVtx(p, uv, IM_COL32(static_cast<int>(std::min(r, 255.0f)), static_cast<int>(std::min(g, 255.0f)),
                                                     static_cast<int>(std::min(b, 255.0f)), 255));
                }
            for (int y = 0; y < rows; ++y)
                for (int x = 0; x < cols; ++x)
                {
                    const ImDrawIdx a = static_cast<ImDrawIdx>(base + y * (cols + 1) + x), b = static_cast<ImDrawIdx>(a + 1),
                                    c = static_cast<ImDrawIdx>(a + cols + 1), d = static_cast<ImDrawIdx>(c + 1);
                    dl->PrimWriteIdx(a), dl->PrimWriteIdx(b), dl->PrimWriteIdx(d);
                    dl->PrimWriteIdx(a), dl->PrimWriteIdx(d), dl->PrimWriteIdx(c);
                }
        }

        ImVec2 polar(ImVec2 c, float r, float a) { return ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r); }

        // Raised letters around the sidewall: each glyph drawn at the origin, then its vertices turned into place.
        void drawSidewallText(ImDrawList *dl, ImVec2 c, float radius, float px, float angle, const char *s, ImU32 colour)
        {
            for (const char *p = s; *p; ++p)
            {
                const float w = fonts.head->CalcTextSizeA(px, FLT_MAX, 0, p, p + 1).x + px * 0.16f;
                const float mid = angle + w * 0.5f / radius;
                const int first = dl->VtxBuffer.Size;
                dl->AddText(fonts.head, px, ImVec2(0, 0), colour, p, p + 1);
                const float ca = std::cos(mid + kTau / 4), sa = std::sin(mid + kTau / 4);
                const ImVec2 at = polar(c, radius, mid);
                for (int i = first; i < dl->VtxBuffer.Size; ++i)
                {
                    ImVec2 &v = dl->VtxBuffer[i].pos;
                    const float x = v.x - w * 0.5f, y = v.y - px * 0.5f;
                    v = ImVec2(at.x + x * ca - y * sa, at.y + x * sa + y * ca);
                }
                angle += w / radius;
            }
        }

        void drawTyre(ImDrawList *dl, ImVec2 c, float R, float turn, float flicker)
        {
            const ImU32 rubber = IM_COL32(13, 10, 9, 255), side = IM_COL32(20, 16, 14, 255);
            // The tread's blocks stand out against the fire.
            const int blocks = 46;
            for (int i = 0; i < blocks; ++i)
            {
                const float a = turn + kTau * i / blocks, w = kTau / blocks * 0.36f;
                const ImVec2 q[4] = {polar(c, R * 0.985f, a - w), polar(c, R * 1.035f, a - w * 0.8f), polar(c, R * 1.035f, a + w * 0.8f),
                                     polar(c, R * 0.985f, a + w)};
                dl->AddConvexPolyFilled(q, 4, rubber);
            }
            dl->AddCircleFilled(c, R, rubber, 128);
            dl->AddCircleFilled(c, R * 0.95f, side, 128);
            // The fire's edge light, strongest towards the upper left where the page is.
            for (int part = 0; part < 24; ++part)
            {
                const float a0 = kTau * part / 24, a1 = kTau * (part + 1) / 24;
                const float lit = 0.5f + 0.5f * std::cos((a0 + a1) * 0.5f - 3.9f);
                dl->PathArcTo(c, R * 0.995f, a0, a1, 12);
                dl->PathStroke(rgba(0xff7a24, (0.10f + 0.60f * lit * lit) * flicker), 0, S(2));
                dl->PathArcTo(c, R * 0.70f, a0, a1, 12);
                dl->PathStroke(rgba(0xff8a3c, (0.05f + 0.22f * lit) * flicker), 0, S(1.5f));
            }
            dl->AddCircle(c, R * 0.90f, IM_COL32(52, 40, 33, 160), 128, S(1));
            dl->AddCircle(c, R * 0.75f, IM_COL32(52, 40, 33, 120), 128, S(1));
            drawSidewallText(dl, c, R * 0.825f, R * 0.092f, turn, "TWISTED ENGINE", IM_COL32(74, 56, 45, 255));
            drawSidewallText(dl, c, R * 0.825f, R * 0.092f, turn + kTau / 2, "TWISTED ENGINE", IM_COL32(74, 56, 45, 255));
            // The wheel: a dark rim, five openings the fire shines through, the hub and its nuts.
            dl->AddCircleFilled(c, R * 0.68f, IM_COL32(28, 21, 18, 255), 96);
            for (int i = 0; i < 5; ++i)
            {
                const float a = turn + kTau * i / 5, w0 = 0.30f, w1 = 0.44f;
                ImVec2 q[16];
                int n = 0;
                for (int k = 0; k <= 5; ++k)
                    q[n++] = polar(c, R * 0.60f, a - w1 + 2 * w1 * k / 5);
                for (int k = 0; k <= 3; ++k)
                    q[n++] = polar(c, R * 0.27f, a + w0 - 2 * w0 * k / 3);
                const float heat = 0.75f + 0.25f * std::sin(a * 2 + turn * 9);
                dl->AddConvexPolyFilled(q, n, IM_COL32(static_cast<int>(150 * heat * flicker), static_cast<int>(52 * heat * flicker), 14, 255));
                dl->AddPolyline(q, n, rgba(0xffa04a, 0.35f * flicker), ImDrawFlags_Closed, S(1.5f));
            }
            dl->AddCircleFilled(c, R * 0.19f, IM_COL32(18, 14, 12, 255), 48);
            dl->AddCircle(c, R * 0.19f, rgba(0xff8a3c, 0.25f * flicker), 48, S(1));
            for (int i = 0; i < 5; ++i)
                dl->AddCircleFilled(polar(c, R * 0.125f, turn + kTau * (i + 0.5f) / 5), R * 0.022f, IM_COL32(58, 44, 36, 255), 6);
        }
    }

    void drawBackground(double time, bool motion)
    {
        ImDrawList *dl = ImGui::GetBackgroundDrawList();
        const float W = static_cast<float>(win::width()), H = static_cast<float>(win::height());
        const double t = motion ? time : 0.0;
        const float f = static_cast<float>(t);
        const float flicker = 0.93f + 0.045f * std::sin(f * 2.1f) + 0.025f * std::sin(f * 5.3f + 1.0f);
        const float R = std::min(H * 0.43f, W * 0.30f);
        const ImVec2 c(W - R * 0.42f, H - R * 0.62f);
        drawFirelight(dl, W, H, ImVec2(c.x - R * 0.35f, c.y + R * 0.15f), R * 1.75f, flicker);
        drawTyre(dl, c, R, 0.35f - f * 0.045f, flicker);
        // Embers, rising past the tyre.
        for (int i = 0; i < 44; ++i)
        {
            const float seed = static_cast<float>(i), life = 7 + 8 * hash(seed + 0.3f);
            const float age = std::fmod(f / life + hash(seed + 7.1f), 1.0f);
            const float x = W * (0.36f + 0.66f * hash(seed + 3.7f)) + S(26) * std::sin(age * 7 + seed);
            const float y = H * 1.03f - H * (0.55f + 0.4f * hash(seed + 5.9f)) * age;
            const float glow = smoothstep(0, 0.12f, age) * (1 - smoothstep(0.45f, 1, age));
            const float r = S(1.0f + 1.5f * hash(seed + 1.9f));
            dl->AddCircleFilled(ImVec2(x, y), r * 3, rgba(0xff6a1c, 0.10f * glow), 10);
            dl->AddCircleFilled(ImVec2(x, y), r, rgba(0xffb060, 0.85f * glow), 8);
        }
    }

    void releaseBackground() {}

    // ---- the menu rail ----

    void drawRailPanel(float height)
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float w = S(railWidth);
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, height), IM_COL32(11, 8, 7, 244));
        dl->AddRectFilledMultiColor(ImVec2(w - S(1), 0), ImVec2(w, height), rgba(0xe0b48c, 0.06f), rgba(0xe0b48c, 0.06f),
                                    rgba(0xff7a24, 0.55f), rgba(0xff7a24, 0.55f));
    }

    bool railItem(const char *label, bool selected, ImVec2 size)
    {
        const char *visibleEnd = ImGui::FindRenderedTextEnd(label);
        const bool pressed = ImGui::InvisibleButton(label, size);
        const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        if (selected || hovered || focused)
        {
            const float k = selected ? 0.30f : 0.13f;
            dl->AddRectFilledMultiColor(a, b, rgba(0xff6a1c, k), rgba(0xff6a1c, 0), rgba(0xff6a1c, 0), rgba(0xff6a1c, k));
        }
        if (selected)
            dl->AddRectFilled(a, ImVec2(a.x + S(4), b.y), rgba(color::cross));
        const float px = S(21);
        dl->AddText(fonts.text, px, ImVec2(a.x + S(28), a.y + (size.y - px) / 2 - S(2)), rgba(selected || hovered || focused ? color::ink : color::inkDim),
                    label, visibleEnd);
        return pressed;
    }

    // ---- text ----

    void text(const char *s, float size, unsigned rgb, float alpha)
    {
        ImGui::PushFont(fonts.text, S(size));
        ImGui::PushStyleColor(ImGuiCol_Text, vec(rgb, alpha));
        ImGui::TextUnformatted(s);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    void textWrapped(const char *s, float size, unsigned rgb, float alpha)
    {
        ImGui::PushFont(fonts.text, S(size));
        ImGui::PushStyleColor(ImGuiCol_Text, vec(rgb, alpha));
        ImGui::TextWrapped("%s", s);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }

    ImVec2 measure(const char *s, float size, float spacing, bool head)
    {
        ImFont *font = head ? fonts.head : fonts.text;
        const ImVec2 base = font->CalcTextSizeA(S(size), FLT_MAX, 0.0f, s);
        if (spacing <= 0)
            return base;
        int glyphs = 0;
        for (const char *p = s; *p;)
        {
            unsigned c;
            p += ImTextCharFromUtf8(&c, p, nullptr);
            ++glyphs;
        }
        return ImVec2(base.x + S(spacing) * std::max(0, glyphs - 1), base.y);
    }

    namespace
    {
        void drawSpaced(ImDrawList *dl, ImVec2 pos, const char *s, float px, ImU32 colour, float spacing)
        {
            if (spacing <= 0)
            {
                dl->AddText(fonts.head, px, pos, colour, s);
                return;
            }
            float x = pos.x;
            for (const char *p = s; *p;)
            {
                const char *start = p;
                unsigned c;
                p += ImTextCharFromUtf8(&c, p, nullptr);
                dl->AddText(fonts.head, px, ImVec2(x, pos.y), colour, start, p);
                x += fonts.head->CalcTextSizeA(px, FLT_MAX, 0.0f, start, p).x + S(spacing);
            }
        }
    }

    void glowText(ImVec2 pos, const char *s, float size, unsigned rgb, float spacing, bool bold, float glow)
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float px = S(size);
        if (glow > 0)
        {
            // Firelight: rings of faint copies.
            for (int ring = 1; ring <= 3; ++ring)
            {
                const float r = S(1.6f * ring);
                const ImU32 c = IM_COL32(255, 110, 30, static_cast<int>(255 * glow * 0.10f / ring));
                for (int k = 0; k < 8; ++k)
                {
                    const float a = k * 3.14159265f / 4;
                    drawSpaced(dl, ImVec2(pos.x + std::cos(a) * r, pos.y + std::sin(a) * r), s, px, c, spacing);
                }
            }
        }
        const ImU32 c = rgba(rgb);
        drawSpaced(dl, pos, s, px, c, spacing);
        if (bold)
        {
            drawSpaced(dl, ImVec2(pos.x + S(0.55f), pos.y), s, px, c, spacing);
            drawSpaced(dl, ImVec2(pos.x + S(0.3f), pos.y + S(0.3f)), s, px, c, spacing);
        }
    }

    // ---- widgets ----

    namespace
    {
        void glowRect(ImDrawList *dl, ImVec2 a, ImVec2 b, float rounding, unsigned rgb, float strength)
        {
            for (int g = 1; g <= 4; ++g)
            {
                const float pad = S(2.5f * g);
                dl->AddRectFilled(ImVec2(a.x - pad, a.y - pad), ImVec2(b.x + pad, b.y + pad), rgba(rgb, strength * 0.07f / g),
                                  rounding + pad);
            }
        }
    }

    bool button(const char *label, ImVec2 size, Kind kind, bool enabled, float textSize)
    {
        const char *visibleEnd = ImGui::FindRenderedTextEnd(label);
        const float px = S(textSize);
        const ImVec2 textSz = fonts.text->CalcTextSizeA(px, FLT_MAX, 0.0f, label, visibleEnd);
        if (size.x <= 0)
            size.x = textSz.x + S(kind == Kind::Quiet ? 4 : 44);
        if (size.y <= 0)
            size.y = textSz.y + S(kind == Kind::Quiet ? 4 : 22);
        if (!enabled)
            ImGui::BeginDisabled();
        const bool pressed = ImGui::InvisibleButton(label, size);
        const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive(), focused = ImGui::IsItemFocused();
        if (!enabled)
            ImGui::EndDisabled();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float r = S(3);
        const float fade = enabled ? 1.0f : 0.4f;
        const ImVec2 tp(a.x + (size.x - textSz.x) / 2, a.y + (size.y - textSz.y) / 2 - S(1));
        switch (kind)
        {
        case Kind::Primary:
        {
            if (enabled)
                glowRect(dl, a, b, r, color::cross, hovered || focused ? 1.6f : 0.8f);
            const int v0 = dl->VtxBuffer.Size;
            dl->AddRectFilled(a, b, IM_COL32_WHITE, r);
            const int v1 = dl->VtxBuffer.Size;
            const float lift = active ? 0.85f : hovered ? 1.0f : 0.92f;
            auto tone = [&](unsigned rgb)
            {
                return IM_COL32(static_cast<int>(((rgb >> 16) & 255) * lift), static_cast<int>(((rgb >> 8) & 255) * lift),
                                static_cast<int>((rgb & 255) * lift), static_cast<int>(255 * fade));
            };
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, v1, a, b, tone(color::cross), tone(color::accent));
            dl->AddRect(a, b, rgba(0xffe0b8, 0.55f * fade), r, 0, S(1.2f));
            dl->AddText(fonts.text, px, tp, rgba(0x140803, fade), label, visibleEnd);
            dl->AddText(fonts.text, px, ImVec2(tp.x + S(0.5f), tp.y), rgba(0x140803, fade), label, visibleEnd);
            break;
        }
        case Kind::Normal:
        case Kind::Danger:
        {
            const unsigned edge = kind == Kind::Danger ? color::circle : 0xe0b48c;
            if (enabled && (hovered || focused))
                glowRect(dl, a, b, r, kind == Kind::Danger ? color::circle : color::cross, 0.7f);
            dl->AddRectFilled(a, b, IM_COL32(72, 50, 38, static_cast<int>((active ? 1.0f : hovered ? 0.9f : 0.7f) * 255 * fade)), r);
            dl->AddRect(a, b, rgba(edge, (hovered || focused ? 0.55f : 0.25f) * fade), r, 0, S(1));
            dl->AddText(fonts.text, px, tp, rgba(kind == Kind::Danger ? color::circle : color::ink, fade), label, visibleEnd);
            break;
        }
        case Kind::Quiet:
        {
            const unsigned c = hovered || focused ? color::ink : color::link;
            dl->AddText(fonts.text, px, tp, rgba(c, fade), label, visibleEnd);
            if (hovered)
                dl->AddLine(ImVec2(tp.x, tp.y + textSz.y), ImVec2(tp.x + textSz.x, tp.y + textSz.y), rgba(c, 0.8f), S(1));
            break;
        }
        }
        if (pressed && enabled)
            return true;
        return false;
    }

    bool pill(const char *label, bool selected, float textSize, bool enabled)
    {
        const char *visibleEnd = ImGui::FindRenderedTextEnd(label);
        const float px = S(textSize);
        const ImVec2 textSz = fonts.text->CalcTextSizeA(px, FLT_MAX, 0.0f, label, visibleEnd);
        const ImVec2 size(textSz.x + S(30), textSz.y + S(14));
        if (!enabled)
            ImGui::BeginDisabled();
        const bool pressed = ImGui::InvisibleButton(label, size);
        const bool hovered = ImGui::IsItemHovered(), focused = ImGui::IsItemFocused();
        if (!enabled)
            ImGui::EndDisabled();
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float r = S(3);
        const float fade = enabled ? 1.0f : 0.4f;
        if (selected)
        {
            glowRect(dl, a, b, r, color::accent, 0.6f);
            dl->AddRectFilled(a, b, rgba(color::accent, 0.2f * fade), r);
            dl->AddRect(a, b, rgba(color::accent, 0.65f * fade), r, 0, S(1));
        }
        else if (hovered || focused)
            dl->AddRectFilled(a, b, IM_COL32(72, 50, 38, static_cast<int>(0.45f * 255)), r);
        const ImVec2 tp(a.x + (size.x - textSz.x) / 2, a.y + (size.y - textSz.y) / 2 - S(1));
        dl->AddText(fonts.text, px, tp, rgba(selected || hovered ? color::ink : color::inkDim, fade), label, visibleEnd);
        return pressed && enabled;
    }

    void progressBar(float fraction, ImVec2 size, double time)
    {
        ImGui::Dummy(size);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        const float r = size.y / 2;
        dl->AddRectFilled(a, b, IM_COL32(72, 50, 38, 90), r);
        dl->AddRect(a, b, IM_COL32(230, 190, 150, 46), r, 0, S(1));
        fraction = std::clamp(fraction, 0.0f, 1.0f);
        if (fraction > 0.0f)
        {
            const ImVec2 fb(a.x + std::max(size.y, size.x * fraction), b.y);
            glowRect(dl, a, fb, r, color::cross, 0.9f);
            const int v0 = dl->VtxBuffer.Size;
            dl->AddRectFilled(a, fb, IM_COL32_WHITE, r);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0, dl->VtxBuffer.Size, a, ImVec2(a.x + size.x, a.y),
                                                          rgba(color::cross), rgba(color::accent));
            // A soft light sweeping along the filled part while it works.
            if (fraction < 1.0f)
            {
                const float w = fb.x - a.x;
                const float x = a.x + std::fmod(static_cast<float>(time) * S(160), w + S(80)) - S(40);
                dl->PushClipRect(a, fb, true);
                dl->AddRectFilledMultiColor(ImVec2(x - S(40), a.y), ImVec2(x, b.y), IM_COL32(255, 255, 255, 0),
                                            IM_COL32(255, 255, 255, 60), IM_COL32(255, 255, 255, 60), IM_COL32(255, 255, 255, 0));
                dl->AddRectFilledMultiColor(ImVec2(x, a.y), ImVec2(x + S(40), b.y), IM_COL32(255, 255, 255, 60),
                                            IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 60));
                dl->PopClipRect();
            }
        }
    }

    namespace
    {
        ImVec2 g_cardStart;
        float g_cardWidth = 0, g_cardPad = 0;
    }

    void beginCard(float width, float padding)
    {
        g_cardStart = ImGui::GetCursorScreenPos();
        g_cardWidth = width;
        g_cardPad = S(padding);
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(ImVec2(g_cardStart.x + g_cardPad, g_cardStart.y + g_cardPad));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(g_cardStart.x + width - g_cardPad - ImGui::GetWindowPos().x);
    }

    void endCard()
    {
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        const float bottom = ImGui::GetItemRectMax().y + g_cardPad;
        ImDrawList *dl = ImGui::GetWindowDrawList();
        dl->ChannelsSetCurrent(0);
        const ImVec2 a = g_cardStart, b(g_cardStart.x + g_cardWidth, bottom);
        // A scorched plate: shadow, body, a faint highlight along the top, a thin edge.
        dl->AddRectFilled(ImVec2(a.x, a.y + S(6)), ImVec2(b.x, b.y + S(10)), IM_COL32(0, 0, 0, 70), S(5));
        dl->AddRectFilled(a, b, IM_COL32(17, 13, 11, 236), S(4));
        // The highlight follows the card's rounded top: a rounded rectangle whose vertices fade out downwards.
        const int first = dl->VtxBuffer.Size;
        const float fade = S(40);
        dl->AddRectFilled(a, ImVec2(b.x, a.y + fade), IM_COL32(72, 50, 38, 60), S(4), ImDrawFlags_RoundCornersTop);
        for (int i = first; i < dl->VtxBuffer.Size; ++i)
        {
            ImDrawVert &v = dl->VtxBuffer[i];
            const float left = std::clamp(1.0f - (v.pos.y - a.y) / fade, 0.0f, 1.0f);
            v.col = (v.col & ~IM_COL32_A_MASK) | static_cast<ImU32>(static_cast<float>(v.col >> IM_COL32_A_SHIFT) * left) << IM_COL32_A_SHIFT;
        }
        dl->AddRect(a, b, IM_COL32(230, 190, 150, 46), S(4), 0, S(1));
        dl->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
        ImGui::Dummy(ImVec2(g_cardWidth, 0));
    }

    void statusDot(ImVec2 c, int state, double time)
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float r = S(9);
        switch (state)
        {
        case 0: // pending
            dl->AddCircle(c, r * 0.7f, rgba(color::inkFaint, 0.8f), 0, S(1.5f));
            break;
        case 1: // running
        {
            const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(time * 4.0));
            dl->AddCircleFilled(c, r * (1.2f + 0.5f * pulse), rgba(color::cross, 0.15f));
            dl->AddCircleFilled(c, r * 0.75f, rgba(color::cross));
            break;
        }
        case 2: // done
        case 3: // done earlier
        {
            const unsigned g = color::good;
            dl->AddCircleFilled(c, r, rgba(g, state == 2 ? 0.22f : 0.12f));
            dl->AddCircle(c, r, rgba(g, state == 2 ? 0.9f : 0.5f), 0, S(1.5f));
            const ImVec2 pts[3] = {ImVec2(c.x - r * 0.45f, c.y + r * 0.02f), ImVec2(c.x - r * 0.1f, c.y + r * 0.38f),
                                   ImVec2(c.x + r * 0.5f, c.y - r * 0.38f)};
            dl->AddPolyline(pts, 3, rgba(g, state == 2 ? 1.0f : 0.6f), 0, S(2));
            break;
        }
        default: // failed
            dl->AddCircleFilled(c, r, rgba(color::early, 0.22f));
            dl->AddCircle(c, r, rgba(color::early), 0, S(1.5f));
            dl->AddLine(ImVec2(c.x - r * 0.4f, c.y - r * 0.4f), ImVec2(c.x + r * 0.4f, c.y + r * 0.4f), rgba(color::early), S(2));
            dl->AddLine(ImVec2(c.x + r * 0.4f, c.y - r * 0.4f), ImVec2(c.x - r * 0.4f, c.y + r * 0.4f), rgba(color::early), S(2));
            break;
        }
    }

    void spinner(ImVec2 c, float radius, double time)
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        const float a0 = static_cast<float>(time * 5.0);
        dl->PathArcTo(c, S(radius), a0, a0 + 4.2f, 32);
        dl->PathStroke(rgba(color::cross), 0, S(3));
    }
}
