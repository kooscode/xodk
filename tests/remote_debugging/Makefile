# The remote debugging test's title (tests/remote_debugging/run_debugger_test.py drives it with gdb in xemu): built
# for the debugger, -O0 with main.elf beside main.exe in bin/.
XODK_TITLE := Remote debugging test
XODK_TITLE_ID := XO-992
XODK_SOURCES := main.cpp
XODK_DEBUG := yes
# On a console the PC is at its LAN address: make ECHO_HOST=192.0.2.1.
ifneq ($(ECHO_HOST),)
XODK_CXXFLAGS_EXTRA += -DREMOTE_DEBUGGING_ECHO_HOST='"$(ECHO_HOST)"'
endif
include ../console_test.mk
