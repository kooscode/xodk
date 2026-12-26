// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_gallery: every one of XODK's widgets (<xodk/ui/ui.hpp>) on one screen, in the plain theme: a status panel with
// lamps, sections, a divider and meters beside three tabs: WIDGETS (round buttons with letters and shapes, pills, arrow
// pills, switches, a selector, radio buttons, choices, box buttons, progress bars and a slider, in a scroll view, the
// focus moved between them by where they lie), TREE (a tree view that opens and closes), DIALOGS (the four dialog
// kinds) and TEXT (a text box typed on the on-screen keyboard, a toast). X switches the theme's flat shading (with its
// glow off) and Y its text shadows, to see every widget both ways. Drawn on the canvas, read with gamepad button events;
// no SDL and no OpenGL.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include <xodk.hpp>

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;
constexpr float HINTS_Y = HEIGHT - 32;

enum class Tab : uint8_t {
    WIDGETS,
    TREE,
    DIALOGS,
    TEXT,
};
constexpr int TAB_COUNT = 4;

// A folder or a file of the TREE tab's example tree.
struct Entry {
    int depth;
    std::string name;
    bool folder;
    std::string info;
};

const std::vector<Entry> ENTRIES = {
    {0, "E:\\TITLES", true, "3 TITLES"}, {1, "Racing", true, ""},        {2, "default.xbe", false, "1.2 MB"}, {2, "media", true, ""},
    {1, "Puzzle", true, ""},             {2, "default.xbe", false, "640 KB"}, {1, "Tools", true, ""},         {2, "default.xbe", false, "96 KB"},
};

// WIDGETS: the controls that take the focus, in the order of their rectangles; the D-pad moves it to the nearest one
// that way (ui::PressFocus).
enum class WidgetFocus : uint8_t {
    SELECTOR,
    RADIO_ON,
    RADIO_OFF,
    CHOICES,
    APPLY,
    RESET,
    SLIDER,
};
constexpr size_t WIDGET_FOCUS_COUNT = 7;
constexpr int SELECTOR_VALUES = 8;

// What the gallery shows: the tab, each tab's selection, which folders are open, the dialog shown.
struct Gallery {
    Tab tab = Tab::WIDGETS;
    WidgetFocus focus = WidgetFocus::RADIO_ON;          // WIDGETS: the focused control
    std::array<ui::Rect, WIDGET_FOCUS_COUNT> targets{}; // WIDGETS: where each focusable control was last drawn
    bool radioOn = true;
    int choice = 0;
    int selector = 2;              // WIDGETS: the selector's value, 1 to SELECTOR_VALUES
    int slider = 6;                // WIDGETS: the slider's value, in tenths
    ui::ScrollState widgetsScroll; // WIDGETS: the tab's contents scroll to keep the highlighted control in view
    float widgetsHeight = 0;       // WIDGETS: how tall its contents were last drawn
    std::vector<bool> open = std::vector<bool>(ENTRIES.size(), true);
    int treeSelected = 0;          // the selected row of the visible tree
    int dialog = 0;                // DIALOGS: the dialog kind shown
    ui::TextBoxState name{"", 0, 24};  // TEXT: the name typed
    bool typing = false;           // the keyboard is open
    ui::KeyboardState keyboard;
    ui::Toast toast;
    bool running = true;
    ui::TabsState tabs;
    ui::ListState tree;
    std::vector<ui::TreeNode> treeNodes; // the tree's rows, made again only when a folder opens or closes
    bool treeChanged = true;
    bool flat = false;        // the theme's flatShading, with its glow off
    bool textShadows = false; // the theme's textShadows
};

// The plain theme with the gallery's two switches.
void ApplyTheme(const Gallery &gallery)
{
    ui::Theme theme = ui::PlainTheme();
    theme.flatShading = gallery.flat;
    theme.glow = gallery.flat ? 0.0f : 1.0f;
    theme.textShadows = gallery.textShadows;
    ui::SetTheme(theme);
}

// The tree's rows as shown: an entry is shown while every folder above it is open.
std::vector<int> VisibleEntries(const Gallery &gallery)
{
    std::vector<int> visible;
    int hiddenBelow = -1;
    for (int index = 0; index < static_cast<int>(ENTRIES.size()); index++) {
        const Entry &entry = ENTRIES[static_cast<size_t>(index)];
        if (hiddenBelow >= 0 && entry.depth > hiddenBelow)
            continue;
        hiddenBelow = -1;
        visible.push_back(index);
        if (entry.folder && !gallery.open[static_cast<size_t>(index)])
            hiddenBelow = entry.depth;
    }
    return visible;
}

