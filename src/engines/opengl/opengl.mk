# OpenGL on the NV2A through the GPU API (xodk::graphics::gpu), into libxodk_opengl.a: one GL 1.5 core
# (api/, state/, emit/, geometry/, texture/, framebuffer/, sync/, gl.hpp and its C API), with contexts for SDL_GL_*,
# <xodk/graphics/gl.hpp> and OpenGL ES 1.1's glContextInit, and the helpers on top of it: text (text/), frame
# statistics (statistics/) and transitions (transitions/); the ES 1.1 entry points
# are aliases over it (api/es_aliases.cpp). The standard headers are in include/ (GL, GLES, KHR).

GL_ENGINE := src/engines/opengl
GL_CORE_SOURCES := $(wildcard $(GL_ENGINE)/api/*.cpp $(GL_ENGINE)/state/*.cpp $(GL_ENGINE)/emit/*.cpp $(GL_ENGINE)/geometry/*.cpp \
    $(GL_ENGINE)/texture/*.cpp $(GL_ENGINE)/framebuffer/*.cpp $(GL_ENGINE)/sync/*.cpp $(GL_ENGINE)/text/*.cpp $(GL_ENGINE)/statistics/*.cpp \
    $(GL_ENGINE)/transitions/*.cpp)
GL_SOURCES := $(wildcard $(GL_ENGINE)/*.cpp) $(GL_CORE_SOURCES)

# The procedure table SDL_GL_GetProcAddress searches: every gl* entry point the sources above define, sorted by name.
GL_PROCEDURE_TABLE := build/generated/$(GL_ENGINE)/procedure_table.cpp
$(XODK)/$(GL_PROCEDURE_TABLE): $(addprefix $(XODK)/,$(filter %.cpp,$(GL_SOURCES))) $(XODK)/tools/generate_gl_procedure_table.py
	@echo "[ GEN  ] $(GL_PROCEDURE_TABLE)"
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/generate_gl_procedure_table.py $@ $(filter %.cpp,$^)
GL_SOURCES += $(GL_PROCEDURE_TABLE)

GL_ARCHIVE := $(LIBRARIES)/libxodk_opengl.a
GL_OBJECTS := $(call xodk_objects,$(GL_SOURCES))
# Rebuilt when this file's flags change.
$(GL_OBJECTS): $(XODK)/$(GL_ENGINE)/opengl.mk
# cglm with unaligned loads (matrices also come from title pointers), and the extension prototypes of <GLES/glext.h>.
$(GL_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src -DCGLM_ALL_UNALIGNED -DGL_GLEXT_PROTOTYPES
$(GL_ARCHIVE): $(GL_OBJECTS)
XODK_ARCHIVES += $(GL_ARCHIVE)

# The native context API (beside its code) and where it goes in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    $(GL_ENGINE)/gl.h:xodk/graphics/gl.h \
    $(GL_ENGINE)/gl.hpp:xodk/graphics/gl.hpp \
    $(GL_ENGINE)/text/text.h:xodk/graphics/gl/text.h \
    $(GL_ENGINE)/text/text.hpp:xodk/graphics/gl/text.hpp \
    $(GL_ENGINE)/statistics/frame_statistics.h:xodk/graphics/gl/frame_statistics.h \
    $(GL_ENGINE)/statistics/frame_statistics.hpp:xodk/graphics/gl/frame_statistics.hpp \
    $(GL_ENGINE)/transitions/transitions.h:xodk/graphics/gl/transitions.h \
    $(GL_ENGINE)/transitions/transitions.hpp:xodk/graphics/gl/transitions.hpp
