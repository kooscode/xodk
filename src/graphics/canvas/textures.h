// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What canvas.cpp and the C interface (src/graphics/c_api.cpp) share: a canvas texture made from a compressed image
// given as a view, which the C interface's own structure converts to without a copy.

#pragma once

#include <xodk/graphics/canvas.hpp>
#include "graphics/image/image_private.h"

namespace xodk::graphics::canvas {

[[nodiscard]] Texture *MakeCompressedTexture(const image::CompressedImageView &image);

// A bitmap font whose picture is atlas, pictureWidth x pictureHeight texels, with bitmap's glyph table at height canvas
// units; the font owns atlas, which is destroyed when the font cannot be kept (nothing for a null atlas).
[[nodiscard]] std::optional<Font> AddBitmapFont(Texture *atlas, int pictureWidth, int pictureHeight, const BitmapFont &bitmap, float height);

}  // namespace xodk::graphics::canvas
