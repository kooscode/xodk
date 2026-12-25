// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the widgets share of the theme beyond its values (drawing.cpp): the title's own surfaces, the colours and the
// text its flatShading and textShadows choose, and a font of the theme used for one kind of text.

#pragma once

#include <string_view>
#include <xodk/ui/ui.hpp>

namespace xodk::ui {

// Has the theme's drawSurface draw the surface; false when there is none or it left the surface to the widget.
[[nodiscard]] bool DrawThemeSurface(const Rect &rect, float radius, Surface surface, SurfaceState state);

// The colour a widget's fill shaded down from top ends in: bottom, or top with the theme's flatShading (one colour).
[[nodiscard]] Colour ShadeTo(Colour top, Colour bottom);

// The two colours of a lit fill (a lit button, a chosen pill, a bar's filled part): accentLight down to accentDark, or
// the accent alone with the theme's flatShading.
struct LitShades {
    Colour top;
    Colour bottom;
};
[[nodiscard]] LitShades GetLitShades();

// A widget's prominent text: over DrawShadowedText's shadow with the theme's textShadows, else plain.
void DrawProminentText(float x, float y, std::string_view text, Colour colour, float scale = 1);

// DrawBoxButton in the theme's font as it is now, for a caller that has set the font of its own role (a menu).
void DrawBoxButtonInThemeFont(const Rect &button, std::string_view label, bool lit, const BoxButtonOptions &options);

// While it lives, the theme's font is font (when own is set), so that everything measured, fitted and drawn in between
// uses it; the theme's font is put back when it ends.
class RoleFontScope {
public:
    RoleFontScope(bool own, Font font);
    ~RoleFontScope();
    RoleFontScope(const RoleFontScope &) = delete;
    RoleFontScope &operator=(const RoleFontScope &) = delete;

private:
    Font saved;
};

}  // namespace xodk::ui
