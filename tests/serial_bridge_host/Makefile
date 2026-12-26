# The xodk tool's serial bridge on the build machine (main.py): make -C tests/serial_bridge_host
.PHONY: all run
all: run
run:
	timeout 60 $(or $(XODK_PYTHON),python3) -I main.py
