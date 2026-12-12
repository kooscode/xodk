// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Dialogs (ui.hpp): drawn over an area, answered with a button, or shown until answered by Ask, Notify and Wait, which
// own the frames meanwhile.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

// A dialog's width, the room its edges leave, and the warning sign's width.
constexpr float DIALOG_WIDTH = 400;
constexpr float DIALOG_MARGIN = 12;
constexpr float SIGN_WIDTH = 22;
// The rows of a dialog: the space above the title, between its parts, and the hints' row with the space under it.
constexpr float TOP_SPACE = 14;
constexpr float PART_GAP = 8;
constexpr float HINTS_ROW = 30;
constexpr float BAR_ROW = 18;

// The lines of a dialog laid out in its box's width: the title's scale and lines, the detail's lines, the box's height.
struct DialogLayout {
    float width;
    float titleScale;
    std::vector<std::string> titleLines;
    std::vector<std::string> detailLines;
    std::vector<std::string> alertLines;
    float bodyScale;
    std::vector<std::string> bodyLines;
    float height;
};

// The largest scale a dialog's title and wait body take: the theme's, else 2 at 720p and 1.5 at 480p.
float TitleScale()
{
    const Theme &theme = GetTheme();
    if (theme.dialogTitleScale > 0)
        return theme.dialogTitleScale;
    return graphics::canvas::GetOutputHeight() > 480 ? 2.0f : 1.5f;
}

DialogLayout LayOut(const Rect &area, const Dialog &dialog)
{
    DialogLayout layout{};
    layout.width = std::min(area.w - 40, DIALOG_WIDTH);
    float inner = layout.width - 2 * DIALOG_MARGIN;
    float signRoom = dialog.kind == DialogKind::WARNING ? SIGN_WIDTH + 10 : 0;
    // Large, smaller when a long title needs it, down to scale 1; past that over several lines, never cut.
    float titleWidth = MeasureText(dialog.title);
    float largest = TitleScale();
    layout.titleScale = titleWidth > 0 ? std::clamp((inner - signRoom) / titleWidth, 1.0f, largest) : largest;
    layout.titleLines = WrapToWidth(dialog.title, inner - signRoom, layout.titleScale);
    layout.detailLines = WrapToWidth(dialog.detail, inner);
    layout.alertLines = WrapToWidth(dialog.alert, inner);
    // A wait's body as large as the title, smaller to fit, over more lines past scale 1.
    float bodyWidth = MeasureText(dialog.body);
    layout.bodyScale = bodyWidth > 0 ? std::clamp(inner / bodyWidth, 1.0f, layout.titleScale) : layout.titleScale;
    layout.bodyLines = dialog.kind == DialogKind::WAIT ? WrapToWidth(dialog.body, inner, layout.bodyScale) : std::vector<std::string>{};
    float lineHeight = GetTextHeight() + 3;
    float height = TOP_SPACE + static_cast<float>(layout.titleLines.size()) * (GetTextHeight(layout.titleScale) + 4);
    if (!layout.detailLines.empty())
        height += PART_GAP + static_cast<float>(layout.detailLines.size()) * lineHeight;
    if (!layout.alertLines.empty())
        height += (layout.detailLines.empty() ? PART_GAP : 0) + static_cast<float>(layout.alertLines.size()) * lineHeight;
    if (dialog.kind == DialogKind::WAIT) {
        if (!layout.bodyLines.empty())
            height += PART_GAP + static_cast<float>(layout.bodyLines.size()) * (GetTextHeight(layout.bodyScale) + 4);
        if (dialog.progress >= 0 || dialog.sweep)
            height += BAR_ROW;
        height += dialog.cancellable ? PART_GAP + HINTS_ROW : DIALOG_MARGIN + 4;
    } else {
        height += PART_GAP + HINTS_ROW;
    }
    layout.height = std::max(height, 84.0f);
    return layout;
}

// The hint of an answer, with the seconds left beside it when the dialog's time runs to that answer.
Hint MakeHint(const Dialog &dialog, Button button, const std::string &label, DialogAnswer answer)
{
    std::string text = label;
    if (dialog.showCountdown && dialog.secondsLeft >= 0 && dialog.timeoutAnswer == answer)
        text += " " + std::to_string(static_cast<int>(std::ceil(dialog.secondsLeft)));
    return Hint{GamepadGlyph(button), text};
}