void Press(Gallery &gallery, Button button)
{
    // While the keyboard is open, every button is its own.
    if (gallery.typing) {
        ui::KeyboardResult result = ui::PressKeyboard(gallery.keyboard, gallery.name, button);
        if (result == ui::KeyboardResult::ENTER)
            ui::ShowToast(gallery.toast, "SAVED AS " + ui::UpperCase(gallery.name.text));
        if (result != ui::KeyboardResult::NONE)
            gallery.typing = false;
        return;
    }
    if (button == Button::LEFT_TRIGGER || button == Button::RIGHT_TRIGGER) {
        int step = button == Button::LEFT_TRIGGER ? TAB_COUNT - 1 : 1;
        gallery.tab = static_cast<Tab>((static_cast<int>(gallery.tab) + step) % TAB_COUNT);
        return;
    }
    if (button == Button::BACK) {
        gallery.running = false;
        return;
    }
    if (button == Button::X || button == Button::Y) {
        if (button == Button::X)
            gallery.flat = !gallery.flat;
        else
            gallery.textShadows = !gallery.textShadows;
        ApplyTheme(gallery);
        return;
    }
    bool up = button == Button::DPAD_UP || button == Button::LEFT_STICK_UP;
    bool down = button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN;
    if (gallery.tab == Tab::WIDGETS) {
        // Left and right change the slider and the selector while they have the focus; else the D-pad moves it.
        ui::Direction direction = ui::GetDirection(button);
        bool sideways = direction == ui::Direction::LEFT || direction == ui::Direction::RIGHT;
        int step = direction == ui::Direction::LEFT ? -1 : 1;
        if (sideways && gallery.focus == WidgetFocus::SLIDER)
            gallery.slider = std::clamp(gallery.slider + step, 0, 10);
        else if (sideways && gallery.focus == WidgetFocus::SELECTOR)
            gallery.selector = std::clamp(gallery.selector + step, 1, SELECTOR_VALUES);
        else if (direction != ui::Direction::NONE)
            gallery.focus = static_cast<WidgetFocus>(ui::PressFocus(gallery.targets, static_cast<int>(gallery.focus), button));
        else if (button == Button::A && (gallery.focus == WidgetFocus::RADIO_ON || gallery.focus == WidgetFocus::RADIO_OFF))
            gallery.radioOn = gallery.focus == WidgetFocus::RADIO_ON;
        else if (button == Button::A && gallery.focus == WidgetFocus::CHOICES)
            gallery.choice = (gallery.choice + 1) % 3;
    } else if (gallery.tab == Tab::TREE) {
        std::vector<int> visible = VisibleEntries(gallery);
        if (up)
            gallery.treeSelected = std::max(0, gallery.treeSelected - 1);
        else if (down)
            gallery.treeSelected = std::min(static_cast<int>(visible.size()) - 1, gallery.treeSelected + 1);
        else if (button == Button::A) {
            int entry = visible[static_cast<size_t>(gallery.treeSelected)];
            if (ENTRIES[static_cast<size_t>(entry)].folder) {
                gallery.open[static_cast<size_t>(entry)] = !gallery.open[static_cast<size_t>(entry)];
                gallery.treeChanged = true;
            }
        }
    } else if (gallery.tab == Tab::DIALOGS && (button == Button::A || button == Button::B)) {
        gallery.dialog = (gallery.dialog + 1) % 4;
    } else if (gallery.tab == Tab::TEXT && button == Button::A) {
        gallery.typing = true;
        ui::OpenKeyboard(gallery.keyboard, ui::KeyboardLayout::TEXT, gallery.name.text.empty());
    }
}

