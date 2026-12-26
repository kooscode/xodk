XODK_TITLE := Cache misses
XODK_TITLE_ID := XO-113
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "span:layout<15ms" --fail-on-regression
