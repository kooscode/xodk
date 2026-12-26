// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Dialogs (ui.hpp): drawn over an area, answered with a button, or shown until answered by Ask, Notify and Wait, which
// own the frames meanwhile.

#include <xodk/ui/ui.hpp>

#include "ui/scratch_text.h"
#include "ui/theme_private.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

// A dialog's width, the room its edges leave, and the warning sign's width.
constexpr float DIALOG_WIDTH = 400;
constexpr float DIALOG_MARGIN = 12;
constexpr float SIGN_WIDTH = 22;
// The title's height the warning sign's place was set for: the built-in 8 x 8 font at scale 2.
constexpr float SIGN_TITLE_HEIGHT = 16;
// The rows of a dialog: the space above the title, between its parts, the room the hints' row has over the hints'
// own height (the space under them), and the bar's row.
constexpr float TOP_SPACE = 14;
constexpr float PART_GAP = 8;
constexpr float HINTS_ROW_ROOM = 12;
constexpr float BAR_ROW = 18;

// The hints' row with the space under it.
float HintsRow()
{
    return GetHintsHeight() + HINTS_ROW_ROOM;
}

// The lines of a dialog laid out in its box's width: the title's scale and lines, the detail's lines, the box's height.
struct DialogLayout {
    float width;
    float titleScale;
    std::vector<std::string> titleLines;
    std::vector<std::string> detailLines;
    std::vector<std::vector<TextRun>> detailRunLines;  // the detail's runs, wrapped, when it has runs
    std::vector<std::string> alertLines;
    float bodyScale;
    std::vector<std::string> bodyLines;
    bool titleInTextFont;   // the title in the theme's font: it needs more than one line in the larger dialogTitleFont
    float titleLineHeight;  // a line of the title and of the body, in the title's font at their scales
    float bodyLineHeight;
    float height;
};

// While it lives, the theme's font is its dialogTitleFont where set: the title and a wait's body are fitted, measured
// and drawn in it.
class TitleFontScope {
public:
    TitleFontScope() : font(GetTheme().ownDialogTitleFont, GetTheme().dialogTitleFont) {}

private:
    RoleFontScope font;
};

// The largest scale a dialog's title and wait body take: the theme's, else 2 at 720p and 1.5 at 480p.
float TitleScale()
{
    const Theme &theme = GetTheme();
    if (theme.dialogTitleScale > 0)
        return theme.dialogTitleScale;
    return graphics::canvas::GetOutputHeight() > 480 ? 2.0f : 1.5f;
}

// What a dialog's layout depends on, kept with the last layout made (LayOutOnce), so a dialog that stays up is laid out
// once rather than every frame.
struct LayoutKey {
    float areaWidth = -1;
    float titleScale = 0;
    Font font{};
    bool ownTitleFont = false;
    Font titleFont{};
    bool capitals = false;
    DialogKind kind = DialogKind::QUESTION;
    std::string title;
    std::string detail;
    std::vector<TextRun> detailRuns;
    std::string alert;
    std::string body;
    bool bar = false;
    bool cancellable = false;
};

bool SameRuns(const std::vector<TextRun> &first, const std::vector<TextRun> &second)
{
    if (first.size() != second.size())
        return false;
    for (size_t index = 0; index < first.size(); index++) {
        const TextRun &a = first[index];
        const TextRun &b = second[index];
        if (a.text != b.text || a.scale != b.scale || a.font != b.font || a.colour.r != b.colour.r || a.colour.g != b.colour.g || a.colour.b != b.colour.b
            || a.colour.a != b.colour.a)
            return false;
    }
    return true;
}