// The status panel at the left: a heading, four lamps in their states, a divider and two meters.
void DrawStatusPanel()
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(ui::Rect{20, 96, 240, 340});
    ui::DrawPanelHeading(panel, "STATUS");
    // Status lines hold their words as strings: lines that do not change are made once, not every frame.
    static const std::vector<ui::StatusLine> network{{"IP: 192.0.2.10", theme.text}};
    static const std::vector<ui::StatusLine> download{{"WAITING FOR SERVER", theme.warning}};
    static const std::vector<ui::StatusLine> save{{"MEMORY UNIT FULL", theme.error}};
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "NETWORK", ui::Lamp::ON, network);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "DOWNLOAD", ui::Lamp::WAITING, download);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SAVE", ui::Lamp::FAILED, save);
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "VOICE", ui::Lamp::OFF, {{"OFF", theme.dimText}});
    ui::DrawPanelDivider(panel);
    ui::DrawPanelSection(panel, "STORAGE");
    for (auto [drive, used] : {std::pair{"C", 0.35f}, std::pair{"E", 0.93f}}) {
        ui::DrawText(panel.x, panel.y, drive, theme.text);
        ui::DrawProgressBar(ui::Rect{panel.x + 14, panel.y, panel.width - 14, 7}, used, used > 0.9f);
        panel.y += 14;
    }
}

// The tab's contents in a scroll view: drawn at their own coordinates from the view's top, scrolled to keep the
// highlighted control's section in view.
void DrawWidgetsTab(Gallery &gallery, ui::Panel panel)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    ui::ScrollView view = ui::BeginScroll(area, gallery.widgetsHeight, gallery.widgetsScroll);
    panel.x = view.content.x;
    panel.width = view.content.w;
    auto focused = [&gallery](WidgetFocus control) {
        return gallery.focus == control;
    };
    auto target = [&gallery](WidgetFocus control) -> ui::Rect & {
        return gallery.targets[static_cast<size_t>(control)];
    };
    ui::DrawPanelSection(panel, "ROUND BUTTONS");
    float x = panel.x;
    for (Button button : {Button::A, Button::B, Button::X, Button::Y, Button::BLACK, Button::WHITE})
        x += ui::DrawButtonGlyph(x, panel.y, ui::GamepadGlyph(button)) + 8;
    x += 16;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::TRIANGLE, ui::MakeColour(0x2FB59A))) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::CIRCLE, ui::MakeColour(0xE5484D))) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::CROSS, ui::MakeColour(0x5B8DEF))) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::SQUARE, ui::MakeColour(0xD77FC6))) + 24;
    // A player's transport controls, as pills.
    for (ui::ButtonShape media : {ui::ButtonShape::PREVIOUS, ui::ButtonShape::REWIND, ui::ButtonShape::PLAY, ui::ButtonShape::PAUSE, ui::ButtonShape::STOP,
                                  ui::ButtonShape::FAST_FORWARD, ui::ButtonShape::NEXT, ui::ButtonShape::REPEAT})
        x += ui::DrawButtonGlyph(x, panel.y, ui::MediaGlyph(media)) + 6;
    panel.y += 30;
    ui::DrawPanelSection(panel, "PILLS, SWITCHES AND SELECTORS");
    x = panel.x;
    for (const char *name : {"LT", "RT", "START", "BACK"})
        x += ui::DrawButtonGlyph(x, panel.y, ui::PillGlyph(name)) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ArrowGlyph(ui::ButtonShape::LEFT_RIGHT)) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ArrowGlyph(ui::ButtonShape::UP_DOWN)) + 24;
    x += ui::DrawSwitch(x, panel.y + 4, true) + 10;
    x += ui::DrawSwitch(x, panel.y + 4, false) + 24;
    // The selector has no highlight of its own: the focus ring shows it has the focus.
    std::string value = std::to_string(gallery.selector) + " OF " + std::to_string(SELECTOR_VALUES);
    target(WidgetFocus::SELECTOR) = ui::Rect{x, panel.y + 1, ui::MeasureSelector(value), ui::GetSelectorHeight()};
    if (focused(WidgetFocus::SELECTOR))
        ui::DrawFocusRing(target(WidgetFocus::SELECTOR), ui::GetSelectorHeight() / 2);
    ui::DrawSelector(x, panel.y + 1, value, gallery.selector > 1, gallery.selector < SELECTOR_VALUES);
    panel.y += 30;
    ui::DrawPanelSection(panel, "RADIO BUTTONS AND CHOICES");
    float radioX = panel.x + 4;
    x = ui::DrawRadio(radioX, panel.y + 4, "ON", gallery.radioOn, focused(WidgetFocus::RADIO_ON));
    target(WidgetFocus::RADIO_ON) = ui::Rect{radioX, panel.y, x - radioX, 20};
    float offX = ui::DrawRadio(x, panel.y + 4, "OFF", !gallery.radioOn, focused(WidgetFocus::RADIO_OFF), true, false);
    target(WidgetFocus::RADIO_OFF) = ui::Rect{x, panel.y, offX - x, 20};
    int highlightedChoice = focused(WidgetFocus::CHOICES) ? gallery.choice : -1;
    float choicesEnd = ui::DrawChoices(panel.x + 200, panel.y - 4, {"LOW", "MEDIUM", "HIGH"}, gallery.choice, highlightedChoice);
    target(WidgetFocus::CHOICES) = ui::Rect{panel.x + 200, panel.y - 4, choicesEnd - panel.x - 200, 24};
    panel.y += 34;
    ui::DrawPanelSection(panel, "BOX BUTTONS");
    float half = (panel.width - 10) / 2;
    target(WidgetFocus::APPLY) = ui::Rect{panel.x, panel.y, half, 28};
    target(WidgetFocus::RESET) = ui::Rect{panel.x + half + 10, panel.y, half, 28};
    ui::DrawBoxButton(target(WidgetFocus::APPLY), "APPLY", focused(WidgetFocus::APPLY));
    ui::DrawBoxButton(target(WidgetFocus::RESET), "RESET", focused(WidgetFocus::RESET));
    panel.y += 40;
    ui::DrawPanelSection(panel, "PROGRESS");
    float progress = std::fmod(ui::GetTime() * 0.15f, 1.0f);
    ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 10}, progress);
    std::array<char, 32> copying{};
    std::snprintf(copying.data(), copying.size(), "COPYING SAVE %d%%", static_cast<int>(progress * 100));
    ui::DrawText(panel.x, panel.y + 16, copying.data(), theme.dimText);
    ui::DrawSweepBar(ui::Rect{panel.x + 180, panel.y + 17, panel.width - 290, 6});
    ui::DrawSpinner(panel.x + panel.width - 80, panel.y + 20, 5, theme.accentLight);
    ui::DrawText(panel.x + panel.width - 68, panel.y + 16, "WORKING", theme.dimText);
    panel.y += 34;
    ui::DrawPanelSection(panel, "SLIDERS");
    target(WidgetFocus::SLIDER) = ui::Rect{panel.x, panel.y, panel.width - 60, 12};
    ui::DrawSlider(target(WidgetFocus::SLIDER), static_cast<float>(gallery.slider) / 10, focused(WidgetFocus::SLIDER));
    ui::DrawText(panel.x + panel.width - 40, panel.y + 2, std::to_string(gallery.slider * 10) + "%", theme.text);
    panel.y += 24;
    ui::EndScroll(view);
    gallery.widgetsHeight = panel.y - view.content.y;
    // The focused control and its section heading in view.
    constexpr float SECTION_ROOM = 18;
    const ui::Rect &shown = target(gallery.focus);
    ui::ScrollToShow(gallery.widgetsScroll, shown.y - view.content.y - SECTION_ROOM, SECTION_ROOM + shown.h, area.h);
}

