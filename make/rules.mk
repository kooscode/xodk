# Compile and archive rules shared by XODK's own build and by titles (xodk.mk; shipped in the SDK).
#
# Sources are named by their path under a root folder; each object lands under $(BUILD)/objects/ at the same path, with
# a dependency file beside it. A library or a title sets extra flags for its own objects with target-specific variables:
#     $(call xodk_objects,$(SOURCES)): EXTRA_FLAGS := -Isomewhere
# XODK's own build sets XODK_STAGED_HEADERS, so nothing compiles before the SDK's include folder is complete.
#
# An object can keep a single-file library's names to itself: with PRIVATE_SYMBOL_PREFIXES set (target-specific, like
# EXTRA_FLAGS) its global symbols that start with one of the prefixes, defined or only used there, are renamed
# xodk_private_<name> once it is compiled, so a copy of the library inside the SDK (SDL_mixer's patched stb_vorbis, ...)
# does not clash with a title's own. Giving the library's object and the objects that call it the same prefixes keeps
# them linked to each other.
#     $(call xodk_objects,decoder.c): PRIVATE_SYMBOL_PREFIXES := stb_vorbis_

# xodk_objects(SOURCES): the object files of SOURCES (paths relative to $(SOURCE_ROOT)).
xodk_objects = $(patsubst %,$(BUILD)/objects/%.o,$(1))

XODK_NOTHING :=
XODK_SPACE := $(XODK_NOTHING) $(XODK_NOTHING)
# The rename of the object being made (32-bit x86 C names carry a leading underscore); nothing without prefixes.
xodk_make_symbols_private = $(if $(strip $(PRIVATE_SYMBOL_PREFIXES)),$(QUIET){ $(NM) --extern-only --format=just-symbols $@ \
    | grep -E '^_($(subst $(XODK_SPACE),|,$(strip $(PRIVATE_SYMBOL_PREFIXES))))' || true; } | sed 's/^_\(.*\)$$/_\1 _xodk_private_\1/' \
    >$@.private_symbols && $(OBJCOPY) --redefine-syms=$@.private_symbols $@)

$(BUILD)/objects/%.c.o: $(SOURCE_ROOT)/%.c $(XODK)/make/toolchain.mk | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ CC   ] $*.c"
	$(QUIET)$(CC) $(XODK_CFLAGS) $(EXTRA_FLAGS) $(EXTRA_CFLAGS) -MD -MP -c -o $@ $<
	$(xodk_make_symbols_private)

$(BUILD)/objects/%.cpp.o: $(SOURCE_ROOT)/%.cpp $(XODK)/make/toolchain.mk | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ CXX  ] $*.cpp"
	$(QUIET)$(CXX) $(XODK_CXXFLAGS) $(EXTRA_FLAGS) $(EXTRA_CXXFLAGS) -MD -MP -c -o $@ $<
	$(xodk_make_symbols_private)

$(BUILD)/objects/%.S.o: $(SOURCE_ROOT)/%.S $(XODK)/make/toolchain.mk | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ AS   ] $*.S"
	$(QUIET)$(CC) $(XODK_ASFLAGS) $(EXTRA_FLAGS) -MD -MP -c -o $@ $<

$(BUILD)/objects/%.s.o: $(SOURCE_ROOT)/%.s $(XODK)/make/toolchain.mk | $(XODK_STAGED_HEADERS)
	@mkdir -p $(@D)
	@echo "[ AS   ] $*.s"
	$(QUIET)$(CC) $(XODK_TARGET_FLAGS) $(EXTRA_FLAGS) -Wno-unused-command-line-argument -c -o $@ $<

# The objects go to the archiver in a response file (kept with the objects, out of the SDK's lib folder): a big
# library's list (the C library's) is longer than a shell command may be when XODK sits in a deep folder.
%.a:
	@mkdir -p $(@D) $(BUILD)/objects
	@echo "[ AR   ] $(@F)"
	$(file >$(BUILD)/objects/$(@F).objects,$^)
	$(QUIET)rm -f $@ && $(ARCHIVER) rcs $@ @$(BUILD)/objects/$(@F).objects

# The dependency files under $(BUILD)/objects, so an object is compiled again when a header it includes changes. A source
# outside the root folder (a title's ../shared/thing.cpp) has its object, and so its dependency file, outside that folder
# ($(BUILD)/objects/../shared/thing.cpp.o is $(BUILD)/shared/thing.cpp.o): xodk.mk reads those of the title's objects by
# name (XODK_DEPENDENCY_FILES says which this search already found).
XODK_DEPENDENCY_FILES := $(shell find $(BUILD)/objects -name '*.d' 2>/dev/null)
-include $(XODK_DEPENDENCY_FILES)
