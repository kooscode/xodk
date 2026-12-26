# The security gateway's packet layer (src/online/gateway: the key exchange, the key derivation, the protected packets
# and the messages inside the tunnel), built and run on the build machine:
#     make -C tests/online_gateway_host        builds build/tests/online_gateway_host/online_gateway_host and runs it
# It compiles the sources and the crypto area they use with the host's clang and clang++ (LLVM 21 from XODK_LLVM, as
# make/toolchain.mk finds it), with Mbed TLS under XODK's configuration, and prints a PASS or FAIL line per check; the
# run fails when one fails. The parsers read bytes from the network, so the test runs under the address and
# undefined-behaviour sanitizers and with the standard library's bounds checks; SANITIZERS= builds without the
# sanitizers on a host whose clang lacks their runtime. Mbed TLS is built with the test's calloc, which counts its calls
# (tests/common/host_test.mk), for the check that a packet is sealed and opened without the heap.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/online_gateway_host
GATEWAY := $(XODK)/src/online/gateway
HASH := $(XODK)/src/crypto/hash
CIPHER := $(XODK)/src/crypto/cipher
BIGNUM := $(XODK)/src/crypto/bignum
include $(XODK)/tests/common/host_test.mk
SANITIZERS ?= $(HOST_TEST_SANITIZERS)

SOURCES := $(GATEWAY)/key_exchange.cpp $(GATEWAY)/protected_packet.cpp $(GATEWAY)/control_messages.cpp \
    $(HASH)/hash.cpp $(CIPHER)/cipher.cpp $(BIGNUM)/bignum.cpp $(XODK)/tests/online_gateway_host/main.cpp
HEADERS := $(GATEWAY)/gateway.h $(GATEWAY)/bytes.h
CRYPTO_HEADERS := $(HASH)/hash.hpp $(CIPHER)/cipher.hpp $(BIGNUM)/bignum.hpp
# The same switches as make/mbedtls/mbedtls.mk. The link drops what the crypto area does not reach.
MBEDTLS := $(XODK)/third_party/mbedtls
MBEDTLS_FLAGS := -isystem $(MBEDTLS)/include -I$(XODK)/make/mbedtls -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
MBEDTLS_OBJECTS := $(addprefix $(BUILD)/c/,sha256.o sha1.o md5.o sha512.o md.o des.o bignum.o bignum_core.o constant_time.o \
    platform_util.o)
MBEDTLS_OBJECTS += $(BUILD)/c/mbedtls_psa_stubs.o
FLAGS := -O1 -g -Wall -Wextra -Werror $(SANITIZERS) -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE -D_GLIBCXX_ASSERTIONS \
    -I$(BUILD)/include -I$(XODK)/src -I$(XODK)/tests/common $(MBEDTLS_FLAGS)

.PHONY: all run clean
all: run

# The crypto area's public headers where the SDK puts them (<xodk/crypto/hash.hpp>, ...).
$(BUILD)/include.stamp: $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/crypto
	ln -sf $(CRYPTO_HEADERS) $(BUILD)/include/xodk/crypto/
	touch $@

$(BUILD)/c/%.o: $(MBEDTLS)/library/%.c $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -O1 -g -w -ffunction-sections $(MBEDTLS_FLAGS) $(HOST_TEST_COUNTED_CALLOC) -I$(MBEDTLS)/library -c $< -o $@

$(BUILD)/online_gateway_host: $(SOURCES) $(HEADERS) $(CRYPTO_HEADERS) $(MBEDTLS_OBJECTS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	$(HOST_CXX) -std=c++23 $(FLAGS) $(SOURCES) $(MBEDTLS_OBJECTS) $(HOST_TEST_DROP_UNUSED) -o $@

run: $(BUILD)/online_gateway_host
	timeout 120 $(BUILD)/online_gateway_host

clean:
	rm -rf $(BUILD)
