// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Lamps, status blocks, radio buttons, choices, box buttons, progress bars and warning signs (ui.hpp).

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"
#include "ui/theme_private.h"

#include <algorithm>
#include <cmath>

namespace xodk::ui {

namespace canvas = graphics::canvas;

namespace {

// A lamp's and a radio button's size across (GetLampSize, GetRadioMarkSize), a check box's side (GetCheckBoxMarkSize)
// and the room a badge has over its text's height (GetBadgeHeight). A lamp's face is a unit inside its rim.
constexpr float LAMP_SIZE = 14;
constexpr float LAMP_RADIUS = LAMP_SIZE / 2 - 1;
constexpr float RADIO_SIZE = 12;
constexpr float RADIO_RADIUS = RADIO_SIZE / 2;
constexpr float CHECK_BOX_SIZE = 12;
constexpr float BADGE_HEIGHT_OVER_TEXT = 6;
// A switch's pill (DrawSwitch).
constexpr float SWITCH_WIDTH = 26;
constexpr float SWITCH_HEIGHT = 12;

// A lit plate: the accent shaded down, a shine on its upper half and a pulsing glow around it; with the theme's
// flatShading the accent alone and the glow.
void DrawLitPlate(const Rect &rect, float radius, float glowSpread)
{
    const Theme &theme = GetTheme();
    float pulse = 0.7f + 0.3f * std::sin(GetTime() * 3.2f);
    DrawGlow(rect, radius, FadeColour(theme.accent, 0.28f * pulse), glowSpread);
    LitShades lit = GetLitShades();
    FillRounded(rect, radius, lit.top, lit.bottom);
    if (theme.flatShading)
        return;
    FillRounded(Rect{rect.x + 2, rect.y + 2, rect.w - 4, rect.h / 2 - 2}, radius - 1, MakeColour(0xFFFFFF, 0.28f), MakeColour(0xFFFFFF, 0.06f));
}

// The colour a lit lamp shines in: the theme's onLampFill (the accent unless set) when on, the error colour when
// failed, the warning colour while waiting.
Colour LitLampColour(Lamp lamp)
{
    const Theme &theme = GetTheme();
    if (lamp == Lamp::ON)
        return theme.onLampFill.a > 0 ? theme.onLampFill : theme.accent;
    return lamp == Lamp::FAILED ? theme.error : theme.warning;
}

// A lamp without its rim, centre and highlight: a ring, in the metal when off; lit, the ring in the theme's litLampRing
// (the text colour unless set: an off-white beside any lamp colour) around a disc in the lamp's colour (a waiting one pulsing), with the halo the
// theme's glow gives it. The ring is the same one in every state, so a lamp keeps its size as it lights.
void DrawFlatLamp(float x, float y, Lamp lamp)
{
    constexpr float RING_WIDTH = 1.5f;
    const Theme &theme = GetTheme();
    float outer = LAMP_RADIUS + 1;
    if (lamp == Lamp::OFF) {
        StrokeCircle(x, y, outer - RING_WIDTH / 2, RING_WIDTH, theme.metal);
        return;
    }
    Colour colour = LitLampColour(lamp);
    float strength = lamp == Lamp::WAITING ? 0.65f + 0.35f * std::sin(GetTime() * 3) : 1.0f;
    for (int ring = 4; ring >= 1 && theme.glow > 0; ring--)
        FillCircle(x, y, LAMP_RADIUS + 3.0f * static_cast<float>(ring), FadeColour(colour, 0.07f * strength * theme.glow), Blend::ADD);
    FillCircle(x, y, outer - RING_WIDTH, FadeColour(colour, strength));
    StrokeCircle(x, y, outer - RING_WIDTH / 2, RING_WIDTH, theme.litLampRing.a > 0 ? theme.litLampRing : theme.text);
}

}  // namespace

// --- Lamps and status

void DrawLamp(float x, float y, Lamp lamp)
{
    const Theme &theme = GetTheme();
    if (theme.flatShading) {
        DrawFlatLamp(x, y, lamp);
        return;
    }
    if (lamp == Lamp::OFF) {
        FillCircle(x, y, LAMP_RADIUS + 1, MixColours(theme.metal, MakeColour(0x000000), 0.55f));
        FillCircle(x, y, LAMP_RADIUS, MixColours(theme.metal, MakeColour(0x000000), 0.85f));
        FillCircle(x - 1.5f, y - 2, 2.2f, MakeColour(0xFFFFFF, 0.10f));
        return;
    }
    // The rim is the lamp's colour darkened; a lamp on in the accent takes the theme's own dark accent.
    Colour colour = LitLampColour(lamp);
    bool accentRim = lamp == Lamp::ON && theme.onLampFill.a <= 0;
    Colour rim = accentRim ? theme.accentDark : MixColours(colour, MakeColour(0x000000), 0.5f);
    Colour centre = MixColours(colour, MakeColour(0xFFFFFF), 0.45f);
    float strength = lamp == Lamp::WAITING ? 0.65f + 0.35f * std::sin(GetTime() * 3) : 1.0f;
    for (int ring = 4; ring >= 1; ring--)
        FillCircle(x, y, LAMP_RADIUS + 3.0f * static_cast<float>(ring), FadeColour(colour, 0.07f * strength * theme.glow), Blend::ADD);
    FillCircle(x, y, LAMP_RADIUS + 1, FadeColour(rim, strength));
    FillCircle(x, y, LAMP_RADIUS, FadeColour(colour, strength));
    FillCircle(x, y - 1, LAMP_RADIUS - 2, FadeColour(centre, 0.8f * strength));
    FillCircle(x - 1.5f, y - 2.5f, 2.0f, MakeColour(0xFFFFFF, 0.75f * strength));
}

float GetLampSize()
{
    return LAMP_SIZE;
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

float DrawStatus(float x, float y, float width, std::string_view name, Lamp lamp, std::span<const StatusLine> lines)
{
    // Where the name's line starts under y; the space between it and the first line, between two lines and under the
    // last one, unless the theme's statusLineGap and statusBlockGap set them.
    constexpr float NAME_OFFSET = 4;
    const Theme &theme = GetTheme();
    const float linesGap = theme.statusLineGap > 0 ? theme.statusLineGap : 6;
    const float lineGap = theme.statusLineGap > 0 ? theme.statusLineGap : 4;
    const float blockGap = theme.statusBlockGap > 0 ? theme.statusBlockGap : 6;
    // The lamp is centred on the name's line and the lines start under it, in any font.
    float textHeight = GetTextHeight();
    DrawLamp(x + 6, y + NAME_OFFSET + textHeight / 2, lamp);
    DrawProminentText(x + 20, y + NAME_OFFSET, name, lamp == Lamp::OFF ? theme.dimText : theme.text);
    // A line too long for the room breaks after its label ("IP: ").
    float room = width - 22;
    float lineHeight = textHeight + lineGap;
    float lineY = y + NAME_OFFSET + textHeight + linesGap;
    // The pieces of a line, kept between frames so a steady status panel allocates nothing.
    static std::string piece;
    static std::string shortened;
    for (const StatusLine &line : lines) {
        size_t label = line.text.find(": ");
        if (MeasureText(line.text) > room && label != std::string::npos) {
            piece.assign(line.text, 0, label + 1);
            DrawText(x + 20, lineY, piece, line.colour);
            lineY += lineHeight;
            piece.assign(line.text, label + 2);
            DrawText(x + 20, lineY, ShortenInto(piece, room, 1, shortened), line.colour);
        } else {
            DrawText(x + 20, lineY, ShortenInto(line.text, room, 1, shortened), line.colour);
        }
        lineY += lineHeight;
    }
    return lineY + blockGap;
}

float DrawStatus(float x, float y, float width, std::string_view name, Lamp lamp, std::initializer_list<StatusLine> lines)
{
    return DrawStatus(x, y, width, name, lamp, std::span<const StatusLine>(lines.begin(), lines.size()));
}

// --- Choices

float DrawRadio(float x, float y, std::string_view label, bool on, bool highlighted, bool usable, bool accentWhenOn)
{
    const Theme &theme = GetTheme();
    float centreX = x + RADIO_RADIUS;
    float centreY = y + GetTextHeight() / 2;
    // The hole is the plate's bottom, darkened; with flatShading the plate's one colour, and the dot the rim's.
    Colour hole = theme.flatShading ? theme.plateTop : MixColours(theme.plateBottom, MakeColour(0x000000), 0.3f);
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
        FillCircle(centreX, centreY, RADIO_RADIUS - 3, usable && accentWhenOn ? ShadeTo(theme.accent, theme.accentLight) : theme.metal);
    Colour labelColour = !usable ? FadeColour(theme.dimText, 0.5f) : on && accentWhenOn ? theme.accentPale : on ? theme.text : theme.dimText;
    DrawText(x + 2 * RADIO_RADIUS + 5, y, label, labelColour);
    return x + 2 * RADIO_RADIUS + 5 + MeasureText(label) + 14;
}

float GetRadioMarkSize()
{
    return RADIO_SIZE;
}

namespace {

// The room the highlighted pill's ring takes around a pill, the space left and right of a label inside its pill, the
// height a pill has over its label's and the space between two pills, unless DrawChoices' options say otherwise.
constexpr float CHOICE_RING_ROOM = 3;
constexpr float CHOICE_LABEL_INSET = 10;
constexpr float CHOICE_HEIGHT_OVER_TEXT = 10;
constexpr float CHOICE_GAP = 12;

// A pill's height with options, in the font the labels are drawn in (the theme's while a RoleFontScope holds it).
float ChoiceHeight(const ChoicesOptions &options)
{
    return options.height > 0 ? options.height : GetTextHeight() + CHOICE_HEIGHT_OVER_TEXT;
}

// The body of DrawChoices for a vector of strings and a list of words alike.
template <typename Words>
float DrawChoicesOf(float x, float y, const Words &labels, int chosen, int highlighted, const ChoicesOptions &options)
{
    const Theme &theme = GetTheme();
    RoleFontScope font(options.font.has_value(), options.font.value_or(theme.font));
    float pillHeight = ChoiceHeight(options);
    float gap = options.gap > 0 ? options.gap : CHOICE_GAP;
    for (int index = 0; index < static_cast<int>(labels.size()); index++) {
        std::string_view label = labels[static_cast<size_t>(index)];
        Rect pill{x, y + CHOICE_RING_ROOM, MeasureText(label) + 2 * CHOICE_LABEL_INSET, pillHeight};
        // The title's own pill, with its ring when it has the focus: then no ring and no edge of the theme's.
        SurfaceState state = index == chosen ? (index == highlighted ? SurfaceState::FOCUSED_LIT : SurfaceState::LIT)
                                             : (index == highlighted ? SurfaceState::FOCUSED_NORMAL : SurfaceState::NORMAL);
        bool own = DrawThemeSurface(pill, pill.h / 2, Surface::CHOICE, state);
        if (index == highlighted && !own) {
            float pulse = options.stillRing ? 1.0f : 0.6f + 0.4f * std::sin(GetTime() * 4);
            Rect ring{pill.x - CHOICE_RING_ROOM, pill.y - CHOICE_RING_ROOM, pill.w + 2 * CHOICE_RING_ROOM, pill.h + 2 * CHOICE_RING_ROOM};
            DrawGlow(ring, pill.h / 2 + CHOICE_RING_ROOM, FadeColour(theme.accent, 0.3f * pulse), 8);
            StrokeRounded(ring, pill.h / 2 + CHOICE_RING_ROOM, 2, FadeColour(theme.accentPale, pulse));
        }
        float textY = pill.y + (pill.h - GetTextHeight()) / 2;
        if (index == chosen) {
            if (!own) {
                LitShades lit = GetLitShades();
                FillRounded(pill, pill.h / 2, lit.top, lit.bottom);
            }
            DrawText(pill.x + CHOICE_LABEL_INSET, textY, label, theme.textOnAccent);
        } else {
            if (!own) {
                FillRounded(pill, pill.h / 2, theme.track, ShadeTo(theme.track, theme.plateTop));
                if (!options.hideBorder)
                    StrokeRounded(pill, pill.h / 2, 1, FadeColour(theme.metal, 0.8f));
            }
            DrawText(pill.x + CHOICE_LABEL_INSET, textY, label, theme.dimText);
        }
        x += pill.w + gap;
    }
    return x;
}

}  // namespace

float DrawChoices(float x, float y, const std::vector<std::string> &labels, int chosen, int highlighted, const ChoicesOptions &options)
{
    return DrawChoicesOf(x, y, labels, chosen, highlighted, options);
}

float DrawChoices(float x, float y, std::initializer_list<std::string_view> labels, int chosen, int highlighted, const ChoicesOptions &options)
{
    return DrawChoicesOf(x, y, std::span<const std::string_view>(labels.begin(), labels.size()), chosen, highlighted, options);
}

float GetChoicesHeight(const ChoicesOptions &options)
{
    RoleFontScope font(options.font.has_value(), options.font.value_or(GetTheme().font));
    return ChoiceHeight(options) + 2 * CHOICE_RING_ROOM;
}

// --- Buttons and bars

namespace {

// A box button's room: left and right of its label together, above and below it each, for the chevron before the
// label and for a symbol before it.
constexpr float BUTTON_SIDE_ROOM = 16;
constexpr float BUTTON_CLEAR_HEIGHT = 3;
constexpr float BUTTON_CHEVRON_ROOM = 36;
constexpr float BUTTON_SYMBOL_ROOM = 28;

// The largest scale a box button's label is drawn at: its options', else the theme's, else 2.
float WantedButtonScale(const BoxButtonOptions &options)
{
    const Theme &theme = GetTheme();
    return options.textScale > 0 ? options.textScale : theme.buttonTextScale > 0 ? theme.buttonTextScale : 2.0f;
}

// The room a box button's marks take beside its label: a menu button (shine) leaves room for its chevron lit or not,
// so its label is one size.
float ButtonMarksRoom(const BoxButtonOptions &options)
{
    bool chevron = (options.shine && !GetTheme().hideMenuChevron) || options.chevron;
    return (chevron ? BUTTON_CHEVRON_ROOM : 0.0f) + (options.symbol != ButtonShape::LETTER ? BUTTON_SYMBOL_ROOM : 0.0f);
}

}  // namespace

float MeasureBoxButton(std::string_view label, float height, const BoxButtonOptions &options)
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownButtonFont, theme.buttonFont);
    float scale = WantedButtonScale(options);
    while (scale > 1 && GetTextHeight(scale) > height - 2 * BUTTON_CLEAR_HEIGHT + 0.01f)
        scale -= 1;
    return MeasureText(label, scale) + BUTTON_SIDE_ROOM + ButtonMarksRoom(options);
}

