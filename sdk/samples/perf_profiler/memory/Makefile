XODK_TITLE := Memory
XODK_TITLE_ID := XO-112
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "allocations:outstanding<64kb" --fail-on-regression
