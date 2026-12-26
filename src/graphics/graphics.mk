# The graphics area: the GPU, the canvas (2D drawing on it), shaders, swizzling, images, the video output.
# libxodk_graphics.a.

GRAPHICS_SOURCES := \
    src/graphics/gpu/interrupts.cpp \
    src/graphics/gpu/engine_state.cpp \
    src/graphics/gpu/engine_stop.cpp \
    src/graphics/gpu/push_buffer.cpp \
    src/graphics/gpu/framebuffers.cpp \
    src/graphics/gpu/start_and_stop.cpp \
    src/graphics/gpu/text_overlay.cpp \
    src/graphics/gpu/drawing.cpp \
    src/graphics/gpu/lighting.cpp \
    src/graphics/gpu/lighting_curves.cpp \
    src/graphics/gpu/memory.cpp \
    src/graphics/gpu/tiled_buffers.cpp \
    src/graphics/gpu/fences.cpp \
    src/graphics/gpu/reports.cpp \
    src/graphics/gpu/swizzle.cpp \
    src/graphics/shader/text_reader.cpp \
    src/graphics/shader/vertex_program_text.cpp \
    src/graphics/shader/vertex_program_arb.cpp \
    src/graphics/shader/vertex_program_encoder.cpp \
    src/graphics/shader/vertex_program.cpp \
    src/graphics/shader/pixel_setup.cpp \
    src/graphics/shader/pixel_setup_text.cpp \
    src/graphics/shader/gpu_methods.cpp \
    src/graphics/video/video_modes.cpp \
    src/graphics/image/image_loading.cpp \
    src/graphics/image/file_reading.cpp \
    src/graphics/image/block_compression.cpp \
    src/graphics/image/compressed_images.cpp \
    src/graphics/image/dds_files.cpp \
    src/graphics/canvas/canvas.cpp \
    src/graphics/canvas/bitmap_font.cpp \
    src/graphics/canvas/font_loading.cpp \
    src/graphics/c_api.cpp

GRAPHICS_ARCHIVE := $(LIBRARIES)/libxodk_graphics.a
GRAPHICS_OBJECTS := $(call xodk_objects,$(GRAPHICS_SOURCES))
# Rebuilt when this file's flags change.
$(GRAPHICS_OBJECTS): $(XODK)/src/graphics/graphics.mk
# Private headers are named from src ("graphics/gpu/driver.h").
$(GRAPHICS_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
# The image decoder, stb_image, compiled into the image loading only; the DXT compressor, stb_dxt, into the block compression.
$(call xodk_objects,src/graphics/image/image_loading.cpp src/graphics/image/block_compression.cpp): EXTRA_FLAGS += -isystem $(XODK)/third_party/stb
# The canvas's font loading reads fonts with the SDK's FreeType (src/engines/sdl3/sdl3_ttf.mk builds it).
$(call xodk_objects,src/graphics/canvas/font_loading.cpp): EXTRA_FLAGS += -I$(XODK)/third_party/freetype/include
$(GRAPHICS_ARCHIVE): $(GRAPHICS_OBJECTS)
XODK_ARCHIVES += $(GRAPHICS_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/graphics/canvas/canvas.h:xodk/graphics/canvas.h \
    src/graphics/canvas/canvas.hpp:xodk/graphics/canvas.hpp \
    src/graphics/gpu/gpu.h:xodk/graphics/gpu.h \
    src/graphics/gpu/gpu.hpp:xodk/graphics/gpu.hpp \
    src/graphics/gpu/nv2a_methods.h:xodk/graphics/gpu/nv2a_methods.h \
    src/graphics/gpu/push_buffer.h:xodk/graphics/gpu/push_buffer.h \
    src/graphics/gpu/push_buffer.hpp:xodk/graphics/gpu/push_buffer.hpp \
    src/graphics/image/image.h:xodk/graphics/image.h \
    src/graphics/image/image.hpp:xodk/graphics/image.hpp \
    src/graphics/shader/shader.h:xodk/graphics/shader.h \
    src/graphics/shader/shader.hpp:xodk/graphics/shader.hpp \
    src/graphics/gpu/swizzle.h:xodk/graphics/swizzle.h \
    src/graphics/gpu/swizzle.hpp:xodk/graphics/swizzle.hpp \
    src/graphics/video/video.h:xodk/graphics/video.h \
    src/graphics/video/video.hpp:xodk/graphics/video.hpp