void DrawBoxButton(const Rect &button, std::string_view label, bool lit, const BoxButtonOptions &options)
{
    const Theme &theme = GetTheme();
    RoleFontScope font(theme.ownButtonFont, theme.buttonFont);
    DrawBoxButtonInThemeFont(button, label, lit, options);
}

void DrawBoxButtonInThemeFont(const Rect &button, std::string_view label, bool lit, const BoxButtonOptions &options)
{
    const Theme &theme = GetTheme();
    // The label as large as asked, smaller where the button is too narrow or too low for it, shortened past scale 1.
    bool chevron = (options.shine && !theme.hideMenuChevron) || options.chevron;
    bool symbol = options.symbol != ButtonShape::LETTER;
    float room = button.w - BUTTON_SIDE_ROOM - ButtonMarksRoom(options);
    float scale = FitScaleInBox(label, room, button.h - 2 * BUTTON_CLEAR_HEIGHT, WantedButtonScale(options), 1);
    static std::string shortened;
    std::string_view shown = scale > 0 ? label : ShortenInto(label, room, 1, shortened);
    scale = std::max(scale, 1.0f);
    float labelX = button.x + (button.w - MeasureText(shown, scale)) / 2;
    float labelY = button.y + (button.h - GetTextHeight(scale)) / 2;
    float radius = theme.buttonRadius + 2;
    float size = GetTextHeight(scale);
    // The symbol before the label, as tall as its capitals: the two are centred together.
    auto drawSymbol = [&](Colour colour) {
        DrawButtonShape(options.symbol, labelX - BUTTON_SYMBOL_ROOM / 2 - 2, labelY + size / 2, std::min(size * 0.8f, BUTTON_SYMBOL_ROOM - 8), colour);
    };
    if (symbol)
        labelX += BUTTON_SYMBOL_ROOM / 2;
    // The chevron before the label: always with chevron, while lit with shine.
    auto drawChevron = [&](Colour colour) {
        FillPolygon({{labelX - 30, labelY + 1}, {labelX - 12, labelY + size / 2}, {labelX - 30, labelY + size - 1}}, colour, colour);
    };
    if (!lit) {
        if (!DrawThemeSurface(button, radius, Surface::BUTTON, SurfaceState::NORMAL)) {
            FillRounded(button, radius, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
            StrokeRounded(button, radius, 2, FadeColour(theme.accent, 0.7f));
        }
        if (options.chevron) {
            labelX += 14;
            drawChevron(theme.accentLight);
        }
        Colour text = theme.buttonText.a > 0 ? theme.buttonText : theme.accentLight;
        if (symbol)
            drawSymbol(text);
        DrawGlowingText(labelX, labelY, shown, text, FadeColour(theme.accent, 0.15f), scale);
        return;
    }
    bool ownPlate = DrawThemeSurface(button, radius, Surface::BUTTON, SurfaceState::LIT);
    if (!ownPlate)
        DrawLitPlate(button, radius, options.shine ? 16 : 12);
    if (chevron)
        labelX += 14;
    if (options.shine && !ownPlate && !theme.flatShading) {
        // A shine sweeping across.
        float sweep = std::fmod(GetTime() * 0.6f, 1.6f) * button.w;
        {
            ClipScope clip(button);
            FillAcross(Rect{button.x + sweep - 60, button.y, 60, button.h}, MakeColour(0xFFFFFF, 0), MakeColour(0xFFFFFF, 0.35f), Blend::ADD);
            FillAcross(Rect{button.x + sweep, button.y, 60, button.h}, MakeColour(0xFFFFFF, 0.35f), MakeColour(0xFFFFFF, 0), Blend::ADD);
        }
    }
    if (chevron)
        drawChevron(theme.accentDeep);
    Colour litText = theme.litButtonText.a > 0 ? theme.litButtonText : theme.textOnAccent;
    if (symbol)
        drawSymbol(litText);
    DrawText(labelX, labelY, shown, litText, scale);
}

void DrawProgressBar(const Rect &bar, float fraction, bool warning)
{
    const Theme &theme = GetTheme();
    float radius = bar.h / 2;
    FillRounded(bar, radius, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
    StrokeRounded(bar, radius, 1, FadeColour(theme.accent, 0.5f));
    float filled = bar.w * std::clamp(fraction, 0.0f, 1.0f);
    if (filled >= bar.h) {
        LitShades lit = GetLitShades();
        Colour top = warning ? theme.warning : lit.top;
        Colour bottom = warning ? ShadeTo(theme.warning, MixColours(theme.warning, MakeColour(0x000000), 0.35f)) : lit.bottom;
        FillRounded(Rect{bar.x, bar.y, filled, bar.h}, radius, top, bottom);
    }
}

void DrawSweepBar(const Rect &bar)
{
    DrawProgressBar(bar, 0);
    // A band a quarter of the bar wide crossing it on the frame's time, cut at the bar's ends.
    float band = bar.w / 4;
    float position = std::fmod(GetTime() * 0.8f, 1.0f) * (bar.w + band) - band;
    float left = std::max(bar.x, bar.x + position);
    float right = std::min(bar.x + bar.w, bar.x + position + band);
    if (right - left >= bar.h) {
        LitShades lit = GetLitShades();
        FillRounded(Rect{left, bar.y, right - left, bar.h}, bar.h / 2, lit.top, lit.bottom);
    }
}

float MeasureBadge(std::string_view text)
{
    return MeasureText(text) + 12;
}

float GetBadgeHeight()
{
    return GetTextHeight() + BADGE_HEIGHT_OVER_TEXT;
}

float DrawBadge(float x, float y, std::string_view text, Colour colour)
{
    float height = GetBadgeHeight();
    float width = MeasureBadge(text);
    Rect plate{x, y, width, height};
    FillRounded(plate, height / 2, FadeColour(colour, 0.22f), FadeColour(colour, GetTheme().flatShading ? 0.22f : 0.12f));
    StrokeRounded(plate, height / 2, 1, FadeColour(colour, 0.8f));
    DrawText(x + 6, y + BADGE_HEIGHT_OVER_TEXT / 2, text, colour);
    return width;
}

float GetCheckBoxMarkSize()
{
    return CHECK_BOX_SIZE;
}

float DrawCheckBox(float x, float y, std::string_view label, bool checked, bool highlighted, bool usable, std::optional<Colour> labelColour)
{
    const Theme &theme = GetTheme();
    float size = CHECK_BOX_SIZE;
    Rect box{x, y + (GetTextHeight() - size) / 2, size, size};
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
        Rect ring{box.x - 3, box.y - 3, box.w + 6, box.h + 6};
        DrawGlow(ring, 4, FadeColour(theme.accent, 0.3f * pulse), 6);
        StrokeRounded(ring, 4, 2, FadeColour(theme.accentPale, pulse));
    }
    Colour edge = usable ? (checked ? theme.accent : theme.metal) : FadeColour(theme.metal, 0.4f);
    FillRounded(box, 3, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
    StrokeRounded(box, 3, 1.5f, edge);
    if (checked) {
        // A tick: two strokes from the box's lower left.
        Colour tick = usable ? ShadeTo(theme.accent, theme.accentLight) : theme.metal;
        FillPolygon({{box.x + 2.5f, box.y + 6}, {box.x + 4.5f, box.y + 4.5f}, {box.x + 5.5f, box.y + 7.5f}, {box.x + 4.5f, box.y + 9.5f}}, tick, tick);
        FillPolygon({{box.x + 4.5f, box.y + 9.5f}, {box.x + 5.5f, box.y + 7.5f}, {box.x + 9.5f, box.y + 2}, {box.x + 10.5f, box.y + 3.5f}}, tick, tick);
    }
    Colour colour = labelColour ? *labelColour : !usable ? FadeColour(theme.dimText, 0.5f) : checked ? theme.accentPale : theme.text;
    DrawText(x + size + 6, y, label, colour);
    return x + size + 6 + MeasureText(label) + 14;
}

float MeasureSwitch()
{
    return SWITCH_WIDTH;
}

float GetSwitchHeight()
{
    return SWITCH_HEIGHT;
}

float DrawSwitch(float x, float y, bool on, bool highlighted, bool usable)
{
    const Theme &theme = GetTheme();
    constexpr float WIDTH = SWITCH_WIDTH;
    constexpr float HEIGHT = SWITCH_HEIGHT;
    Rect track{x, y, WIDTH, HEIGHT};
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
        Rect ring{track.x - 3, track.y - 3, track.w + 6, track.h + 6};
        DrawGlow(ring, ring.h / 2, FadeColour(theme.accent, 0.3f * pulse), 6);
        StrokeRounded(ring, ring.h / 2, 2, FadeColour(theme.accentPale, pulse));
    }
    float fade = usable ? 1.0f : 0.4f;
    if (on) {
        LitShades lit = GetLitShades();
        FillRounded(track, HEIGHT / 2, FadeColour(lit.top, fade), FadeColour(lit.bottom, fade));
    } else {
        FillRounded(track, HEIGHT / 2, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
        StrokeRounded(track, HEIGHT / 2, 1, FadeColour(theme.metal, fade));
    }
    // The knob, at the right when on.
    float knobRadius = HEIGHT / 2 - 2;
    float knobX = on ? x + WIDTH - HEIGHT / 2 : x + HEIGHT / 2;
    FillCircle(knobX, y + HEIGHT / 2, knobRadius, FadeColour(on ? theme.textOnAccent : theme.metal, fade));
    return WIDTH;
}

void DrawSlider(const Rect &track, float fraction, bool highlighted, bool usable)
{
    const Theme &theme = GetTheme();
    float fade = usable ? 1.0f : 0.4f;
    float knobRadius = track.h / 2;
    // The groove runs between the knob's centres at either end, a third of the track's height.
    float grooveHeight = std::max(track.h / 3, 2.0f);
    Rect groove{track.x + knobRadius, track.y + (track.h - grooveHeight) / 2, track.w - 2 * knobRadius, grooveHeight};
    FillRounded(groove, grooveHeight / 2, theme.plateTop, ShadeTo(theme.plateTop, theme.plateBottom));
    StrokeRounded(groove, grooveHeight / 2, 1, FadeColour(theme.metal, 0.6f * fade));
    float knobX = groove.x + groove.w * std::clamp(fraction, 0.0f, 1.0f);
    if (knobX - groove.x >= grooveHeight) {
        Rect filled{groove.x, groove.y, knobX - groove.x, groove.h};
        LitShades lit = GetLitShades();
        FillRounded(filled, grooveHeight / 2, FadeColour(lit.top, fade), FadeColour(lit.bottom, fade));
    }
    float knobY = track.y + track.h / 2;
    if (highlighted) {
        float pulse = 0.6f + 0.4f * std::sin(GetTime() * 4);
        Rect ring{knobX - knobRadius - 3, knobY - knobRadius - 3, 2 * knobRadius + 6, 2 * knobRadius + 6};
        DrawGlow(ring, ring.h / 2, FadeColour(theme.accent, 0.3f * pulse), 6);
        StrokeRounded(ring, ring.h / 2, 2, FadeColour(theme.accentPale, pulse));
    }
    // The knob: a face inside a rim in the metal; with flatShading the face alone, as large.
    Colour face = FadeColour(usable ? theme.accentPale : theme.dimText, fade);
    if (theme.flatShading) {
        FillCircle(knobX, knobY, knobRadius, face);
        return;
    }
    FillCircle(knobX, knobY, knobRadius, FadeColour(theme.metal, fade));
    FillCircle(knobX, knobY, knobRadius - 2, face);
}

float MeasureSelector(std::string_view text)
{
    // An arrow and a gap on each side of the badge.
    return MeasureBadge(text) + 2 * 12;
}

float GetSelectorHeight()
{
    // The value's plate is a badge.
    return GetBadgeHeight();
}

float GetSelectorHeight(const SelectorOptions &options)
{
    return options.height > 0 ? options.height : GetSelectorHeight();
}

float DrawSelector(float x, float y, std::string_view text, bool previous, bool next, std::optional<Colour> colour)
{
    return DrawSelector(x, y, text, previous, next, SelectorOptions{.colour = colour});
}

float DrawSelector(float x, float y, std::string_view text, bool previous, bool next, const SelectorOptions &options)
{
    // The room an arrow takes on each side of the plate, and the value's inset in it (MeasureBadge's).
    constexpr float ARROW_ROOM = 12;
    constexpr float VALUE_INSET = 6;
    const Theme &theme = GetTheme();
    float height = GetSelectorHeight(options);
    Rect plate{x + ARROW_ROOM, y, MeasureBadge(text), height};
    // A colour given is the whole selector's; else the theme's selector colours where they are set.
    bool themed = !options.colour.has_value();
    Colour edge = options.colour.value_or(theme.accent);
    Colour value = themed && theme.selectorText.a > 0 ? theme.selectorText : edge;
    Colour lit = !themed ? MixColours(*options.colour, MakeColour(0xFFFFFF), 0.35f) : theme.selectorArrows.a > 0 ? theme.selectorArrows : theme.accentLight;
    bool own = DrawThemeSurface(plate, height / 2, Surface::SELECTOR, options.highlighted ? SurfaceState::LIT : SurfaceState::NORMAL);
    if (!own && themed && theme.selectorFill.a > 0) {
        FillRounded(plate, height / 2, theme.selectorFill, theme.selectorFill);
    } else if (!own) {
        FillRounded(plate, height / 2, FadeColour(edge, 0.22f), FadeColour(edge, theme.flatShading ? 0.22f : 0.12f));
        StrokeRounded(plate, height / 2, 1, FadeColour(edge, 0.8f));
    }
    DrawText(plate.x + VALUE_INSET, y + (height - GetTextHeight()) / 2, text, value);
    float middle = y + height / 2;
    float half = GetSelectorHeight() * 0.3f;
    Colour left = previous ? lit : FadeColour(theme.metal, 0.5f);
    Colour right = next ? lit : FadeColour(theme.metal, 0.5f);
    FillPolygon({{x + 2, middle}, {x + 8, middle - half}, {x + 8, middle + half}}, left, left);
    float end = plate.x + plate.w + 4;
    FillPolygon({{end + 6, middle}, {end, middle + half}, {end, middle - half}}, right, right);
    return MeasureSelector(text);
}

void DrawCentredText(float centreX, float y, std::string_view text, Colour colour, float scale)
{
    DrawText(centreX - MeasureText(text, scale) / 2, y, text, colour, scale);
}

void DrawWarningSign(float x, float y, float width, Colour colour)
{
    float height = width * 0.88f;
    float centre = x + width / 2;
    FillPolygon({{centre, y}, {x + width, y + height}, {x, y + height}}, colour, ShadeTo(colour, FadeColour(colour, 0.8f)));
    // The mark is 8 units tall in a sign 14 wide, whatever the font's own height, and centred by its own width.
    constexpr float MARK_HEIGHT = 8;
    float scale = width / 14.0f * (MARK_HEIGHT / GetTextHeight());
    DrawText(centre - MeasureText("!", scale) / 2, y + height * 0.35f, "!", MakeColour(0x1A0505), scale);
}

}  // namespace xodk::ui
