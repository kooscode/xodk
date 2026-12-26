XODK_TITLE := Video playback test
XODK_TITLE_ID := XO-991
XODK_SOURCES := main.cpp
# The decode benchmark and the bit-exactness check reach the decoder through its private headers (src/media/video), and
# compare it with pl_mpeg's decoder, built here from third_party/pl_mpeg as the C it is (its plm_ names are the title's
# own: libxodk's copy is private).
TEST_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
PL_MPEG_REFERENCE = $(BUILD)/pl_mpeg_reference.o
XODK_LIBRARIES_EXTRA += $(PL_MPEG_REFERENCE)
XODK_CXXFLAGS_EXTRA += -I$(TEST_ROOT)/src -isystem $(TEST_ROOT)/third_party/pl_mpeg
include ../console_test.mk

$(PL_MPEG_REFERENCE): $(TEST_ROOT)/third_party/pl_mpeg/pl_mpeg.h Makefile
	@mkdir -p $(@D)
	@echo "[ CC   ] pl_mpeg (the reference)"
	$(QUIET)$(CC) $(XODK_CFLAGS) -x c -include stddef.h -include stdio.h -DPL_MPEG_IMPLEMENTATION -c -o $@ $<

# The test's clips, made with ffmpeg from its test patterns and tones into the disc's clips folder (main.cpp says what
# each is for). The five-minute one flashes white and beeps for the first tenth of every second, so the drift can be
# seen and heard as well as measured; so does the one-minute interlaced MPEG-2 one. The 720p ones with bidirectional
# pictures (two between each pair of references, as most encoders make them) are for the decode benchmark. The two
# small MPEG-2 ones (MPEG-2 and MPEG-1 packs) must open, the 4:2:2 one and the one with only AC-3 sound must be refused.
# OXOS's boot video (848 x 480 MPEG-2 with MP2 sound) is copied from OXOS_BOOT_VIDEO when it is there (OXOS beside XODK, or
# XODK_TEST_OXOS); without it the title skips its checks on that clip.
FFMPEG ?= ffmpeg
OXOS_BOOT_VIDEO ?= $(abspath $(or $(XODK_TEST_OXOS),$(TEST_ROOT)/../OXOS)/kernel/splash/oxos_boot_video.mpg)
VIDEO_TEST_CLIPS := $(addprefix $(XBOX_DIR)/clips/,bars_640x480.mpg pattern_1280x720.mpg mandelbrot_640x480_mp3.mpg sync_320x240_5min.mpg \
    pattern_1280x720_bidirectional.mpg mpeg2_program_stream.mpg mpeg2_video.mpg mpeg2_422.mpg mpeg2_ac3_sound.mpg mpeg2_bars_720x480.mpg \
    mpeg2_pattern_1280x720.mpg mpeg2_sync_720x480_1min.mpg) $(if $(wildcard $(OXOS_BOOT_VIDEO)),$(XBOX_DIR)/clips/oxos_boot_video.mpg)
ifeq ($(shell command -v $(FFMPEG) 2>/dev/null),)
$(error video_playback: the clips are made with ffmpeg, which was not found)
endif
all: $(VIDEO_TEST_CLIPS)
$(ISO): $(VIDEO_TEST_CLIPS)

MAKE_CLIP = @mkdir -p $(@D) && echo "[ CLIP ] $(@F)" && $(FFMPEG) -hide_banner -loglevel error -y
MPEG1_VIDEO := -pix_fmt yuv420p -c:v mpeg1video
MP2_SOUND := -c:a mp2 -b:a 192k -ac 2
BEEP := aevalsrc=exprs='if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)|if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)':s=48000
FLASH := drawbox=x=0:y=0:w=iw:h=ih:color=white:t=fill:enable='lt(mod(t,1),0.1)'

$(XBOX_DIR)/clips/bars_640x480.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i smptebars=size=640x480:rate=30 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 10 \
	    $(MPEG1_VIDEO) -b:v 4M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/pattern_1280x720.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=660:sample_rate=48000 -t 10 \
	    $(MPEG1_VIDEO) -b:v 6M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/pattern_1280x720_bidirectional.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=550:sample_rate=48000 -t 10 \
	    $(MPEG1_VIDEO) -bf 2 -g 15 -b:v 6M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/mandelbrot_640x480_mp3.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i mandelbrot=size=640x480:rate=25 -f lavfi -i sine=frequency=330:sample_rate=44100 -t 8 \
	    $(MPEG1_VIDEO) -b:v 3M -c:a libmp3lame -b:a 128k -ac 2 -f mpeg $@
$(XBOX_DIR)/clips/sync_320x240_5min.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=320x240:rate=30 -f lavfi -i "$(BEEP)" -t 300 -vf "$(FLASH)" \
	    $(MPEG1_VIDEO) -b:v 400k -c:a mp2 -b:a 128k -ac 2 -f mpeg $@
$(XBOX_DIR)/clips/mpeg2_program_stream.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=sample_rate=48000 -t 1 -pix_fmt yuv420p -c:v mpeg2video \
	    $(MP2_SOUND) -f vob $@
$(XBOX_DIR)/clips/mpeg2_video.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=sample_rate=48000 -t 1 -pix_fmt yuv420p -c:v mpeg2video \
	    $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/mpeg2_422.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=sample_rate=48000 -t 1 -pix_fmt yuv422p -c:v mpeg2video \
	    $(MP2_SOUND) -f vob $@
$(XBOX_DIR)/clips/mpeg2_ac3_sound.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=320x240:rate=25 -f lavfi -i sine=sample_rate=48000 -t 1 -pix_fmt yuv420p -c:v mpeg2video \
	    -c:a ac3 -b:a 192k -f vob $@

# MPEG-2: interlaced colour bars (field DCT and field prediction, a 4:3 display), 720p with bidirectional pictures,
# and a minute of interlaced flashes and beeps; MP2 sound, MPEG-2 packs.
MPEG2_VIDEO := -pix_fmt yuv420p -c:v mpeg2video
# Top field first: the setfield filter says so (ffmpeg 8 dropped the encoder's -top option).
INTERLACED := -flags +ilme+ildct
$(XBOX_DIR)/clips/mpeg2_bars_720x480.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i smptebars=size=720x480:rate=30000/1001 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 10 \
	    -vf setfield=tff $(MPEG2_VIDEO) $(INTERLACED) -aspect 4:3 -bf 2 -b:v 5M $(MP2_SOUND) -f vob $@
$(XBOX_DIR)/clips/mpeg2_pattern_1280x720.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=550:sample_rate=48000 -t 10 \
	    $(MPEG2_VIDEO) -bf 2 -g 15 -b:v 8M $(MP2_SOUND) -f vob $@
$(XBOX_DIR)/clips/mpeg2_sync_720x480_1min.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc=size=720x480:rate=60 -f lavfi -i "$(BEEP)" -t 60 -vf "$(FLASH),tinterlace=mode=interleave_top,setfield=tff" \
	    $(MPEG2_VIDEO) $(INTERLACED) -bf 2 -b:v 3M -c:a mp2 -b:a 128k -ac 2 -f vob $@
$(XBOX_DIR)/clips/oxos_boot_video.mpg: $(OXOS_BOOT_VIDEO)
	@mkdir -p $(@D) && echo "[ CLIP ] $(@F) (OXOS's)"
	cp $< $@