// The hints a dialog shows for its answers.
std::vector<Hint> DialogHints(const Dialog &dialog)
{
    std::vector<Hint> hints;
    if (dialog.kind == DialogKind::WAIT) {
        if (dialog.cancellable)
            hints.push_back(MakeHint(dialog, Button::B, dialog.cancel, DialogAnswer::CANCEL));
    } else if (dialog.kind == DialogKind::NOTICE) {
        hints.push_back(MakeHint(dialog, Button::A, dialog.ok, DialogAnswer::CONFIRM));
    } else {
        if (dialog.canConfirm)
            hints.push_back(MakeHint(dialog, Button::A, dialog.confirm, DialogAnswer::CONFIRM));
        hints.push_back(MakeHint(dialog, Button::B, dialog.cancel, DialogAnswer::CANCEL));
    }
    return hints;
}

// Shows dialog in frames of its own until answer says it is over; returns the answer taken. answer gets each frame's
// button presses and whether the dialog's time ran out.
template <typename Answer>
DialogAnswer RunDialog(Dialog dialog, const DrawBehind &behind, std::optional<Rect> area, Answer answer)
{
    float start = -1;
    float counted = 0;
    for (;;) {
        DialogAnswer taken = DialogAnswer::NONE;
        input::gamepad::ButtonEvent event;
        while (input::gamepad::NextButtonEvent(&event)) {
            if (event.pressed && taken == DialogAnswer::NONE)
                taken = PressDialog(dialog, event.button);
        }
        BeginFrame();
        if (start < 0)
            start = GetTime();
        if (dialog.timeout > 0) {
            // The time runs always, or only while no controller is plugged in.
            if (dialog.timeoutWithController || input::gamepad::CountControllers() == 0)
                counted += GetFrameSeconds();
            dialog.secondsLeft = std::max(0.0f, dialog.timeout - counted);
            if (taken == DialogAnswer::NONE && counted >= dialog.timeout)
                taken = dialog.timeoutAnswer;
        }
        if (behind)
            behind();
        if (answer(dialog, taken))
            return taken;
        DrawDialog(area ? *area : GetScreenArea(), dialog);
        if (dialog.legend)
            DrawHints(dialog.legend->x, dialog.legend->y, DialogHints(dialog));
        EndFrame();
    }
}

}  // namespace

