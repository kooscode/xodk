// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// ui_skin: XODK's widgets in a title's own look. The theme names a function (Theme::drawSurface) that draws panels as
// riveted steel plates with cut corners, buttons as bevelled plates and the selected button and the list's selection
// bar with rolling embers; the widgets keep their layout, labels and input. The lettering is a bitmap font
// (canvas::LoadBitmapFont) read from a DDS picture and kept compressed on the GPU, loaded once more with a wider gap
// for the buttons; the embers are a noise picture compressed at start (canvas::CreateCompressedTexture) and set to
// repeat (canvas::SetTextureWrap), scrolled through DrawGeometry's texture coordinates.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <xodk.hpp>

#include "lettering.hpp"

namespace {

namespace canvas = xodk::graphics::canvas;
namespace gamepad = xodk::input::gamepad;
namespace image = xodk::graphics::image;
namespace ui = xodk::ui;
using gamepad::Button;

// The logical screen: 854 x 480 units, stretched over 720p or 480p.
constexpr float WIDTH = 854;
constexpr float HEIGHT = 480;

constexpr const char *LETTERING_PATH = "D:\\assets\\lettering.dds";

// The lettering's sizes in canvas units, and the gaps between glyphs in the picture's texels.
constexpr float TEXT_SIZE = 16;
constexpr float BUTTON_SIZE = 20;
constexpr float TITLE_SIZE = 48;
constexpr int TEXT_GAP = 2;
constexpr int BUTTON_GAP = 9;

// The ember noise: a square picture that tiles, and how many canvas units one copy of it covers.
constexpr uint32_t NOISE_SIZE = 64;
constexpr float NOISE_UNITS = 150;

const std::vector<std::string> MENU = {"NEW RUN", "ARMOURY", "OPTIONS", "QUIT"};
const std::vector<std::string> ARMOURY = {"RIVET GUN", "ARC WELDER", "FURNACE LANCE", "SLAG CANNON", "CHAIN HOIST", "ANVIL"};

// What the skin draws with.
struct Skin {
    canvas::Texture *noise = nullptr;
    ui::Font text{};
    ui::Font buttons{};
    ui::Font title{};
};

// What the screen shows: the menu and the list, and which of them the pad moves in.
struct Screen {
    ui::MenuState menu;
    int item = 0;
    bool inList = false;
    ui::ListState list;
};

// --- The pictures

// Noise that tiles: random values on a grid that wraps round, smoothed between its points, two sizes added.
image::Image MakeNoise()
{
    constexpr uint32_t GRID = 8;
    std::array<float, GRID * GRID> grid{};
    uint32_t seed = 0x2545F491;
    for (float &value : grid) {
        seed = seed * 1664525 + 1013904223;
        value = static_cast<float>(seed >> 8) / static_cast<float>(1 << 24);
    }
    auto sample = [&](float x, float y) {
        auto cellX = static_cast<uint32_t>(x);
        auto cellY = static_cast<uint32_t>(y);
        float alongX = ui::SmoothStep(x - static_cast<float>(cellX));
        float alongY = ui::SmoothStep(y - static_cast<float>(cellY));
        auto at = [&](uint32_t column, uint32_t row) {
            return grid[(row % GRID) * GRID + column % GRID];
        };
        float top = at(cellX, cellY) + (at(cellX + 1, cellY) - at(cellX, cellY)) * alongX;
        float bottom = at(cellX, cellY + 1) + (at(cellX + 1, cellY + 1) - at(cellX, cellY + 1)) * alongX;
        return top + (bottom - top) * alongY;
    };
    image::Image noise{NOISE_SIZE, NOISE_SIZE, std::vector<uint32_t>(NOISE_SIZE * NOISE_SIZE)};
    for (uint32_t row = 0; row < NOISE_SIZE; row++) {
        for (uint32_t column = 0; column < NOISE_SIZE; column++) {
            float x = static_cast<float>(column) * GRID / NOISE_SIZE;
            float y = static_cast<float>(row) * GRID / NOISE_SIZE;
            float value = 0.65f * sample(x, y) + 0.35f * sample(x * 2, y * 2);
            auto grey = static_cast<uint32_t>(255.0f * value * value);
            noise.pixels[row * NOISE_SIZE + column] = 0xFF000000 | (grey << 16) | (grey << 8) | grey;
        }
    }
    return noise;
}

// The lettering as a font size units tall, with gap texels between its glyphs. Lower-case letters take the capitals'
// glyphs: the picture has capitals only.
std::optional<ui::Font> LoadLettering(const image::CompressedImage &picture, float size, int gap)
{
    std::array<canvas::BitmapGlyph, 96> glyphs{};
    std::copy(std::begin(LETTERING_GLYPHS), std::end(LETTERING_GLYPHS), glyphs.begin());
    for (size_t letter = 'a'; letter <= 'z'; letter++)
        glyphs[letter - LETTERING_FIRST_CHARACTER] = glyphs[letter - 'a' + 'A' - LETTERING_FIRST_CHARACTER];
    canvas::BitmapFont lettering{};
    lettering.compressedPicture = &picture;
    lettering.glyphs = glyphs.data();
    lettering.glyphCount = static_cast<int>(glyphs.size());
    lettering.firstCharacter = LETTERING_FIRST_CHARACTER;
    lettering.glyphHeight = LETTERING_GLYPH_HEIGHT;
    lettering.gap = gap;
    lettering.spaceWidth = 10;
    return canvas::LoadBitmapFont(lettering, size);
}

bool LoadSkin(Skin &skin)
{
    image::CompressedImage lettering;
    if (image::LoadDDS(LETTERING_PATH, &lettering) != image::LoadResult::SUCCESS)
        return false;
    std::optional<ui::Font> text = LoadLettering(lettering, TEXT_SIZE, TEXT_GAP);
    std::optional<ui::Font> buttons = LoadLettering(lettering, BUTTON_SIZE, BUTTON_GAP);
    std::optional<ui::Font> title = LoadLettering(lettering, TITLE_SIZE, BUTTON_GAP);
    image::CompressedImage noise;
    if (!text || !buttons || !title)
        return false;
    if (!image::Compress(MakeNoise(), image::CompressedFormat::DXT1, image::Mipmaps::ALL, image::CompressionQuality::BEST, &noise))
        return false;
    skin.text = *text;
    skin.buttons = *buttons;
    skin.title = *title;
    skin.noise = canvas::CreateCompressedTexture(noise);
    return skin.noise != nullptr && canvas::SetTextureWrap(skin.noise, canvas::Wrap::REPEAT);
}

// --- The surfaces

// The corners of area with each corner cut by cut units, clockwise from the top left.
std::array<ui::Point, 8> CutCorners(const ui::Rect &area, float cut)
{
    float right = area.x + area.w;
    float foot = area.y + area.h;
    return {{{area.x + cut, area.y}, {right - cut, area.y}, {right, area.y + cut}, {right, foot - cut},
             {right - cut, foot}, {area.x + cut, foot}, {area.x, foot - cut}, {area.x, area.y + cut}}};
}

// The body of a plate drawn in rect: what is inside its edge, two units wide.
ui::Rect BodyOf(const ui::Rect &rect)
{
    return ui::Rect{rect.x + 2, rect.y + 2, rect.w - 4, rect.h - 4};
}

// A plate with its corners cut by cut units: an edge two units wide round a body, each shaded down.
void DrawPlate(const ui::Rect &rect, float cut, ui::Colour edgeTop, ui::Colour edgeBottom, ui::Colour bodyTop, ui::Colour bodyBottom)
{
    // The edge is a band round the body, not a plate under it, so a body that is partly transparent shows what is behind.
    std::array<ui::Point, 8> outer = CutCorners(rect, cut);
    std::array<ui::Point, 8> inner = CutCorners(BodyOf(rect), cut - 1);
    ui::FillBand(outer, inner, ui::MixColours(edgeTop, edgeBottom, 0.5f));
    // The top edge catches the light.
    ui::FillDown(ui::Rect{rect.x + cut, rect.y, rect.w - 2 * cut, 2}, edgeTop, edgeTop);
    ui::FillPolygon(inner, bodyTop, bodyBottom);
}

void DrawRivet(float x, float y)
{
    ui::FillCircle(x, y, 3.5f, ui::MakeColour(0x15110E));
    ui::FillCircle(x, y, 2.5f, ui::MakeColour(0x6E655C));
    ui::FillCircle(x - 0.8f, y - 0.8f, 1.0f, ui::MakeColour(0xC9BEB0));
}

// Embers inside shape (a convex outline between the heights top and foot): the noise twice, at two sizes and speeds,
// rising and added to what is there, at strength at the foot and topShare of it at the top.
void DrawEmbers(const Skin &skin, std::span<const ui::Point> shape, float top, float foot, float strength, float topShare = 0.25f)
{
    constexpr size_t MOST_POINTS = 8;
    if (shape.size() < 3 || shape.size() > MOST_POINTS)
        return;
    float time = ui::GetTime();
    // A fan of triangles from the first point.
    std::array<int, (MOST_POINTS - 2) * 3> indexes{};
    for (size_t triangle = 0; triangle + 2 < shape.size(); triangle++) {
        indexes[triangle * 3] = 0;
        indexes[triangle * 3 + 1] = static_cast<int>(triangle + 1);
        indexes[triangle * 3 + 2] = static_cast<int>(triangle + 2);
    }
    struct Layer {
        float size;
        float drift;
        float rise;
        ui::Colour colour;
    };
    const Layer layers[] = {{NOISE_UNITS, 0.05f, 0.22f, ui::MakeColour(0xFF5A14)}, {NOISE_UNITS * 0.55f, -0.08f, 0.37f, ui::MakeColour(0xFFB43C)}};
    for (const Layer &layer : layers) {
        std::array<canvas::Vertex, MOST_POINTS> corners{};
        for (size_t point = 0; point < shape.size(); point++) {
            float down = std::clamp((shape[point].y - top) / (foot - top), 0.0f, 1.0f);
            ui::Colour colour = ui::FadeColour(layer.colour, strength * (topShare + (1 - topShare) * down));
            ui::Point coordinate{shape[point].x / layer.size + time * layer.drift, shape[point].y / layer.size + time * layer.rise};
            corners[point] = canvas::Vertex{shape[point], colour, coordinate};
        }
        canvas::DrawGeometry(skin.noise, corners.data(), static_cast<int>(shape.size()), indexes.data(), static_cast<int>(shape.size() - 2) * 3,
                             canvas::Blend::ADD);
    }
}

// Embers over the whole of area.
void DrawEmbers(const Skin &skin, const ui::Rect &area, float strength, float topShare = 0.25f)
{
    const ui::Point corners[4] = {{area.x, area.y}, {area.x + area.w, area.y}, {area.x + area.w, area.y + area.h}, {area.x, area.y + area.h}};
    DrawEmbers(skin, corners, area.y, area.y + area.h, strength, topShare);
}

// The theme's surfaces: panels, dialogs, buttons and the selection bar are the skin's; tabs and keys stay the theme's.
bool DrawSurface(const ui::Rect *rect, float, ui::Surface surface, ui::SurfaceState state, void *context)
{
    const Skin &skin = *static_cast<const Skin *>(context);
    const ui::Rect &area = *rect;
    float pulse = 0.8f + 0.2f * std::sin(ui::GetTime() * 4);
    switch (surface) {
    case ui::Surface::PANEL:
    case ui::Surface::DIALOG:
        DrawPlate(area, 16, ui::MakeColour(0x8A8178), ui::MakeColour(0x2B2622), ui::MakeColour(0x2A2826, 0.8f), ui::MakeColour(0x12100F, 0.8f));
        for (float x : {area.x + 22, area.x + area.w - 22}) {
            for (float y : {area.y + 10, area.y + area.h - 10})
                DrawRivet(x, y);
        }
        return true;
    case ui::Surface::BUTTON:
        if (state == ui::SurfaceState::NORMAL) {
            DrawPlate(area, 10, ui::MakeColour(0x9A9186), ui::MakeColour(0x5A534B), ui::MakeColour(0x3F3A36), ui::MakeColour(0x24201D));
        } else {
            // The fire fills the plate's body to its edge, over a red that keeps it from going dark between flames.
            ui::DrawGlow(area, 10, ui::MakeColour(0xFF6A1A, 0.35f * pulse), 14);
            // The glow goes on under the cut corners, which the plate leaves open.
            ui::FillRounded(area, 10, ui::MakeColour(0xFF6A1A, 0.35f * pulse), ui::MakeColour(0xFF6A1A, 0.35f * pulse), ui::Blend::ADD);
            DrawPlate(area, 10, ui::MakeColour(0xFFD37A), ui::MakeColour(0xF0601A), ui::MakeColour(0x9A2E08), ui::MakeColour(0x5A1604));
            ui::Rect body = BodyOf(area);
            DrawEmbers(skin, CutCorners(body, 9), body.y, body.y + body.h, pulse, 0.45f);
            return true;
        }
        DrawRivet(area.x + 12, area.y + area.h / 2);
        DrawRivet(area.x + area.w - 12, area.y + area.h / 2);
        return true;
    case ui::Surface::SELECTION_BAR:
        ui::FillAcross(area, ui::MakeColour(0xFF6A1A, 0.45f * pulse), ui::MakeColour(0xFF6A1A, 0), ui::Blend::ADD);
        DrawEmbers(skin, ui::Rect{area.x, area.y, area.w * 0.6f, area.h}, 0.6f);
        ui::FillDown(ui::Rect{area.x, area.y, 3, area.h}, ui::MakeColour(0xFFD36A), ui::MakeColour(0xFF6A1A));
        return true;
    default:
        return false;
    }
}

// The plain theme in steel and ember, with the skin's surfaces and lettering.
ui::Theme MakeTheme(Skin &skin)
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = ui::MakeColour(0xFF6A1A);
    theme.accentLight = ui::MakeColour(0xFFB45A);
    theme.accentPale = ui::MakeColour(0xFFE9C4);
    theme.accentDark = ui::MakeColour(0x7A2A08);
    theme.accentDeep = ui::MakeColour(0x2A0C03);
    theme.text = ui::MakeColour(0xD8CDB4);
    theme.dimText = ui::MakeColour(0x8C8378);
    theme.headingPlate = ui::MakeColour(0x1B1816);
    theme.backgroundTop = ui::MakeColour(0x1A1310);
    theme.backgroundBottom = ui::MakeColour(0x050302);
    theme.capitals = true;
    theme.font = skin.text;
    theme.menuTextScale = 1;
    theme.drawSurface = DrawSurface;
    theme.drawSurfaceContext = &skin;
    theme.ownButtonFont = true;
    theme.buttonFont = skin.buttons;
    theme.buttonText = ui::MakeColour(0xD8CDB4);
    theme.litButtonText = ui::MakeColour(0xFFF6DC);
    theme.hideMenuChevron = true;
    return theme;
}

