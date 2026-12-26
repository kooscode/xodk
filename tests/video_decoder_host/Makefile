# The MPEG video decoder's tests (src/media/video/mpeg_video_decoder.cpp and the code it uses), built and run on the
# build machine:
#     make -C tests/video_decoder_host        builds build/tests/video_decoder_host/video_decoder_host and runs it
# It compiles the decoder's sources with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it), and
# pl_mpeg (third_party/pl_mpeg) as the reference, and prints a PASS or FAIL line per check; the run fails when one fails.
# The checks: every variable-length code table against pl_mpeg's trees and MPEG-2's lists, the SIMD picture operations
# against the portable ones, the MPEG-1 inverse transform against pl_mpeg's and the MPEG-2 one against IEEE 1180, every
# picture of each MPEG-1 clip, decoded both ways, against pl_mpeg's, byte for byte, and of each MPEG-2 clip against
# ffmpeg's decoding of it (its .yuv), within the inverse transforms' differences; and seeking in the console test's two
# long sync clips, against ffmpeg's decoding from the same time (--seek CLIP SECONDS... checks any file, a large one too).
#
# The MPEG-1 clips are the console test's (tests/video_playback, made by its Makefile) and the ones below, made with
# ffmpeg to reach what those do not: bidirectional pictures, escapes, intra-only, a size that is not whole macroblocks,
# custom matrices, a quantiser changing by macroblock, long vectors. The MPEG-2 clips (clips/mpeg2) come from ffmpeg's
# encoder (frame pictures: progressive, interlaced with field DCT and field prediction either field first, 720p, long
# groups, the non-linear quantiser with the alternate scan and Table B-15, custom matrices, a high bit rate), from
# mjpegtools' mpeg2enc through gstreamer when it is there (dual prime in frame pictures, 3:2 pull-down; its field-picture
# mode hangs in gstreamer 1.24, so it is not used), from this test's stream writer (mpeg2_stream_writer.h: field
# pictures, 16 x 8 and dual prime in them, concealment vectors, every intra DC precision, the quant matrix extension,
# repeated fields, a 4112 x 2832 picture), and OXOS's boot video (OXOS_BOOT_VIDEO).

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/video_decoder_host
FFMPEG ?= ffmpeg

DECODER_SOURCES := \
    $(XODK)/src/media/video/mpeg_video_decoder.cpp \
    $(XODK)/src/media/video/video_code_tables.cpp \
    $(XODK)/src/media/video/inverse_transform.cpp \
    $(XODK)/src/media/video/accurate_inverse_transform.cpp \
    $(XODK)/src/media/video/mpeg2_macroblocks.cpp \
    $(XODK)/src/media/video/picture_operations.cpp \
    $(XODK)/src/media/video/picture_operations_simd.cpp \
    $(XODK)/src/media/video/program_stream.cpp
