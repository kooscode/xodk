XODK_TITLE := Video Player
XODK_TITLE_ID := XO-070
XODK_SOURCES := main.cpp
include ../../../xodk.mk

# The clips, made with ffmpeg from its own test patterns and tones into the disc's clips folder: MPEG-1 video in an
# MPEG program stream, with MP2 sound (MP3 for the Mandelbrot zoom), and two MPEG-2 ones in MPEG-2 (DVD-style) program
# streams: interlaced colour bars (4:3, field DCT and field prediction) and a 720p test pattern. The sync test flashes
# white and beeps for the first tenth of every second. Without ffmpeg the title still builds, and says on screen that it
# has no clips.
FFMPEG ?= ffmpeg
VIDEO_PLAYER_CLIPS := $(addprefix $(XBOX_DIR)/clips/,colour_bars_640x480.mpg test_pattern_1280x720.mpg mandelbrot_640x480_mp3.mpg \
    sync_test_640x480.mpg mpeg2_colour_bars_720x480.mpg mpeg2_test_pattern_1280x720.mpg)
ifneq ($(shell command -v $(FFMPEG) 2>/dev/null),)
all: $(VIDEO_PLAYER_CLIPS)
$(ISO): $(VIDEO_PLAYER_CLIPS)
else
$(warning video_player: ffmpeg was not found, so the clips are not made; put .mpg files into the title's clips folder)
endif

MAKE_CLIP = @mkdir -p $(@D) && echo "[ CLIP ] $(@F)" && $(FFMPEG) -hide_banner -loglevel error -y
MPEG1_VIDEO := -pix_fmt yuv420p -c:v mpeg1video
MPEG2_VIDEO := -pix_fmt yuv420p -c:v mpeg2video
MP2_SOUND := -c:a mp2 -b:a 192k -ac 2
BEEP := aevalsrc=exprs='if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)|if(lt(mod(t,1),0.1),0.5*sin(2*PI*1000*t),0)':s=48000
FLASH := drawbox=x=0:y=0:w=iw:h=ih:color=white:t=fill:enable='lt(mod(t,1),0.1)'

$(XBOX_DIR)/clips/colour_bars_640x480.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i smptebars=size=640x480:rate=30 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 15 \
	    $(MPEG1_VIDEO) -b:v 4M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/test_pattern_1280x720.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=660:sample_rate=48000 -t 15 \
	    $(MPEG1_VIDEO) -b:v 6M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/mandelbrot_640x480_mp3.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i mandelbrot=size=640x480:rate=25 -f lavfi -i sine=frequency=330:sample_rate=44100 -t 15 \
	    $(MPEG1_VIDEO) -b:v 3M -c:a libmp3lame -b:a 128k -ac 2 -f mpeg $@
$(XBOX_DIR)/clips/sync_test_640x480.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=640x480:rate=30 -f lavfi -i "$(BEEP)" -t 30 -vf "$(FLASH)" \
	    $(MPEG1_VIDEO) -b:v 2M $(MP2_SOUND) -f mpeg $@
$(XBOX_DIR)/clips/mpeg2_colour_bars_720x480.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i smptebars=size=720x480:rate=30000/1001 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 15 \
	    -vf setfield=tff $(MPEG2_VIDEO) -flags +ilme+ildct -aspect 4:3 -bf 2 -b:v 5M $(MP2_SOUND) -f vob $@
$(XBOX_DIR)/clips/mpeg2_test_pattern_1280x720.mpg: Makefile
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=550:sample_rate=48000 -t 15 \
	    $(MPEG2_VIDEO) -bf 2 -b:v 8M $(MP2_SOUND) -f vob $@
