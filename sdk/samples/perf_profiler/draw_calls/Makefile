XODK_TITLE := Draw calls
XODK_TITLE_ID := XO-108
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "span:crates<2ms" --fail-on-regression
