# The crypto area (src/crypto: the hashes, HMAC, the older ciphers, big numbers, RSA with a public key and their C APIs), built and
# run on the build machine:
#     make -C tests/crypto_host        builds build/tests/crypto_host/crypto_host and runs it
# It compiles the sources with the host's clang and clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it), with
# Mbed TLS's hashes under XODK's configuration and the public headers under the paths the SDK ships them at, and prints
# a PASS or FAIL line per check; the run fails when one fails. Mbed TLS is built with the test's calloc, which counts
# its calls (tests/common/host_test.mk), for the checks that a function takes no memory from the heap. Python 3 gives the
# file digest to compare with, and the
# openssl command the RSA keys, the signatures to verify and the decryption of what RSA encrypted.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/crypto_host
HASH := $(XODK)/src/crypto/hash
CIPHER := $(XODK)/src/crypto/cipher
BIGNUM := $(XODK)/src/crypto/bignum
RSA := $(XODK)/src/crypto/rsa
TEST := $(XODK)/tests/crypto_host
include $(XODK)/tests/common/host_test.mk

# RSA's platform in a title (console_platform.cpp) is the network area's; the test brings its own (host_platform.cpp).
SOURCES := $(HASH)/hash.cpp $(HASH)/c_api.cpp $(CIPHER)/cipher.cpp $(CIPHER)/c_api.cpp $(BIGNUM)/bignum.cpp $(BIGNUM)/c_api.cpp \
    $(RSA)/rsa.cpp $(RSA)/c_api.cpp $(TEST)/main.cpp $(TEST)/rsa_checks.cpp $(TEST)/host_platform.cpp
HEADERS := $(HASH)/hash.hpp $(HASH)/hash.h $(CIPHER)/cipher.hpp $(CIPHER)/cipher.h $(BIGNUM)/bignum.hpp $(BIGNUM)/bignum.h \
    $(RSA)/rsa.hpp $(RSA)/rsa.h
PRIVATE_HEADERS := $(RSA)/platform.h $(TEST)/checks.hpp
# The same switches as make/mbedtls/mbedtls.mk. The link drops what the area does not reach; the PSA functions those
# parts name are stubs (tests/common/mbedtls_psa_stubs.cpp). platform.c holds the snprintf Mbed TLS calls on Windows. The key
# encodings bring Mbed TLS's other key types and PEM's ciphers with them.
MBEDTLS := $(XODK)/third_party/mbedtls
MBEDTLS_FLAGS := -isystem $(MBEDTLS)/include -I$(XODK)/make/mbedtls -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
MBEDTLS_OBJECTS := $(addprefix $(BUILD)/c/,sha256.o sha1.o md5.o sha512.o md.o des.o bignum.o bignum_core.o constant_time.o \
    platform_util.o rsa.o rsa_alt_helpers.o threading.o oid.o pk.o pk_wrap.o pk_ecc.o pkparse.o asn1parse.o asn1write.o pem.o \
    base64.o aes.o ecp.o ecp_curves.o ecdsa.o platform.o)
MBEDTLS_OBJECTS += $(BUILD)/c/mbedtls_psa_stubs.o
FLAGS := -O1 -g -Wall -Wextra -Werror -I$(BUILD)/include -I$(XODK)/src -I$(XODK)/tests/common $(MBEDTLS_FLAGS)

.PHONY: all run clean
all: run

# The public headers where the SDK puts them (<xodk/crypto/hash.hpp>, ...).
$(BUILD)/include.stamp: $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/crypto
	ln -sf $(HEADERS) $(BUILD)/include/xodk/crypto/
	touch $@

$(BUILD)/c/%.o: $(MBEDTLS)/library/%.c $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -O1 -g -w -ffunction-sections $(MBEDTLS_FLAGS) $(HOST_TEST_COUNTED_CALLOC) -I$(MBEDTLS)/library -c $< -o $@

$(BUILD)/crypto_host: $(SOURCES) $(HEADERS) $(PRIVATE_HEADERS) $(MBEDTLS_OBJECTS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	$(HOST_CXX) -std=c++23 $(FLAGS) $(SOURCES) $(MBEDTLS_OBJECTS) $(HOST_TEST_DROP_UNUSED) -o $@

run: $(BUILD)/crypto_host
	timeout 300 $(BUILD)/crypto_host

clean:
	rm -rf $(BUILD)
