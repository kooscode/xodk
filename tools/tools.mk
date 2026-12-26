# Host tools, built with the host's C and C++ compilers into the SDK's bin folder (make/sdk.mk).

# The XBE builder: turns the linked PE image into a default.xbe.
CXBE := $(XODK_HOST_TOOLS)/cxbe$(XODK_EXE)
CXBE_SOURCES := $(wildcard $(XODK)/tools/cxbe/*.cpp)
$(CXBE): $(CXBE_SOURCES) $(wildcard $(XODK)/tools/cxbe/*.h)
	@mkdir -p $(@D)
	@echo "[ HOST ] cxbe"
	$(QUIET)$(HOST_CXX) -O2 $(XODK_PATH_MAP) -o $@ $(CXBE_SOURCES)
XODK_TOOLS += $(CXBE)

# extract-xiso (third_party/extract-xiso, unchanged): makes a title's disc image (make iso).
EXTRACT_XISO := $(XODK_HOST_TOOLS)/extract-xiso$(XODK_EXE)
# It wants its host system named as __LINUX__, __DARWIN__ (macOS) or __FREEBSD__, as its CMake build does (on Windows
# the compiler's own _WIN32 says it).
EXTRACT_XISO_SYSTEM := __$(shell echo $(XODK_HOST) | tr a-z A-Z)__
$(EXTRACT_XISO): $(XODK)/third_party/extract-xiso/extract-xiso.c
	@mkdir -p $(@D)
	@echo "[ HOST ] extract-xiso"
	$(QUIET)$(HOST_CC) -O2 $(XODK_PATH_MAP) -w -D$(EXTRACT_XISO_SYSTEM) -o $@ $<
XODK_TOOLS += $(EXTRACT_XISO)

# The vertex program assembler on the build machine (tools/vertex_program_assembler): a program file to its NV2A
# microcode as a C array, with the assembler titles run (src/graphics/shader) and the SDK's staged headers.
VERTEX_PROGRAM_ASSEMBLER := $(XODK_HOST_TOOLS)/vertex_program_assembler$(XODK_EXE)
VERTEX_PROGRAM_ASSEMBLER_SOURCES := $(XODK)/tools/vertex_program_assembler/main.cpp \
    $(addprefix $(XODK)/src/graphics/shader/,text_reader.cpp vertex_program_text.cpp vertex_program_arb.cpp vertex_program_encoder.cpp \
    vertex_program.cpp)
$(VERTEX_PROGRAM_ASSEMBLER): $(VERTEX_PROGRAM_ASSEMBLER_SOURCES) $(XODK)/src/graphics/shader/shader_private.h | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ HOST ] vertex_program_assembler"
	$(QUIET)$(HOST_CXX) -std=c++23 -O2 $(XODK_PATH_MAP) -I$(XODK_SDK)/include -I$(XODK)/src -o $@ $(VERTEX_PROGRAM_ASSEMBLER_SOURCES)
XODK_TOOLS += $(VERTEX_PROGRAM_ASSEMBLER)

# The texture compressor on the build machine (tools/texture_compressor): pictures to DDS files of DXT blocks with their
# mipmap levels, with the image module's own compressor (src/graphics/image), stb_image reading the pictures and stb_dxt
# compressing the blocks. xodk.mk runs it for a title's XODK_TEXTURES.
TEXTURE_COMPRESSOR := $(XODK_HOST_TOOLS)/texture_compressor$(XODK_EXE)
TEXTURE_COMPRESSOR_SOURCES := $(XODK)/tools/texture_compressor/main.cpp \
    $(addprefix $(XODK)/src/graphics/image/,block_compression.cpp compressed_images.cpp dds_files.cpp file_reading.cpp)
$(TEXTURE_COMPRESSOR): $(TEXTURE_COMPRESSOR_SOURCES) $(XODK)/src/graphics/image/image_private.h | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ HOST ] texture_compressor"
	$(QUIET)$(HOST_CXX) -std=c++23 -O2 $(XODK_PATH_MAP) -I$(XODK_SDK)/include -I$(XODK)/src -isystem $(XODK)/third_party/stb -o $@ \
	    $(TEXTURE_COMPRESSOR_SOURCES)
XODK_TOOLS += $(TEXTURE_COMPRESSOR)