DialogLayout LayOut(const Rect &area, const Dialog &dialog)
{
    DialogLayout layout{};
    layout.width = std::min(area.w - 40, DIALOG_WIDTH);
    float inner = layout.width - 2 * DIALOG_MARGIN;
    float signRoom = dialog.kind == DialogKind::WARNING ? SIGN_WIDTH + 10 : 0;
    // Large, smaller when a long title needs it, down to scale 1; past that over several lines, never cut (FitText).
    constexpr int NEVER_CUT = 1000;
    const Theme &theme = GetTheme();
    const Font textFont = theme.font;
    {
        TitleFontScope titleFont;
        const FittedText &title = FitText(dialog.title, inner - signRoom, TitleScale(), 1, NEVER_CUT);
        layout.titleScale = title.scale;
        layout.titleLines = dialog.title.empty() ? std::vector<std::string>{} : title.lines;
        layout.titleLineHeight = GetTextHeight(layout.titleScale);
        layout.titleInTextFont = theme.ownDialogTitleFont && title.lines.size() > 1 && GetTextHeight(1, textFont) < GetTextHeight();
        // A wait's body as large as the title, smaller to fit, over more lines past scale 1.
        const FittedText &body = FitText(dialog.body, inner, layout.titleScale, 1, NEVER_CUT);
        layout.bodyScale = body.scale;
        layout.bodyLines = dialog.kind == DialogKind::WAIT && !dialog.body.empty() ? body.lines : std::vector<std::string>{};
        layout.bodyLineHeight = GetTextHeight(layout.bodyScale);
    }
    // A title too long for one line in a dialogTitleFont larger than the theme's font goes down to the theme's font, as
    // a stretched title goes down a scale, before it takes more lines.
    if (layout.titleInTextFont) {
        layout.titleLines = FitText(dialog.title, inner - signRoom, 1, 1, NEVER_CUT).lines;
        layout.titleScale = 1;
        layout.titleLineHeight = GetTextHeight();
    }
    layout.detailLines = dialog.detailRuns.empty() ? WrapToWidth(dialog.detail, inner) : std::vector<std::string>{};
    layout.detailRunLines = WrapRuns(dialog.detailRuns, inner);
    layout.alertLines = WrapToWidth(dialog.alert, inner);
    float lineHeight = GetTextHeight() + 3;
    float height = TOP_SPACE + static_cast<float>(layout.titleLines.size()) * (layout.titleLineHeight + 4);
    size_t detailCount = layout.detailLines.size() + layout.detailRunLines.size();
    if (detailCount != 0)
        height += PART_GAP + static_cast<float>(detailCount) * lineHeight;
    if (!layout.alertLines.empty())
        height += (detailCount == 0 ? PART_GAP : 0) + static_cast<float>(layout.alertLines.size()) * lineHeight;
    if (dialog.kind == DialogKind::WAIT) {
        if (!layout.bodyLines.empty())
            height += PART_GAP + static_cast<float>(layout.bodyLines.size()) * (layout.bodyLineHeight + 4);
        if (dialog.progress >= 0 || dialog.sweep)
            height += BAR_ROW;
        height += dialog.cancellable ? PART_GAP + HintsRow() : DIALOG_MARGIN + 4;
    } else {
        height += PART_GAP + HintsRow();
    }
    layout.height = std::max(height, 84.0f);
    return layout;
}

// A layout kept with what it depends on, and when it was last used.
struct KeptLayout {
    LayoutKey key;
    DialogLayout layout{};
    uint32_t lastUse = 0;
};

// The layouts of the last few dialogs drawn (a screen may show more than one), the least lately used replaced first.
constexpr size_t KEPT_LAYOUTS = 4;

// The layout for dialog in area: one made before when nothing it depends on changed.
const DialogLayout &LayOutOnce(const Rect &area, const Dialog &dialog)
{
    static std::array<KeptLayout, KEPT_LAYOUTS> kept;
    static uint32_t uses = 0;
    const Theme &theme = GetTheme();
    uses++;
    KeptLayout *oldest = &kept[0];
    for (KeptLayout &entry : kept) {
        const LayoutKey &key = entry.key;
        bool same = entry.lastUse != 0 && key.areaWidth == area.w && key.titleScale == TitleScale() && key.font == theme.font
                    && key.ownTitleFont == theme.ownDialogTitleFont && (!theme.ownDialogTitleFont || key.titleFont == theme.dialogTitleFont)
                    && key.capitals == theme.capitals && key.kind == dialog.kind && key.title == dialog.title && key.detail == dialog.detail
                    && SameRuns(key.detailRuns, dialog.detailRuns) && key.alert == dialog.alert && key.body == dialog.body
                    && key.bar == (dialog.progress >= 0 || dialog.sweep) && key.cancellable == dialog.cancellable;
        if (same) {
            entry.lastUse = uses;
            return entry.layout;
        }
        if (entry.lastUse < oldest->lastUse)
            oldest = &entry;
    }
    oldest->key = LayoutKey{area.w,        TitleScale(), theme.font,    theme.ownDialogTitleFont, theme.dialogTitleFont, theme.capitals,
                            dialog.kind,   dialog.title, dialog.detail, dialog.detailRuns,        dialog.alert,          dialog.body,
                            dialog.progress >= 0 || dialog.sweep, dialog.cancellable};
    oldest->layout = LayOut(area, dialog);
    oldest->lastUse = uses;
    return oldest->layout;
}

// The hint of an answer written into hint, reusing its strings: the label, with the seconds left beside it when the
// dialog's time runs to that answer.
void SetHint(Hint &hint, const Dialog &dialog, Button button, const std::string &label, DialogAnswer answer)
{
    AssignHint(hint, button, Translate(label));
    if (dialog.showCountdown && dialog.secondsLeft >= 0 && dialog.timeoutAnswer == answer) {
        std::array<char, 16> seconds{};
        int written = std::snprintf(seconds.data(), seconds.size(), " %d", static_cast<int>(std::ceil(dialog.secondsLeft)));
        hint.label.append(seconds.data(), static_cast<size_t>(std::max(written, 0)));
    }
}

