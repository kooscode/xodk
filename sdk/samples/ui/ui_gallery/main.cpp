// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_gallery: every one of XODK's widgets (<xodk/ui/ui.hpp>) on one screen, in the plain theme: a status panel with
// lamps, sections, a divider and meters beside three tabs: WIDGETS (round buttons with letters and shapes, pills, radio
// buttons, choices, box buttons, progress bars), TREE (a tree view that opens and closes), DIALOGS (the four dialog
// kinds) and TEXT (a text box typed on the on-screen keyboard, a toast). Drawn on the canvas, read with gamepad button
// events; no SDL and no OpenGL.

#include <algorithm>
#include <cmath>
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

// What the gallery shows: the tab, each tab's selection, which folders are open, the dialog shown.
struct Gallery {
    Tab tab = Tab::WIDGETS;
    int widgetRow = 0;            // WIDGETS: the highlighted control (0, 1: radio buttons; 2: choices; 3, 4: box buttons)
    bool radioOn = true;
    int choice = 0;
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
};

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
    bool up = button == Button::DPAD_UP || button == Button::LEFT_STICK_UP;
    bool down = button == Button::DPAD_DOWN || button == Button::LEFT_STICK_DOWN;
    if (gallery.tab == Tab::WIDGETS) {
        if (up)
            gallery.widgetRow = std::max(0, gallery.widgetRow - 1);
        else if (down)
            gallery.widgetRow = std::min(4, gallery.widgetRow + 1);
        else if (button == Button::A && gallery.widgetRow <= 1)
            gallery.radioOn = gallery.widgetRow == 0;
        else if (button == Button::A && gallery.widgetRow == 2)
            gallery.choice = (gallery.choice + 1) % 3;
    } else if (gallery.tab == Tab::TREE) {
        std::vector<int> visible = VisibleEntries(gallery);
        if (up)
            gallery.treeSelected = std::max(0, gallery.treeSelected - 1);
        else if (down)
            gallery.treeSelected = std::min(static_cast<int>(visible.size()) - 1, gallery.treeSelected + 1);
        else if (button == Button::A) {
            int entry = visible[static_cast<size_t>(gallery.treeSelected)];
            if (ENTRIES[static_cast<size_t>(entry)].folder)
                gallery.open[static_cast<size_t>(entry)] = !gallery.open[static_cast<size_t>(entry)];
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
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "NETWORK", ui::Lamp::ON, {{"IP: 192.0.2.10", theme.text}});
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "DOWNLOAD", ui::Lamp::WAITING, {{"WAITING FOR SERVER", theme.warning}});
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SAVE", ui::Lamp::FAILED, {{"MEMORY UNIT FULL", theme.error}});
    panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "VOICE", ui::Lamp::OFF, {{"OFF", theme.dimText}});
    ui::DrawPanelDivider(panel);
    ui::DrawPanelSection(panel, "STORAGE");
    for (auto [drive, used] : {std::pair{"C", 0.35f}, std::pair{"E", 0.93f}}) {
        ui::DrawText(panel.x, panel.y, drive, theme.text);
        ui::DrawProgressBar(ui::Rect{panel.x + 14, panel.y, panel.width - 14, 7}, used, used > 0.9f);
        panel.y += 14;
    }
}

void DrawWidgetsTab(const Gallery &gallery, ui::Panel panel)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::DrawPanelSection(panel, "ROUND BUTTONS");
    float x = panel.x;
    for (Button button : {Button::A, Button::B, Button::X, Button::Y, Button::BLACK, Button::WHITE})
        x += ui::DrawButtonGlyph(x, panel.y, ui::GamepadGlyph(button)) + 8;
    x += 16;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::TRIANGLE, ui::MakeColour(0x2FB59A))) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::CIRCLE, ui::MakeColour(0xE5484D))) + 8;
    x += ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::CROSS, ui::MakeColour(0x5B8DEF))) + 8;
    ui::DrawButtonGlyph(x, panel.y, ui::ShapeGlyph(ui::ButtonShape::SQUARE, ui::MakeColour(0xD77FC6)));
    panel.y += 30;
    ui::DrawPanelSection(panel, "PILLS");
    x = panel.x;
    for (const char *name : {"LT", "RT", "START", "BACK"})
        x += ui::DrawButtonGlyph(x, panel.y, ui::PillGlyph(name)) + 8;
    panel.y += 30;
    ui::DrawPanelSection(panel, "RADIO BUTTONS AND CHOICES");
    x = ui::DrawRadio(panel.x + 4, panel.y + 4, "ON", gallery.radioOn, gallery.widgetRow == 0);
    ui::DrawRadio(x, panel.y + 4, "OFF", !gallery.radioOn, gallery.widgetRow == 1, true, false);
    ui::DrawChoices(panel.x + 200, panel.y - 4, {"LOW", "MEDIUM", "HIGH"}, gallery.choice, gallery.widgetRow == 2 ? gallery.choice : -1);
    panel.y += 34;
    ui::DrawPanelSection(panel, "BOX BUTTONS");
    float half = (panel.width - 10) / 2;
    ui::DrawBoxButton(ui::Rect{panel.x, panel.y, half, 28}, "APPLY", gallery.widgetRow == 3);
    ui::DrawBoxButton(ui::Rect{panel.x + half + 10, panel.y, half, 28}, "RESET", gallery.widgetRow == 4);
    panel.y += 40;
    ui::DrawPanelSection(panel, "PROGRESS");
    float progress = std::fmod(ui::GetTime() * 0.15f, 1.0f);
    ui::DrawProgressBar(ui::Rect{panel.x, panel.y, panel.width, 10}, progress);
    ui::DrawText(panel.x, panel.y + 16, "COPYING SAVE " + std::to_string(static_cast<int>(progress * 100)) + "%", theme.dimText);
}

void DrawTreeTab(Gallery &gallery, ui::Panel panel)
{
    std::vector<ui::TreeNode> nodes;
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
    ui::DrawTree(ui::Rect{panel.x + 8, panel.y + 4, panel.width - 4, panel.bottom - panel.y - 8}, nodes, gallery.treeSelected, gallery.tree);
}

void DrawDialogsTab(const Gallery &gallery, ui::Panel panel)
{
    ui::Dialog dialog;
    switch (gallery.dialog) {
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
    ui::DrawDialog(panel.rect, dialog);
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
    if (gallery.tab == Tab::WIDGETS)
        DrawWidgetsTab(gallery, panel);
    else if (gallery.tab == Tab::TREE)
        DrawTreeTab(gallery, panel);
    else if (gallery.tab == Tab::DIALOGS)
        DrawDialogsTab(gallery, panel);
    else
        DrawTextTab(gallery, panel);
    std::vector<ui::Hint> hints{{ui::PillGlyph("LT RT"), "TABS"}, {ui::PillGlyph("UP DOWN"), "MOVE"}, {ui::GamepadGlyph(Button::A), "SELECT"},
                                {ui::GamepadGlyph(Button::BACK), "QUIT"}};
    if (gallery.typing) {
        hints = ui::GetKeyboardHints(gallery.keyboard);
        hints.push_back({ui::PillGlyph("LT RT"), "CARET"});
    }
    ui::DrawHints(30, HINTS_Y, hints);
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
