# The NIC driver's shared card (src/network/nic/shared_card.cpp) against a mock debugger: run in xemu with its network
# card (the fall-backs program it), e.g. through tests/network_sockets/run_in_xemu.py:
#     python3 -I tests/network_sockets/run_in_xemu.py BIOS DISC.iso --no-servers --done "nic_shared_card: done"
XODK_TITLE := NIC shared card test
XODK_TITLE_ID := XO-990
XODK_SOURCES := main.cpp mock_debugger.cpp
include ../console_test.mk
