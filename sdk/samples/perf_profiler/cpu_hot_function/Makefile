XODK_TITLE := CPU hot function
XODK_TITLE_ID := XO-107
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "span:waves<15ms" --fail-on-regression
