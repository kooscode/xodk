# The xodk tool's console screenshots on the build machine (main.py): make -C tests/screenshot_host
.PHONY: all run
all: run
run:
	timeout 120 $(or $(XODK_PYTHON),python3) -I main.py
