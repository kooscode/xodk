// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Lamps, status blocks, radio buttons, choices, box buttons, progress bars and warning signs (ui.hpp).

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <cmath>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

constexpr float LAMP_RADIUS = 6;
constexpr float RADIO_RADIUS = 6;

// A lit plate: the accent shaded down, a shine on its upper half and a pulsing glow around it.
void DrawLitPlate(const Rect &rect, float radius, float glowSpread)
{
    const Theme &theme = GetTheme();
    float pulse = 0.7f + 0.3f * std::sin(GetTime() * 3.2f);
    DrawGlow(rect, radius, FadeColour(theme.accent, 0.28f * pulse), glowSpread);
    FillRounded(rect, radius, theme.accentLight, theme.accentDark);
    FillRounded(Rect{rect.x + 2, rect.y + 2, rect.w - 4, rect.h / 2 - 2}, radius - 1, MakeColour(0xFFFFFF, 0.28f), MakeColour(0xFFFFFF, 0.06f));
}

}  // namespace

// --- Lamps and status

void DrawLamp(float x, float y, Lamp lamp)
{
    const Theme &theme = GetTheme();
    if (lamp == Lamp::OFF) {
        FillCircle(x, y, LAMP_RADIUS + 1, MixColours(theme.metal, MakeColour(0x000000), 0.55f));
        FillCircle(x, y, LAMP_RADIUS, MixColours(theme.metal, MakeColour(0x000000), 0.85f));
        FillCircle(x - 1.5f, y - 2, 2.2f, MakeColour(0xFFFFFF, 0.10f));
        return;
    }
    Colour colour = lamp == Lamp::ON ? theme.accent : lamp == Lamp::FAILED ? theme.error : theme.warning;
    Colour rim = lamp == Lamp::ON ? theme.accentDark : MixColours(colour, MakeColour(0x000000), 0.5f);
    Colour centre = MixColours(colour, MakeColour(0xFFFFFF), 0.45f);
    float strength = lamp == Lamp::WAITING ? 0.65f + 0.35f * std::sin(GetTime() * 3) : 1.0f;
    for (int ring = 4; ring >= 1; ring--)
        FillCircle(x, y, LAMP_RADIUS + 3.0f * static_cast<float>(ring), FadeColour(colour, 0.07f * strength * theme.glow), Blend::ADD);
    FillCircle(x, y, LAMP_RADIUS + 1, FadeColour(rim, strength));
    FillCircle(x, y, LAMP_RADIUS, FadeColour(colour, strength));
    FillCircle(x, y - 1, LAMP_RADIUS - 2, FadeColour(centre, 0.8f * strength));
    FillCircle(x - 1.5f, y - 2.5f, 2.0f, MakeColour(0xFFFFFF, 0.75f * strength));
}

Colour GetLampTextColour(Lamp lamp)
{
    const Theme &theme = GetTheme();
    switch (lamp) {
    case Lamp::ON:
        return theme.accentLight;
    case Lamp::WAITING:
        return theme.warning;
    case Lamp::FAILED:
        return theme.error;
    case Lamp::OFF:
        break;
    }
    return theme.dimText;
}

float DrawStatus(float x, float y, float width, const std::string &name, Lamp lamp, const std::vector<StatusLine> &lines)
{
    const Theme &theme = GetTheme();
    DrawLamp(x + 6, y + 8, lamp);
    DrawShadowedText(x + 20, y + 4, name, lamp == Lamp::OFF ? theme.dimText : theme.text);
    // A line too long for the room breaks after its label ("IP: ").
    float room = width - 22;
    float lineHeight = GetTextHeight() + 4;
    float lineY = y + 18;
    for (const StatusLine &line : lines) {
        size_t label = line.text.find(": ");
        if (MeasureText(line.text) > room && label != std::string::npos) {
            DrawText(x + 20, lineY, line.text.substr(0, label + 1), line.colour);
            lineY += lineHeight;
            DrawText(x + 20, lineY, ShortenToWidth(line.text.substr(label + 2), room), line.colour);
        } else {
            DrawText(x + 20, lineY, ShortenToWidth(line.text, room), line.colour);
        }
        lineY += lineHeight;
    }
    return lineY + 6;
}

// --- Choices