// Whether dialog has a third answer, and the button that gives it: Y when asked for, else X.
bool HasAlternative(const Dialog &dialog)
{
    return dialog.kind != DialogKind::WAIT && dialog.kind != DialogKind::NOTICE && !dialog.alternative.empty();
}

Button AlternativeButtonOf(const Dialog &dialog)
{
    return dialog.alternativeButton == Button::Y ? Button::Y : Button::X;
}

}  // namespace

namespace {

// dialog's hints into hints, reusing the hints already there and their strings: a dialog's legend drawn every frame
// allocates nothing once its words have been seen.
void FindDialogHints(const Dialog &dialog, std::vector<Hint> &hints)
{
    bool confirm = dialog.kind == DialogKind::NOTICE || (dialog.kind != DialogKind::WAIT && dialog.canConfirm);
    bool cancel = dialog.kind == DialogKind::WAIT ? dialog.cancellable : dialog.kind != DialogKind::NOTICE;
    bool alternative = HasAlternative(dialog);
    hints.resize((confirm ? 1 : 0) + (alternative ? 1 : 0) + (cancel ? 1 : 0));
    size_t next = 0;
    if (confirm)
        SetHint(hints[next++], dialog, Button::A, dialog.kind == DialogKind::NOTICE ? dialog.ok : dialog.confirm, DialogAnswer::CONFIRM);
    if (alternative)
        SetHint(hints[next++], dialog, AlternativeButtonOf(dialog), dialog.alternative, DialogAnswer::ALTERNATIVE);
    if (cancel)
        SetHint(hints[next], dialog, Button::B, dialog.cancel, DialogAnswer::CANCEL);
}

}  // namespace

void GetDialogHints(const Dialog &dialog, std::vector<Hint> &hints)
{
    FindDialogHints(dialog, hints);
}

std::vector<Hint> GetDialogHints(const Dialog &dialog)
{
    std::vector<Hint> hints;
    FindDialogHints(dialog, hints);
    return hints;
}

namespace {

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
        dialog.appear = SmoothStep((GetTime() - start) / 0.15f);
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
        if (dialog.legend) {
            static std::vector<Hint> hints;
            FindDialogHints(dialog, hints);
            DrawHints(dialog.legend->x, dialog.legend->y, hints);
        }
        EndFrame();
    }
}

}  // namespace

