XODK_TITLE := NV2A pipeline
XODK_TITLE_ID := XO-114
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "span:terrain<10ms" --fail-on-regression
