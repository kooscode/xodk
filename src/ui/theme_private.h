// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What the widgets share of the theme beyond its values (drawing.cpp): the title's own surfaces, and a font of the theme
// used for one kind of text.

#pragma once

#include <xodk/ui/ui.hpp>

namespace xodk::ui {

// Has the theme's drawSurface draw the surface; false when there is none or it left the surface to the widget.
[[nodiscard]] bool DrawThemeSurface(const Rect &rect, float radius, Surface surface, SurfaceState state);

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