float DrawRadio(float x, float y, const std::string &label, bool on, bool highlighted, bool usable, bool accentWhenOn)
{
    const Theme &theme = GetTheme();
    float centreX = x + RADIO_RADIUS;
    float centreY = y + GetTextHeight() / 2;
    Colour hole = MixColours(theme.plateBottom, MakeColour(0x000000), 0.3f);
    hole.a = 1;
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
        FillCircle(centreX, centreY, RADIO_RADIUS + 6, FadeColour(theme.accent, 0.25f * pulse * theme.glow), Blend::ADD);
        FillCircle(centreX, centreY, RADIO_RADIUS + 3, FadeColour(theme.accentPale, pulse));
        FillCircle(centreX, centreY, RADIO_RADIUS + 1.5f, hole);
    }
    Colour rim = usable ? (on && accentWhenOn ? theme.accent : theme.metal) : FadeColour(theme.metal, 0.4f);
    FillCircle(centreX, centreY, RADIO_RADIUS, rim);
    FillCircle(centreX, centreY, RADIO_RADIUS - 1.5f, hole);
    if (on)
        FillCircle(centreX, centreY, RADIO_RADIUS - 3, usable && accentWhenOn ? theme.accentLight : theme.metal);
    Colour labelColour = !usable ? FadeColour(theme.dimText, 0.5f) : on && accentWhenOn ? theme.accentPale : on ? theme.text : theme.dimText;
    DrawText(x + 2 * RADIO_RADIUS + 5, y, label, labelColour);
    return x + 2 * RADIO_RADIUS + 5 + MeasureText(label) + 14;
}

float DrawChoices(float x, float y, const std::vector<std::string> &labels, int chosen, int highlighted)
{
    const Theme &theme = GetTheme();
    float pillHeight = GetTextHeight() + 10;
    for (int index = 0; index < static_cast<int>(labels.size()); index++) {
        const std::string &label = labels[static_cast<size_t>(index)];
        Rect pill{x, y + 3, MeasureText(label) + 20, pillHeight};
        if (index == highlighted) {
            float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
            Rect ring{pill.x - 3, pill.y - 3, pill.w + 6, pill.h + 6};
            DrawGlow(ring, pill.h / 2 + 3, FadeColour(theme.accent, 0.3f * pulse), 8);
            StrokeRounded(ring, pill.h / 2 + 3, 2, FadeColour(theme.accentPale, pulse));
        }
        float textY = pill.y + (pill.h - GetTextHeight()) / 2;
        if (index == chosen) {
            FillRounded(pill, pill.h / 2, theme.accentLight, theme.accentDark);
            DrawText(pill.x + 10, textY, label, theme.textOnAccent);
        } else {
            FillRounded(pill, pill.h / 2, theme.track, theme.plateTop);
            StrokeRounded(pill, pill.h / 2, 1, FadeColour(theme.metal, 0.8f));
            DrawText(pill.x + 10, textY, label, theme.dimText);
        }
        x += pill.w + 12;
    }
    return x;
}

// --- Buttons and bars

void DrawBoxButton(const Rect &button, const std::string &label, bool lit, const BoxButtonOptions &options)
{
    const Theme &theme = GetTheme();
    // The label as large as asked, smaller where the button is too narrow for it, shortened past scale 1.
    // A menu button (shine) leaves room for its chevron on both sides, so a label is the same size lit or not.
    float room = button.w - 16 - (options.shine ? 36 : 0);
    float wanted = options.textScale > 0 ? options.textScale : 2.0f;
    float labelWidth = MeasureText(label);
    float scale = labelWidth > 0 ? std::clamp(room / labelWidth, 1.0f, wanted) : wanted;
    if (options.textScale <= 0 && scale < wanted)
        scale = 1;
    std::string shown = MeasureText(label, scale) <= room + 0.01f ? label : ShortenToWidth(label, room, scale);
    float labelX = button.x + (button.w - MeasureText(shown, scale)) / 2;
    float labelY = button.y + (button.h - GetTextHeight(scale)) / 2;
    float radius = theme.buttonRadius + 2;
    if (!lit) {
        FillRounded(button, radius, theme.plateTop, theme.plateBottom);
        StrokeRounded(button, radius, 2, FadeColour(theme.accent, 0.7f));
        DrawGlowingText(labelX, labelY, shown, theme.accentLight, FadeColour(theme.accent, 0.15f), scale);
        return;
    }
    DrawLitPlate(button, radius, options.shine ? 16 : 12);
    if (options.shine) {
        // A shine sweeping across, and a chevron before the label.
        labelX += 14;
        float sweep = std::fmod(GetTime() * 0.6f, 1.6f) * button.w;
        {
            ClipScope clip(button);
            FillAcross(Rect{button.x + sweep - 60, button.y, 60, button.h}, MakeColour(0xFFFFFF, 0), MakeColour(0xFFFFFF, 0.35f), Blend::ADD);
            FillAcross(Rect{button.x + sweep, button.y, 60, button.h}, MakeColour(0xFFFFFF, 0.35f), MakeColour(0xFFFFFF, 0), Blend::ADD);
        }
        float size = GetTextHeight(scale);
        FillPolygon({{labelX - 30, labelY + 1}, {labelX - 12, labelY + size / 2}, {labelX - 30, labelY + size - 1}}, theme.accentDeep, theme.accentDeep);
    }
    DrawText(labelX, labelY, shown, theme.textOnAccent, scale);
}

