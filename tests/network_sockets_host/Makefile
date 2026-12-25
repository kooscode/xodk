# The error a socket's send or receive reports (src/network/socket_api/transfer_errors.h), built and run on the build
# machine:
#     make -C tests/network_sockets_host     builds build/tests/network_sockets_host/network_sockets_host and runs it
# It compiles with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a PASS or FAIL
# line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/network_sockets_host

SOURCES := $(XODK)/tests/network_sockets_host/main.cpp $(XODK)/src/network/socket_api/transfer_errors.cpp
HEADERS := $(XODK)/src/network/socket_api/transfer_errors.h
FLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -I$(XODK)/src

.PHONY: all run clean
all: run

$(BUILD)/network_sockets_host: $(SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/network_sockets_host
	timeout 60 $(BUILD)/network_sockets_host

clean:
	rm -rf $(BUILD)