// The tree's rows from the entries shown, made when they change rather than every frame.
void MakeTreeNodes(Gallery &gallery)
{
    std::vector<ui::TreeNode> &nodes = gallery.treeNodes;
    nodes.clear();
    for (int index : VisibleEntries(gallery)) {
        const Entry &entry = ENTRIES[static_cast<size_t>(index)];
        ui::TreeNode node;
        node.depth = entry.depth;
        node.label = entry.folder ? entry.name : ui::UpperCase(entry.name);
        node.icon = entry.folder ? ui::TreeIcon::FOLDER : ui::TreeIcon::FILE;
        node.expandable = entry.folder;
        node.open = gallery.open[static_cast<size_t>(index)];
        node.labelScale = entry.folder && entry.depth == 1 ? 1.5f : 1.0f;
        node.highlighted = entry.depth == 0;
        node.note = entry.depth == 0 ? "(MAIN)" : "";
        node.info = entry.info;
        node.infoInAccent = !entry.folder;
        nodes.push_back(node);
    }
}

void DrawTreeTab(Gallery &gallery, ui::Panel panel)
{
    if (gallery.treeChanged) {
        MakeTreeNodes(gallery);
        gallery.treeChanged = false;
    }
    ui::DrawTree(ui::Rect{panel.x + 8, panel.y + 4, panel.width - 4, panel.bottom - panel.y - 8}, gallery.treeNodes, gallery.treeSelected, gallery.tree);
}

