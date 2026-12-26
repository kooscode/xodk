# The xodk tool's virtual pad commands on the build machine (main.py): make -C tests/pad_host
.PHONY: all run
all: run
run:
	timeout 120 $(or $(XODK_PYTHON),python3) -I main.py