void DrawDialog(const Rect &area, const Dialog &dialog)
{
    const Theme &theme = GetTheme();
    const DialogLayout &layout = LayOutOnce(area, dialog);
    Rect box{area.x + (area.w - layout.width) / 2, area.y + std::max(0.0f, (area.h - layout.height) / 2), layout.width, layout.height};
    // A veil dark enough that a lit button or a glow behind does not read through, at the box's edges either; while the
    // dialog comes in, the veil darkens and the box rises into place.
    float appear = std::clamp(dialog.appear, 0.0f, 1.0f);
    FillRounded(area, theme.panelRadius, MakeColour(0x000000, 0.82f * appear), MakeColour(0x000000, 0.82f * appear));
    OffsetScope rise(0, (1 - appear) * 16);
    // A question asks in the warning colour, a destructive one in the error colour; a notice or a wait is the accent.
    bool destructive = dialog.kind == DialogKind::WARNING;
    bool asks = dialog.kind == DialogKind::QUESTION;
    Colour edge = destructive ? theme.error : asks ? theme.warning : theme.accent;
    float pulse = 0.7f + 0.3f * std::sin(GetTime() * 3.2f);
    if (!DrawThemeSurface(box, theme.panelRadius, Surface::DIALOG, SurfaceState::NORMAL)) {
        DrawGlow(box, theme.panelRadius, FadeColour(edge, 0.22f * pulse), 14);
        Colour boxTop = MixColours(MakeColour(0x000000, 0.97f), FadeColour(edge, 0.97f), 0.10f);
        FillRounded(box, theme.panelRadius, boxTop, ShadeTo(boxTop, MixColours(MakeColour(0x000000, 0.97f), FadeColour(edge, 0.97f), 0.04f)));
        StrokeRounded(box, theme.panelRadius, 2, FadeColour(edge, 0.85f));
    }

    // The title, centred, after a warning sign when destructive.
    float signRoom = destructive ? SIGN_WIDTH + 10 : 0;
    float titleHeight = layout.titleLineHeight;
    float y = box.y + TOP_SPACE;
    for (size_t index = 0; index < layout.titleLines.size(); index++) {
        std::optional<TitleFontScope> titleFont;
        if (!layout.titleInTextFont)
            titleFont.emplace();
        const std::string &line = layout.titleLines[index];
        float lineX = box.x + (box.w - MeasureText(line, layout.titleScale) - (index == 0 ? signRoom : 0)) / 2;
        // The sign stands 2 units above a title 16 units tall, its middle on the title's; a taller title has it lower by
        // half the difference, so it stays on the title's middle in any font.
        if (index == 0 && destructive)
            DrawWarningSign(lineX, y - 2 + std::max(0.0f, titleHeight - SIGN_TITLE_HEIGHT) / 2, SIGN_WIDTH, edge);
        DrawProminentText(lineX + (index == 0 ? signRoom : 0), y, line, destructive ? theme.error : theme.accentPale, layout.titleScale);
        y += titleHeight + 4;
    }
    float lineHeight = GetTextHeight() + 3;
    bool hasDetail = !layout.detailLines.empty() || !layout.detailRunLines.empty();
    if (hasDetail)
        y += PART_GAP;
    for (const std::string &line : layout.detailLines) {
        DrawText(box.x + (box.w - MeasureText(line)) / 2, y, line, theme.dimText);
        y += lineHeight;
    }
    for (const std::vector<TextRun> &line : layout.detailRunLines) {
        DrawRuns(box.x + (box.w - MeasureRuns(line)) / 2, y, line);
        y += lineHeight;
    }
    if (!layout.alertLines.empty() && !hasDetail)
        y += PART_GAP;
    for (const std::string &line : layout.alertLines) {
        DrawText(box.x + (box.w - MeasureText(line)) / 2, y, line, edge);
        y += lineHeight;
    }

    if (dialog.kind == DialogKind::WAIT) {
        if (!layout.bodyLines.empty())
            y += PART_GAP;
        for (const std::string &line : layout.bodyLines) {
            TitleFontScope titleFont;
            DrawText(box.x + (box.w - MeasureText(line, layout.bodyScale)) / 2, y, line, theme.dimText, layout.bodyScale);
            y += layout.bodyLineHeight + 4;
        }
        if (dialog.cancellable) {
            static Hint hint;
            SetHint(hint, dialog, Button::B, dialog.cancel, DialogAnswer::CANCEL);
            DrawHint(box.x + (box.w - MeasureHints(std::span<const Hint>(&hint, 1))) / 2, box.y + box.h - HintsRow(), hint);
        }
        float barBottom = dialog.cancellable ? box.y + box.h - HintsRow() - PART_GAP : box.y + box.h - DIALOG_MARGIN;
        Rect bar{box.x + DIALOG_MARGIN * 2, barBottom - 10, box.w - DIALOG_MARGIN * 4, 8};
        if (dialog.progress >= 0) {
            DrawProgressBar(bar, dialog.progress);
        } else if (dialog.sweep) {
            DrawSweepBar(bar);
        }
        return;
    }
    // Kept from frame to frame, so a dialog that stays up allocates nothing for its hints.
    static std::vector<Hint> hints;
    FindDialogHints(dialog, hints);
    DrawHints(box.x + (box.w - MeasureHints(hints)) / 2, box.y + box.h - HintsRow(), hints);
}

DialogAnswer PressDialog(const Dialog &dialog, Button button)
{
    if (dialog.kind == DialogKind::WAIT)
        return dialog.cancellable && button == Button::B ? DialogAnswer::CANCEL : DialogAnswer::NONE;
    if (dialog.kind == DialogKind::NOTICE) {
        if (button == Button::A || std::ranges::find(dialog.closeButtons, button) != dialog.closeButtons.end())
            return DialogAnswer::CONFIRM;
        return button == Button::B && dialog.closeWithB ? DialogAnswer::CANCEL : DialogAnswer::NONE;
    }
    if (button == Button::A && dialog.canConfirm)
        return DialogAnswer::CONFIRM;
    if (HasAlternative(dialog) && button == AlternativeButtonOf(dialog))
        return DialogAnswer::ALTERNATIVE;
    return button == Button::B ? DialogAnswer::CANCEL : DialogAnswer::NONE;
}

DialogAnswer AskForAnswer(const Dialog &dialog, const DrawBehind &behind, std::optional<Rect> area)
{
    return RunDialog(dialog, behind, area, [](Dialog &, DialogAnswer taken) {
        return taken != DialogAnswer::NONE;
    });
}

bool Ask(const Dialog &dialog, const DrawBehind &behind, std::optional<Rect> area)
{
    return AskForAnswer(dialog, behind, area) == DialogAnswer::CONFIRM;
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
