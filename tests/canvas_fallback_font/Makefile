XODK_TITLE := Canvas fallback font test
XODK_TITLE_ID := XO-973
XODK_SOURCES := main.cpp
# A Latin font (the ui_fonts sample's) and, where the PC has one, a font with Japanese, Korean and Chinese glyphs as
# D:\fonts\fallback.ttf: it is copied from the PC and never committed (FALLBACK_FONT names another). Without it the
# checks that need it skip.
FALLBACK_FONT ?= /usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf
XODK_DISC_FILES := fonts/latin.ttf $(if $(wildcard $(FALLBACK_FONT)),fonts/fallback.ttf)
include ../../xodk.mk

$(CURDIR)/fonts/latin.ttf: $(CURDIR)/../../sdk/samples/ui/ui_fonts/assets/orbitron.ttf
	@mkdir -p $(@D)
	cp $< $@
$(CURDIR)/fonts/fallback.ttf: $(FALLBACK_FONT)
	@mkdir -p $(@D)
	cp $< $@