void DrawDialog(const Rect &area, const Dialog &dialog)
{
    const Theme &theme = GetTheme();
    DialogLayout layout = LayOut(area, dialog);
    Rect box{area.x + (area.w - layout.width) / 2, area.y + std::max(0.0f, (area.h - layout.height) / 2), layout.width, layout.height};
    // A veil dark enough that a lit button or a glow behind does not read through at the box's edges.
    FillRounded(area, theme.panelRadius, MakeColour(0x000000, 0.72f), MakeColour(0x000000, 0.72f));
    bool destructive = dialog.kind == DialogKind::WARNING;
    Colour edge = destructive ? theme.error : theme.warning;
    float pulse = 0.7f + 0.3f * std::sin(GetTime() * 3.2f);
    DrawGlow(box, theme.panelRadius, FadeColour(edge, 0.22f * pulse), 14);
    FillRounded(box, theme.panelRadius, MixColours(MakeColour(0x000000, 0.97f), FadeColour(edge, 0.97f), 0.10f),
                MixColours(MakeColour(0x000000, 0.97f), FadeColour(edge, 0.97f), 0.04f));
    StrokeRounded(box, theme.panelRadius, 2, FadeColour(edge, 0.85f));

    // The title, centred, after a warning sign when destructive.
    float signRoom = destructive ? SIGN_WIDTH + 10 : 0;
    float titleHeight = GetTextHeight(layout.titleScale);
    float y = box.y + TOP_SPACE;
    for (size_t index = 0; index < layout.titleLines.size(); index++) {
        const std::string &line = layout.titleLines[index];
        float lineX = box.x + (box.w - MeasureText(line, layout.titleScale) - (index == 0 ? signRoom : 0)) / 2;
        if (index == 0 && destructive)
            DrawWarningSign(lineX, y - 2, SIGN_WIDTH, edge);
        DrawShadowedText(lineX + (index == 0 ? signRoom : 0), y, line, destructive ? theme.error : theme.accentPale, layout.titleScale);
        y += titleHeight + 4;
    }
    float lineHeight = GetTextHeight() + 3;
    if (!layout.detailLines.empty())
        y += PART_GAP;
    for (const std::string &line : layout.detailLines) {
        DrawText(box.x + (box.w - MeasureText(line)) / 2, y, line, theme.dimText);
        y += lineHeight;
    }
    if (!layout.alertLines.empty() && layout.detailLines.empty())
        y += PART_GAP;
    for (const std::string &line : layout.alertLines) {
        DrawText(box.x + (box.w - MeasureText(line)) / 2, y, line, edge);
        y += lineHeight;
    }

    if (dialog.kind == DialogKind::WAIT) {
        if (!layout.bodyLines.empty())
            y += PART_GAP;
        for (const std::string &line : layout.bodyLines) {
            DrawText(box.x + (box.w - MeasureText(line, layout.bodyScale)) / 2, y, line, theme.dimText, layout.bodyScale);
            y += GetTextHeight(layout.bodyScale) + 4;
        }
        if (dialog.cancellable) {
            Hint hint = MakeHint(dialog, Button::B, dialog.cancel, DialogAnswer::CANCEL);
            DrawHint(box.x + (box.w - MeasureHints({hint})) / 2, box.y + box.h - HINTS_ROW, hint);
        }
        float barBottom = dialog.cancellable ? box.y + box.h - HINTS_ROW - PART_GAP : box.y + box.h - DIALOG_MARGIN;
        Rect bar{box.x + DIALOG_MARGIN * 2, barBottom - 10, box.w - DIALOG_MARGIN * 4, 8};
        if (dialog.progress >= 0) {
            DrawProgressBar(bar, dialog.progress);
        } else if (dialog.sweep) {
            // Work of unknown length: a band sweeping across the bar.
            DrawProgressBar(bar, 0);
            float band = bar.w / 4;
            float position = std::fmod(GetTime() * 0.8f, 1.0f) * (bar.w + band) - band;
            float left = std::max(bar.x, bar.x + position);
            float right = std::min(bar.x + bar.w, bar.x + position + band);
            if (right - left >= bar.h)
                FillRounded(Rect{left, bar.y, right - left, bar.h}, bar.h / 2, theme.accentLight, theme.accentDark);
        }
        return;
    }
    std::vector<Hint> hints = DialogHints(dialog);
    DrawHints(box.x + (box.w - MeasureHints(hints)) / 2, box.y + box.h - HINTS_ROW, hints);
}

DialogAnswer PressDialog(const Dialog &dialog, Button button)
{
    if (dialog.kind == DialogKind::WAIT)
        return dialog.cancellable && button == Button::B ? DialogAnswer::CANCEL : DialogAnswer::NONE;
    if (dialog.kind == DialogKind::NOTICE) {
        if (button == Button::A)
            return DialogAnswer::CONFIRM;
        return button == Button::B && dialog.closeWithB ? DialogAnswer::CANCEL : DialogAnswer::NONE;
    }
    if (button == Button::A && dialog.canConfirm)
        return DialogAnswer::CONFIRM;
    return button == Button::B ? DialogAnswer::CANCEL : DialogAnswer::NONE;
}

bool Ask(const Dialog &dialog, const DrawBehind &behind, std::optional<Rect> area)
{
    DialogAnswer answer = RunDialog(dialog, behind, area, [](Dialog &, DialogAnswer taken) {
        return taken != DialogAnswer::NONE;
    });
    return answer == DialogAnswer::CONFIRM;
}

void Notify(const Dialog &dialog, const DrawBehind &behind, std::optional<Rect> area)
{
    Dialog notice = dialog;
    notice.kind = DialogKind::NOTICE;
    static_cast<void>(RunDialog(notice, behind, area, [](Dialog &, DialogAnswer taken) {
        return taken != DialogAnswer::NONE;
    }));
}

bool Wait(Dialog dialog, const std::function<bool(Dialog &)> &step, const DrawBehind &behind, std::optional<Rect> area)
{
    dialog.kind = DialogKind::WAIT;
    dialog.timeout = 0;
    // The step runs each frame until it says the work is done, unless B cancels the wait first.
    DialogAnswer answer = RunDialog(dialog, behind, area, [&step](Dialog &shown, DialogAnswer taken) {
        return taken == DialogAnswer::CANCEL || step(shown);
    });
    return answer != DialogAnswer::CANCEL;
}

}  // namespace xodk::ui
