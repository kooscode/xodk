// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Forms (ui.hpp): settings described once as fields, drawn as rows of a list and answered by the D-pad and A, with the
// values kept by the title.

#include <xodk/ui/ui.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <string>

namespace xodk::ui {

namespace {

using input::gamepad::Button;

// How far in from a row's left its label starts, clear of the selection bar's chevron or of the bar's edge alone, the
// label column's share of a row and the most a title may give it, and the text box's largest width and its height
// at the least.
constexpr float LABEL_INDENT = 28;
constexpr float LABEL_INDENT_WITHOUT_CHEVRON = 12;
constexpr float LABEL_SHARE = 1.0f / 3;
constexpr float LARGEST_LABEL_SHARE = 0.9f;
constexpr float TEXT_BOX_WIDTH = 260;
constexpr float TEXT_BOX_HEIGHT = 22;

// A slider's value as shown, written into a buffer kept between frames.
const std::string &DescribeSliderValue(const Field &field)
{
    static std::string described;
    std::array<char, 16> digits{};
    auto written = std::to_chars(digits.data(), digits.data() + digits.size(), *field.value * field.shownStep);
    described.assign(digits.data(), written.ptr);
    described.append(field.suffix);
    return described;
}

bool IsSelectable(const Field &field)
{
    return field.usable;
}

void DrawFieldControl(const Field &field, const Rect &row, const Rect &control, bool selected, const FormOptions &options)
{
    // The selection bar lights the selected row: a ring round its control as well only where the title asks for it.
    bool ringed = selected && options.controlRings;
    const Theme &theme = GetTheme();
    switch (field.kind) {
    case FieldKind::SWITCH:
        if (field.on != nullptr)
            DrawSwitch(control.x, CentreIn(row, GetSwitchHeight()), *field.on, ringed, field.usable);
        break;
    case FieldKind::CHOICE: {
        if (field.value == nullptr || field.choices.empty())
            break;
        int last = static_cast<int>(field.choices.size()) - 1;
        int chosen = std::clamp(*field.value, 0, last);
        SelectorOptions selector{field.usable ? std::nullopt : std::optional(theme.metal), options.selectorHeight, selected};
        DrawSelector(control.x, CentreIn(row, GetSelectorHeight(selector)), field.choices[static_cast<size_t>(chosen)], chosen > 0, chosen < last,
                     selector);
        break;
    }
    case FieldKind::SLIDER: {
        if (field.value == nullptr)
            break;
        const float weights[] = {3, 1};
        Rect parts[2];
        SplitColumns(control, weights, 16, parts);
        constexpr float TRACK_HEIGHT = 12;
        float range = static_cast<float>(std::max(field.maximum - field.minimum, 1));
        float fraction = static_cast<float>(*field.value - field.minimum) / range;
        DrawSlider(Rect{parts[0].x, CentreIn(row, TRACK_HEIGHT), parts[0].w, TRACK_HEIGHT}, fraction, ringed, field.usable);
        DrawText(parts[1].x, CentreIn(row, GetTextHeight()), DescribeSliderValue(field), field.usable ? theme.text : theme.dimText);
        break;
    }
    case FieldKind::TEXT:
        if (field.text != nullptr) {
            // As tall as the text needs, in a font taller than the built-in ones.
            float height = std::max(TEXT_BOX_HEIGHT, GetTextHeight() + 6);
            DrawTextBox(Rect{control.x, CentreIn(row, height), std::min(TEXT_BOX_WIDTH, control.w), height}, *field.text, false);
        }
        break;
    case FieldKind::BUTTON:
        break;
    }
}

}  // namespace

void DrawForm(const Rect &area, std::span<const Field> fields, FormState &state, float rowHeight, bool selection, const FormOptions &options)
{
    const Theme &theme = GetTheme();
    int count = static_cast<int>(fields.size());
    int selected = selection ? state.selected : -1;
    // A button draws its own highlight (lit), so the bar is left out on its row.
    bool bar = selected < 0 || selected >= count || fields[static_cast<size_t>(selected)].kind != FieldKind::BUTTON;
    ListView view = BeginList(area, count, rowHeight, selected, state.list, bar);
    float labelIndent = options.labelIndent.value_or(theme.hideSelectionChevron ? LABEL_INDENT_WITHOUT_CHEVRON : LABEL_INDENT);
    float labelShare = options.labelShare > 0 ? std::min(options.labelShare, LARGEST_LABEL_SHARE) : LABEL_SHARE;
    for (int index = 0; index < count; index++) {
        if (!IsRowVisible(view, index))
            continue;
        const Field &field = fields[static_cast<size_t>(index)];
        Rect row = ListRow(view, index);
        bool isSelected = index == selected;
        Rect control{row.x + row.w * labelShare, row.y, row.w * (1 - labelShare), row.h};
        if (field.kind == FieldKind::BUTTON) {
            // As wide as its label needs, the control's column at most.
            float height = row.h - 8;
            DrawBoxButton(Rect{control.x, row.y + 4, std::min(control.w, MeasureBoxButton(field.label, height)), height}, field.label, isSelected);
            continue;
        }
        Colour labelColour = !field.usable ? FadeColour(theme.dimText, 0.6f) : isSelected ? theme.accentPale : theme.text;
        DrawText(row.x + labelIndent, CentreIn(row, GetTextHeight()), field.label, labelColour);
        DrawFieldControl(field, row, control, isSelected, options);
    }
    EndList(view);
}

FormPress PressForm(std::span<const Field> fields, FormState &state, Button button)
{
    int count = static_cast<int>(fields.size());
    if (count == 0)
        return {};
    std::vector<bool> selectable;
    for (const Field &field : fields)
        selectable.push_back(IsSelectable(field));
    state.selected = StepSelection(selectable, std::clamp(state.selected, 0, count - 1), 0);
    if (state.selected < 0)
        return {};
    Direction direction = GetDirection(button);
    if (direction == Direction::UP || direction == Direction::DOWN) {
        int step = direction == Direction::UP ? -1 : 1;
        int next = StepSelection(selectable, state.selected, step);
        if (next == state.selected)
            return FormPress{step < 0 ? FormResult::PAST_START : FormResult::PAST_END, state.selected};
        state.selected = next;
        return FormPress{FormResult::NONE, state.selected};
    }
    const Field &field = fields[static_cast<size_t>(state.selected)];
    FormPress press{FormResult::NONE, state.selected};
    int step = direction == Direction::LEFT ? -1 : direction == Direction::RIGHT ? 1 : 0;
    bool a = button == Button::A;
    switch (field.kind) {
    case FieldKind::SWITCH:
        if (field.on != nullptr && (step != 0 || a)) {
            bool before = *field.on;
            *field.on = step < 0 ? false : step > 0 ? true : !*field.on;
            press.result = *field.on != before ? FormResult::CHANGED : FormResult::NONE;
        }
        break;
    case FieldKind::CHOICE:
        if (field.value != nullptr && !field.choices.empty() && (step != 0 || a)) {
            int choices = static_cast<int>(field.choices.size());
            int before = *field.value;
            *field.value = a ? (*field.value + 1) % choices : std::clamp(*field.value + step, 0, choices - 1);
            press.result = *field.value != before ? FormResult::CHANGED : FormResult::NONE;
        }
        break;
    case FieldKind::SLIDER:
        if (field.value != nullptr && step != 0) {
            int before = *field.value;
            *field.value = std::clamp(*field.value + step, field.minimum, field.maximum);
            press.result = *field.value != before ? FormResult::CHANGED : FormResult::NONE;
        }
        break;
    case FieldKind::TEXT:
    case FieldKind::BUTTON:
        if (a)
            press.result = FormResult::ACTIVATED;
        break;
    }
    return press;
}

}  // namespace xodk::ui