void DrawProgressBar(const Rect &bar, float fraction, bool warning)
{
    const Theme &theme = GetTheme();
    float radius = bar.h / 2;
    FillRounded(bar, radius, theme.plateTop, theme.plateBottom);
    StrokeRounded(bar, radius, 1, FadeColour(theme.accent, 0.5f));
    float filled = bar.w * std::clamp(fraction, 0.0f, 1.0f);
    if (filled >= bar.h) {
        Colour top = warning ? theme.warning : theme.accentLight;
        Colour bottom = warning ? MixColours(theme.warning, MakeColour(0x000000), 0.35f) : theme.accentDark;
        FillRounded(Rect{bar.x, bar.y, filled, bar.h}, radius, top, bottom);
    }
}

float MeasureBadge(const std::string &text)
{
    return MeasureText(text) + 12;
}

float DrawBadge(float x, float y, const std::string &text, Colour colour)
{
    float height = GetTextHeight() + 6;
    float width = MeasureBadge(text);
    Rect plate{x, y, width, height};
    FillRounded(plate, height / 2, FadeColour(colour, 0.22f), FadeColour(colour, 0.12f));
    StrokeRounded(plate, height / 2, 1, FadeColour(colour, 0.8f));
    DrawText(x + 6, y + 3, text, colour);
    return width;
}

float DrawCheckBox(float x, float y, const std::string &label, bool checked, bool highlighted, bool usable, std::optional<Colour> labelColour)
{
    const Theme &theme = GetTheme();
    float size = 12;
    Rect box{x, y + (GetTextHeight() - size) / 2, size, size};
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
        Rect ring{box.x - 3, box.y - 3, box.w + 6, box.h + 6};
        DrawGlow(ring, 4, FadeColour(theme.accent, 0.3f * pulse), 6);
        StrokeRounded(ring, 4, 2, FadeColour(theme.accentPale, pulse));
    }
    Colour edge = usable ? (checked ? theme.accent : theme.metal) : FadeColour(theme.metal, 0.4f);
    FillRounded(box, 3, theme.plateTop, theme.plateBottom);
    StrokeRounded(box, 3, 1.5f, edge);
    if (checked) {
        // A tick: two strokes from the box's lower left.
        Colour tick = usable ? theme.accentLight : theme.metal;
        FillPolygon({{box.x + 2.5f, box.y + 6}, {box.x + 4.5f, box.y + 4.5f}, {box.x + 5.5f, box.y + 7.5f}, {box.x + 4.5f, box.y + 9.5f}}, tick, tick);
        FillPolygon({{box.x + 4.5f, box.y + 9.5f}, {box.x + 5.5f, box.y + 7.5f}, {box.x + 9.5f, box.y + 2}, {box.x + 10.5f, box.y + 3.5f}}, tick, tick);
    }
    Colour colour = labelColour ? *labelColour : !usable ? FadeColour(theme.dimText, 0.5f) : checked ? theme.accentPale : theme.text;
    DrawText(x + size + 6, y, label, colour);
    return x + size + 6 + MeasureText(label) + 14;
}

void DrawCentredText(float centreX, float y, const std::string &text, Colour colour, float scale)
{
    DrawText(centreX - MeasureText(text, scale) / 2, y, text, colour, scale);
}

void DrawWarningSign(float x, float y, float width, Colour colour)
{
    float height = width * 0.88f;
    float centre = x + width / 2;
    FillPolygon({{centre, y}, {x + width, y + height}, {x, y + height}}, colour, FadeColour(colour, 0.8f));
    float scale = width / 14.0f;
    DrawText(centre - 4 * scale, y + height * 0.35f, "!", MakeColour(0x1A0505), scale);
}

}  // namespace xodk::ui
