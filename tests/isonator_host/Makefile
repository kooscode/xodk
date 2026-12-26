# xodk isonator's images and launchers on the build machine (main.py): make -C tests/isonator_host
# It needs the SDK's launcher and a title's XBE: make isonator in XODK, then make -C tests/isonator.
.PHONY: all run
all: run
run:
	timeout 300 $(or $(XODK_PYTHON),python3) -I main.py