// --- The screen

void Press(Screen &screen, Button button)
{
    if (button == Button::DPAD_LEFT || button == Button::DPAD_RIGHT) {
        screen.inList = button == Button::DPAD_RIGHT;
    } else if (!screen.inList) {
        static_cast<void>(ui::PressMenu(screen.menu, static_cast<int>(MENU.size()), button));
    } else if (button == Button::DPAD_UP) {
        screen.item = std::max(0, screen.item - 1);
    } else if (button == Button::DPAD_DOWN) {
        screen.item = std::min(static_cast<int>(ARMOURY.size()) - 1, screen.item + 1);
    }
}

void Draw(Screen &screen, const Skin &skin)
{
    const ui::Theme &theme = ui::GetTheme();
    ui::BeginFrame();
    // Embers behind everything, faint, over the theme's gradient.
    DrawEmbers(skin, ui::Rect{0, HEIGHT * 0.3f, WIDTH, HEIGHT * 0.7f}, 0.3f, 0);
    const std::string name = "UI SKIN";
    ui::DrawTextInFont((WIDTH - canvas::MeasureText(name.c_str(), skin.title)) / 2, 28, name, theme.accentPale, 1, skin.title);

    ui::Panel menu = ui::DrawPanel(ui::Rect{60, 104, 340, 316});
    ui::DrawMenu(ui::Rect{menu.x, menu.y + 8, menu.width, menu.bottom - menu.y - 8}, MENU, screen.menu, 44);

    ui::Panel armoury = ui::DrawPanel(ui::Rect{424, 104, 370, 316});
    ui::DrawPanelHeading(armoury, "ARMOURY");
    ui::ListView list = ui::BeginList(ui::Rect{armoury.x, armoury.y + 6, armoury.width, armoury.bottom - armoury.y - 12}, static_cast<int>(ARMOURY.size()),
                                      34, screen.inList ? screen.item : -1, screen.list);
    for (int index = 0; index < static_cast<int>(ARMOURY.size()); index++) {
        if (!ui::IsRowVisible(list, index))
            continue;
        ui::Rect row = ui::ListRow(list, index);
        bool selected = screen.inList && index == screen.item;
        ui::DrawText(row.x + 14, row.y + (row.h - ui::GetTextHeight()) / 2, ARMOURY[static_cast<size_t>(index)], selected ? theme.accentPale : theme.text);
    }
    ui::EndList(list);

    std::vector<ui::Hint> hints{{ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "MOVE"},
                                {ui::ArrowGlyph(ui::ButtonShape::LEFT_RIGHT), "MENU OR LIST"},
                                {ui::GamepadGlyph(Button::BACK), "QUIT"}};
    ui::DrawHints((WIDTH - ui::MeasureHints(hints)) / 2, HEIGHT - 36, hints);
    ui::EndFrame();
}

}  // namespace

int main()
{
    if (!ui::Open())
        return 1;
    // One layout at both screen sizes: 854 x 480 units, squeezed into 640 x 480 at 480p.
    canvas::SetLogicalSize(static_cast<int>(WIDTH), static_cast<int>(HEIGHT));
    Skin skin;
    if (!LoadSkin(skin)) {
        ui::Dialog failed;
        failed.title = "THE SKIN DID NOT LOAD";
        failed.detail = LETTERING_PATH;
        ui::Notify(failed);
        ui::Close();
        return 1;
    }
    ui::SetTheme(MakeTheme(skin));
    Screen screen;
    for (bool running = true; running;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            if (event.pressed && event.button == Button::BACK)
                running = false;
            else if (event.pressed)
                Press(screen, event.button);
        }
        Draw(screen, skin);
    }
    ui::Close();
    return 0;
}
