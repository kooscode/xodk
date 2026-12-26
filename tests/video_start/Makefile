XODK_TITLE := Video start test
XODK_TITLE_ID := XO-993
XODK_SOURCES := main.cpp
include ../console_test.mk

# A two-second clip for the kept-picture check of Play, made with ffmpeg into the disc's clips folder.
FFMPEG ?= ffmpeg
CLIP := $(XBOX_DIR)/clips/bars_640x480.mpg
all: $(CLIP)
$(ISO): $(CLIP)
$(CLIP): Makefile
	@mkdir -p $(@D) && echo "[ CLIP ] $(@F)"
	$(QUIET)$(FFMPEG) -hide_banner -loglevel error -y -f lavfi -i smptebars=size=640x480:rate=30 -f lavfi -i sine=frequency=440:sample_rate=48000 \
	    -t 2 -pix_fmt yuv420p -c:v mpeg1video -b:v 4M -c:a mp2 -b:a 192k -ac 2 -f mpeg $@
