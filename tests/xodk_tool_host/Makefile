# The xodk tool's settings, INI edits and log filter on the build machine (main.py): make -C tests/xodk_tool_host
.PHONY: all run
all: run
run:
	timeout 120 $(or $(XODK_PYTHON),python3) -I main.py