SOURCES := $(DECODER_SOURCES) $(XODK)/tests/video_decoder_host/main.cpp $(XODK)/tests/video_decoder_host/mpeg2_stream_writer.cpp
HEADERS := $(wildcard $(XODK)/src/media/video/*.h) $(XODK)/src/media/video/video.hpp $(XODK)/tests/video_decoder_host/mpeg2_stream_writer.h
# The public headers as the SDK ships them (staged by `make headers` in the source tree), the private ones from src.
STAGED_INCLUDE := $(XODK)/build/sdk/xodk/include
FLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -I$(STAGED_INCLUDE) -I$(XODK)/src -isystem $(XODK)/third_party/pl_mpeg

# The console test's clips, and this test's own.
CONSOLE_CLIPS := $(XODK)/build/tests/video_playback/xbox/clips
CLIPS := $(BUILD)/clips
HOST_CLIPS := $(addprefix $(CLIPS)/,bidirectional_640x480.mpg bidirectional_1280x720.mpg escapes_352x240.mpg intra_only_320x240.mpg \
    odd_size_200x120.mpg custom_matrices_320x240.mpg adaptive_quantiser_640x480.mpg long_vectors_640x480.mpg)
MAKE_CLIP = @mkdir -p $(@D) && echo "[ CLIP ] $(@F)" && $(FFMPEG) -hide_banner -loglevel error -y
MPEG1 := -pix_fmt yuv420p -c:v mpeg1video -an -f mpeg
# A custom intra matrix (a gentler slope than the default) and a custom non-intra one (not flat).
INTRA_MATRIX := 8,12,14,16,18,20,22,24,12,14,16,18,20,22,24,26,14,16,18,20,22,24,26,28,16,18,20,22,24,26,28,30,18,20,22,24,26,28,30,32,20,22,24,26,28,30,32,34,22,24,26,28,30,32,34,36,24,26,28,30,32,34,36,38
INTER_MATRIX := 16,17,18,19,20,21,22,23,17,18,19,20,21,22,23,24,18,19,20,21,22,23,24,25,19,20,21,22,23,24,25,26,20,21,22,23,24,25,26,27,21,22,23,24,25,26,27,28,22,23,24,25,26,27,28,29,23,24,25,26,27,28,29,30

.PHONY: all run clean clips mpeg2_clips
all: run

$(BUILD)/pl_mpeg.o: $(XODK)/third_party/pl_mpeg/pl_mpeg.h $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -O2 -g -x c -include stddef.h -include stdio.h -DPL_MPEG_IMPLEMENTATION -c -o $@ $<

$(BUILD)/video_decoder_host: $(SOURCES) $(HEADERS) $(BUILD)/pl_mpeg.o $(lastword $(MAKEFILE_LIST))
	$(MAKE) --no-print-directory -C $(XODK) headers
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) $(BUILD)/pl_mpeg.o -o $@

$(CONSOLE_CLIPS)/%.mpg:
	$(MAKE) --no-print-directory -C $(XODK)/tests/video_playback $@

clips: $(HOST_CLIPS) $(addprefix $(CONSOLE_CLIPS)/,bars_640x480.mpg pattern_1280x720.mpg mandelbrot_640x480_mp3.mpg sync_320x240_5min.mpg \
    mpeg2_sync_720x480_1min.mpg)

$(CLIPS)/bidirectional_640x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=640x480:rate=30 -t 4 -bf 2 -g 12 -b:v 3M $(MPEG1) $@
$(CLIPS)/bidirectional_1280x720.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 -t 3 -bf 2 -g 15 -b:v 6M $(MPEG1) $@
$(CLIPS)/escapes_352x240.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc=size=352x240:rate=30 -t 2 -bf 1 -q:v 1 $(MPEG1) $@
$(CLIPS)/intra_only_320x240.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i mandelbrot=size=320x240:rate=25 -t 2 -g 1 -q:v 4 $(MPEG1) $@
$(CLIPS)/odd_size_200x120.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=200x120:rate=30 -t 3 -bf 2 -b:v 500k $(MPEG1) $@
$(CLIPS)/custom_matrices_320x240.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=320x240:rate=30 -t 3 -bf 2 -intra_matrix $(INTRA_MATRIX) -inter_matrix $(INTER_MATRIX) -b:v 1M $(MPEG1) $@
$(CLIPS)/adaptive_quantiser_640x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i mandelbrot=size=640x480:rate=25 -t 3 -bf 2 -lumi_mask 0.2 -dark_mask 0.2 -p_mask 0.3 -b:v 2M $(MPEG1) $@
$(CLIPS)/long_vectors_640x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=640x480:rate=30 -t 3 -vf scroll=horizontal=0.03:vertical=0.02 -bf 2 -me_range 128 -b:v 3M $(MPEG1) $@

# --- MPEG-2 clips, and ffmpeg's decoding of each (the oracle): every picture once, as decoded (no frame rate
# conversion), in yuv420p.
MPEG2 := $(CLIPS)/mpeg2
MPEG2_VIDEO := -pix_fmt yuv420p -c:v mpeg2video
MP2_SOUND := -c:a mp2 -b:a 192k -ac 2
TONE := -f lavfi -i sine=frequency=440:sample_rate=48000
# Interlaced pictures: 60 pictures a second woven into 30 frames, each field from its own time.
# (the filter after every input). The setfield filter names the first field: ffmpeg 8 dropped the encoder's -top option.
FIELDS_SOURCE := -f lavfi -i testsrc2=size=720x480:rate=60000/1001
WEAVE_TOP := -vf tinterlace=mode=interleave_top
WEAVE_BOTTOM := -vf tinterlace=mode=interleave_bottom
OXOS_BOOT_VIDEO ?= $(or $(XODK_TEST_OXOS),$(XODK)/../OXOS)/kernel/splash/oxos_boot_video.mpg
GSTREAMER ?= gst-launch-1.0
HAVE_MPEG2ENC := $(shell gst-inspect-1.0 mpeg2enc >/dev/null 2>&1 && echo yes)
WRITER_STREAMS := writer_fields_720x496 writer_dual_prime_352x288 writer_frames_352x240 writer_repeats_320x240 writer_large_4112x2832
MPEG2_CLIPS := $(addprefix $(MPEG2)/,progressive_848x480_mp2.mpg interlaced_720x480_top_first.mpg interlaced_720x480_bottom_first.mpg \
    pattern_1280x720.mpg long_groups_640x480.mpg nonlinear_alternate_table_one_720x480.mpg custom_matrices_720x480.mpg \
    high_bitrate_720x480.mpg $(addsuffix .mpg,$(WRITER_STREAMS))) \
    $(if $(HAVE_MPEG2ENC),$(MPEG2)/dual_prime_720x480.mpg $(MPEG2)/pulldown_720x480.mpg) \
    $(if $(wildcard $(OXOS_BOOT_VIDEO)),$(MPEG2)/oxos_boot_video.mpg)

$(MPEG2)/progressive_848x480_mp2.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=848x480:rate=30 $(TONE) -t 4 $(MPEG2_VIDEO) -bf 2 -g 15 -b:v 4M $(MP2_SOUND) -f vob $@
$(MPEG2)/interlaced_720x480_top_first.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) $(FIELDS_SOURCE) $(TONE) $(WEAVE_TOP),setfield=tff -t 3 $(MPEG2_VIDEO) -flags +ilme+ildct -bf 2 -b:v 6M $(MP2_SOUND) -f vob $@
$(MPEG2)/interlaced_720x480_bottom_first.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) $(FIELDS_SOURCE) $(TONE) $(WEAVE_BOTTOM),setfield=bff -t 3 $(MPEG2_VIDEO) -flags +ilme+ildct -alternate_scan 1 -bf 2 -b:v 5M $(MP2_SOUND) -f mpeg $@
$(MPEG2)/pattern_1280x720.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=1280x720:rate=30 $(TONE) -t 3 $(MPEG2_VIDEO) -bf 2 -g 15 -b:v 8M $(MP2_SOUND) -f vob $@
$(MPEG2)/long_groups_640x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i mandelbrot=size=640x480:rate=25 -t 8 $(MPEG2_VIDEO) -bf 3 -g 150 -b:v 3M -f vob $@
$(MPEG2)/nonlinear_alternate_table_one_720x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) $(FIELDS_SOURCE) $(WEAVE_TOP) -t 3 $(MPEG2_VIDEO) -flags +ilme+ildct -non_linear_quant 1 -qmax 28 -alternate_scan 1 -intra_vlc 1 -dc 10 -bf 2 \
	    -b:v 5M -f vob $@
$(MPEG2)/custom_matrices_720x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc2=size=720x480:rate=25 -t 3 $(MPEG2_VIDEO) -intra_matrix $(INTRA_MATRIX) -inter_matrix $(INTER_MATRIX) -dc 9 \
	    -bf 2 -b:v 4M -f vob $@
$(MPEG2)/high_bitrate_720x480.mpg: $(lastword $(MAKEFILE_LIST))
	$(MAKE_CLIP) -f lavfi -i testsrc=size=720x480:rate=30 -t 2 $(MPEG2_VIDEO) -flags +ilme+ildct -q:v 1 -qmin 1 -dc 11 -bf 2 -f vob $@

# mpeg2enc's: interlaced frames with dual prime (I and P pictures only), and film at 23.976 shown at 29.97 by repeated
# fields. Its elementary stream is put into a program stream with a tone by ffmpeg.
MPEG2ENC_SOURCE = $(FFMPEG) -hide_banner -loglevel error $(1) -t 3 -f rawvideo -pix_fmt yuv420p - | timeout 300 $(GSTREAMER) -q fdsrc \
    ! rawvideoparse width=720 height=480 format=i420 framerate=$(2) ! mpeg2enc format=3 $(3) ! filesink location=$@.m2v
$(MPEG2)/dual_prime_720x480.mpg: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D) && echo "[ CLIP ] $(@F)"
	$(call MPEG2ENC_SOURCE,$(FIELDS_SOURCE) $(WEAVE_TOP),30000/1001,interlace-mode=1 dualprime=true b-per-refframe=0 intra-dc-prec=10 bitrate=5000)
	$(FFMPEG) -hide_banner -loglevel error -y -f mpegvideo -i $@.m2v $(TONE) -shortest -c:v copy $(MP2_SOUND) -f vob $@
$(MPEG2)/pulldown_720x480.mpg: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D) && echo "[ CLIP ] $(@F)"
	$(call MPEG2ENC_SOURCE,-f lavfi -i testsrc2=size=720x480:rate=24000/1001,24000/1001,pulldown-3-2=true framerate=4 bitrate=4000)
	$(FFMPEG) -hide_banner -loglevel error -y -f mpegvideo -i $@.m2v $(TONE) -shortest -c:v copy $(MP2_SOUND) -f vob $@

# The stream writer's, put into program streams by ffmpeg.
$(addprefix $(MPEG2)/,$(addsuffix .m2v,$(WRITER_STREAMS))) &: $(BUILD)/video_decoder_host
	@mkdir -p $(MPEG2) && echo "[ CLIP ] the stream writer's"
	$(BUILD)/video_decoder_host --write-mpeg2-streams $(MPEG2)
$(addprefix $(MPEG2)/,$(addsuffix .mpg,$(WRITER_STREAMS))): $(MPEG2)/%.mpg: $(MPEG2)/%.m2v
	$(MAKE_CLIP) -f mpegvideo -i $< -c:v copy -f vob $@

$(MPEG2)/oxos_boot_video.mpg: $(OXOS_BOOT_VIDEO)
	@mkdir -p $(@D) && echo "[ CLIP ] $(@F) (OXOS's)"
	cp $< $@

$(MPEG2)/%.yuv: $(MPEG2)/%.mpg
	@echo "[ FFMPEG ] $(@F)"
	$(FFMPEG) -hide_banner -loglevel error -y -i $< -an -fps_mode passthrough -f rawvideo -pix_fmt yuv420p $@

mpeg2_clips: $(MPEG2_CLIPS) $(MPEG2_CLIPS:.mpg=.yuv)
	$(if $(HAVE_MPEG2ENC),,@echo "video_decoder_host: gstreamer's mpeg2enc is not installed: the dual-prime and pull-down clips are not made")
	$(if $(wildcard $(OXOS_BOOT_VIDEO)),,@echo "video_decoder_host: $(OXOS_BOOT_VIDEO) is not there: OXOS's boot video is not compared")

run: $(BUILD)/video_decoder_host clips mpeg2_clips
	timeout 900 $(BUILD)/video_decoder_host $(CONSOLE_CLIPS) $(CLIPS) $(MPEG2)

clean:
	rm -rf $(BUILD)
