XODK_TITLE := Audio thread
XODK_TITLE_ID := XO-110
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "span:audio: SDL mix<4ms" --fail-on-regression
