# EARLY_RESET picks the start-up's stop of inherited hardware for the run: yes (on), no (off: the hardware as the
# kernel hands it over), or both (every round with it on, then every round with it off). Give each setting its own
# build folder (BUILD=...), since a changed setting alone rebuilds nothing.
EARLY_RESET ?= yes
# ROUNDS is how many rounds a run does, from the control round on (control, audio, overlay, gpu flood, mode set):
# ROUNDS=2 ends after the audio round, for a first run of a change on a console.
ROUNDS ?= 5
# FIRST_ROUND is the round a run starts with, counted from 1 (FIRST_ROUND=5 runs the mode set round alone), and REPEAT
# how many times it goes through its rounds.
FIRST_ROUND ?= 1
REPEAT ?= 1
# MODE_SET_DELAY, in microseconds, fixes how far into the mode set the mode-set round's leaver reboots; without it the
# delay differs from run to run (0.2 to 40 ms).
XODK_TITLE := Inherited hardware test
XODK_TITLE_ID := XO-982
XODK_SOURCES := main.cpp
XODK_CXXFLAGS_EXTRA += -DEARLY_RESET_MODE=$(if $(filter no,$(EARLY_RESET)),0,$(if $(filter both,$(EARLY_RESET)),2,1)) -DROUND_COUNT=$(ROUNDS)
XODK_CXXFLAGS_EXTRA += -DFIRST_ROUND_NUMBER=$(FIRST_ROUND) -DREPEAT_COUNT=$(REPEAT)
XODK_CXXFLAGS_EXTRA += $(if $(MODE_SET_DELAY),-DMODE_SET_DELAY_MICROSECONDS=$(MODE_SET_DELAY))
include ../../xodk.mk
