XODK_TITLE := File stalls
XODK_TITLE_ID := XO-111
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "frame:longest<20ms" --fail-on-regression