// The four dialogs the tab steps through, made once: a dialog holds its words as strings.
ui::Dialog MakeGalleryDialog(int kind)
{
    ui::Dialog dialog;
    switch (kind) {
    case 0:
        dialog.kind = ui::DialogKind::QUESTION;
        dialog.title = "SAVE YOUR PROGRESS?";
        break;
    case 1:
        dialog.kind = ui::DialogKind::NOTICE;
        dialog.title = "SETTINGS SAVED";
        break;
    case 2:
        dialog.kind = ui::DialogKind::WAIT;
        dialog.title = "LOADING LEVEL";
        dialog.body = "PLEASE WAIT";
        break;
    default:
        dialog.kind = ui::DialogKind::WARNING;
        dialog.title = "DELETE SAVE?";
        dialog.detail = "SLOT 2, 12 KB";
        dialog.alert = "THIS CANNOT BE UNDONE.";
        break;
    }
    return dialog;
}

void DrawDialogsTab(const Gallery &gallery, ui::Panel panel)
{
    static const std::array<ui::Dialog, 4> dialogs{MakeGalleryDialog(0), MakeGalleryDialog(1), MakeGalleryDialog(2), MakeGalleryDialog(3)};
    ui::DrawDialog(panel.rect, dialogs[static_cast<size_t>(gallery.dialog)]);
}

void DrawTextTab(const Gallery &gallery, ui::Panel panel)
{
    ui::DrawPanelSection(panel, "TEXT BOX");
    ui::DrawText(panel.x, panel.y + 7, "NAME", ui::GetTheme().dimText);
    ui::DrawTextBox(ui::Rect{panel.x + 48, panel.y, 260, 22}, gallery.name, gallery.typing, "PRESS A TO TYPE");
    panel.y += 34;
    if (gallery.typing)
        ui::DrawKeyboard(ui::PlaceKeyboard(gallery.keyboard, ui::Rect{panel.x, panel.y, panel.width, 0}, panel.y, false), gallery.keyboard, false);
    ui::DrawToast(gallery.toast, panel.rect.x + panel.rect.w / 2, panel.bottom - 34);
}

void Draw(Gallery &gallery)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    ui::DrawGlowingText((WIDTH - ui::MeasureText("XODK WIDGETS", 3)) / 2, 30, "XODK WIDGETS", theme.accentPale, theme.accent, 3);
    ui::DrawText((WIDTH - ui::MeasureText("<xodk/ui/ui.hpp>")) / 2, 64, "<xodk/ui/ui.hpp>", theme.dimText);
    DrawStatusPanel();
    ui::Panel panel = ui::DrawTabs(ui::Rect{276, 96, WIDTH - 296, 340}, {"WIDGETS", "TREE", "DIALOGS", "TEXT"}, static_cast<int>(gallery.tab),
                                   gallery.tabs);
    {
        // A new tab's contents slide in from the side of the tab before, inside the panel.
        ui::ClipScope clip(panel.rect);
        ui::OffsetScope slide(ui::GetTabSlide(gallery.tabs), 0);
        if (gallery.tab == Tab::WIDGETS)
            DrawWidgetsTab(gallery, panel);
        else if (gallery.tab == Tab::TREE)
            DrawTreeTab(gallery, panel);
        else if (gallery.tab == Tab::DIALOGS)
            DrawDialogsTab(gallery, panel);
        else
            DrawTextTab(gallery, panel);
    }
    if (gallery.typing) {
        static std::vector<ui::Hint> hints;
        ui::GetKeyboardHints(gallery.keyboard, hints);
        hints.push_back({ui::PillGlyph("LT RT"), "CARET"});
        ui::DrawHints(30, HINTS_Y, hints);
    } else {
        ui::DrawHints(30, HINTS_Y, {{ui::PillGlyph("LT RT"), "TABS"}, {ui::PillGlyph("UP DOWN"), "MOVE"}, {ui::GamepadGlyph(Button::A), "SELECT"},
                                    {ui::GamepadGlyph(Button::X), gallery.flat ? "SHADED" : "FLAT"},
                                    {ui::GamepadGlyph(Button::Y), gallery.textShadows ? "NO SHADOWS" : "SHADOWS"},
                                    {ui::GamepadGlyph(Button::BACK), "QUIT"}});
    }
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open())
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Gallery gallery;
    while (gallery.running) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed)
                Press(gallery, event.button);
        }
        Draw(gallery);
    }
    ui::Close();
    return 0;
}
