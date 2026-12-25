// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// XODK, the Xbox Open Development Kit: every area of its C API, the same features as <xodk.hpp> named
// xodk_<area>_<verb>. A C title includes this one header.
#pragma once

#include <xodk/version.h>
#include <xodk/audio/apu.h>
#include <xodk/audio/effects.h>
#include <xodk/audio/voice_pool.h>
#include <xodk/crypto/bignum.h>
#include <xodk/crypto/cipher.h>
#include <xodk/crypto/hash.h>
#include <xodk/crypto/rsa.h>
#include <xodk/graphics/canvas.h>
#include <xodk/graphics/gl.h>
#include <xodk/graphics/gl/frame_statistics.h>
#include <xodk/graphics/gl/text.h>
#include <xodk/graphics/gl/transitions.h>
#include <xodk/graphics/gpu.h>
#include <xodk/graphics/gpu/push_buffer.h>
#include <xodk/graphics/image.h>
#include <xodk/graphics/shader.h>
#include <xodk/graphics/swizzle.h>
#include <xodk/graphics/video.h>
#include <xodk/input/gamepad.h>
#include <xodk/input/usb.h>
#include <xodk/input/xid.h>
#include <xodk/live/friends.h>
#include <xodk/live/live.h>
#include <xodk/live/sessions.h>
#include <xodk/live/statistics.h>
#include <xodk/math/math.h>
#include <xodk/media/video.h>
#include <xodk/network/network.h>
#include <xodk/network/nic.h>
#include <xodk/network/settings.h>
#include <xodk/network/sockets.h>
#include <xodk/network/tls.h>
#include <xodk/console/settings.h>
#include <xodk/debug/output.h>
#include <xodk/debug/screen.h>
#include <xodk/profile/profile.h>
#include <xodk/console/front_panel.h>
#include <xodk/runtime/memory.h>
#include <xodk/runtime/threads.h>
#include <xodk/runtime/files/safe_save.h>
#include <xodk/runtime/files/ini.h>
#include <xodk/runtime/files/json.h>
#include <xodk/runtime/files/zip.h>
#include <xodk/console/saves.h>
#include <xodk/console/storage.h>
#include <xodk/console/memory_units.h>
#include <xodk/console/system.h>
#include <xodk/title/title.h>
#include <xodk/ui/ui.h>
