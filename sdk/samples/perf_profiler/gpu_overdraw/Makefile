XODK_TITLE := GPU overdraw
XODK_TITLE_ID := XO-109
XODK_SOURCES := main.cpp
include ../../../xodk.mk

verify:
	$(XODK_TOOL) profile compare captures/before.xprof captures/after.xprof --expect "overdraw<3" --fail-on-regression
