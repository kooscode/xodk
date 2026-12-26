# The online area (src/online: the console's stored sign-in records, the Kerberos messages and the ticket caches), built
# and run on the build machine:
#     make -C tests/online_host        builds build/tests/online_host/online_host and runs it
# It compiles the area's sources but the console's own (keys/console_access.cpp, ticket_cache/console_storage.cpp) with
# the host's clang and clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it), on the crypto area's hashes and
# ciphers with Mbed TLS under XODK's configuration, and prints a PASS or FAIL line per check; the run fails when one
# fails. The area's code and the test run under the address and undefined-behaviour sanitizers, so that a parser that
# reads outside its input fails the run; SANITIZE= builds without them where the host's compiler has no sanitizer
# runtime.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/online_host
ONLINE := $(XODK)/src/online
CRYPTO := $(XODK)/src/crypto

SOURCES := $(ONLINE)/keys/storage_keys.cpp $(ONLINE)/keys/configuration_sectors.cpp $(ONLINE)/keys/account_records.cpp \
    $(ONLINE)/keys/machine_credentials.cpp $(ONLINE)/keys/account_store.cpp $(ONLINE)/kerberos/der.cpp $(ONLINE)/kerberos/encryption.cpp \
    $(ONLINE)/kerberos/message_parts.cpp $(ONLINE)/kerberos/requests.cpp $(ONLINE)/kerberos/replies.cpp \
    $(ONLINE)/kerberos/service_authentication.cpp $(ONLINE)/kerberos/ticket_cache.cpp \
    $(ONLINE)/ticket_cache/cache_file.cpp $(ONLINE)/ticket_cache/cache_records.cpp $(ONLINE)/ticket_cache/cache_store.cpp $(CRYPTO)/hash/hash.cpp $(CRYPTO)/cipher/cipher.cpp \
    $(XODK)/tests/online_host/main.cpp
HEADERS := $(ONLINE)/byte_fields.h $(ONLINE)/keys/keys.h $(ONLINE)/kerberos/kerberos.h $(ONLINE)/kerberos/der.h $(ONLINE)/kerberos/message_parts.h \
    $(ONLINE)/ticket_cache/ticket_cache.h
PUBLIC_HEADERS := $(CRYPTO)/hash/hash.hpp $(CRYPTO)/cipher/cipher.hpp
# The same switches as make/mbedtls/mbedtls.mk. The link drops what the hashes do not reach (md.c's PSA error mapping).
MBEDTLS := $(XODK)/third_party/mbedtls
MBEDTLS_FLAGS := -isystem $(MBEDTLS)/include -I$(XODK)/make/mbedtls -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
MBEDTLS_OBJECTS := $(addprefix $(BUILD)/c/,sha256.o sha1.o md5.o sha512.o md.o des.o constant_time.o platform_util.o)
MBEDTLS_OBJECTS += $(BUILD)/c/mbedtls_psa_stubs.o
include $(XODK)/tests/common/host_test.mk
SANITIZE ?= $(HOST_TEST_SANITIZERS)
FLAGS := -O1 -g -Wall -Wextra -Werror $(SANITIZE) -I$(BUILD)/include -I$(XODK)/src $(MBEDTLS_FLAGS)

.PHONY: all run clean
all: run

# The crypto area's public headers where the SDK puts them (<xodk/crypto/hash.hpp>, ...).
$(BUILD)/include.stamp: $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/crypto
	ln -sf $(PUBLIC_HEADERS) $(BUILD)/include/xodk/crypto/
	touch $@

$(BUILD)/c/%.o: $(MBEDTLS)/library/%.c $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -O1 -g -w -ffunction-sections $(MBEDTLS_FLAGS) -I$(MBEDTLS)/library -c $< -o $@

$(BUILD)/online_host: $(SOURCES) $(HEADERS) $(PUBLIC_HEADERS) $(MBEDTLS_OBJECTS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	$(HOST_CXX) -std=c++23 $(FLAGS) $(SOURCES) $(MBEDTLS_OBJECTS) $(HOST_TEST_DROP_UNUSED) -o $@

run: $(BUILD)/online_host
	timeout 60 $(BUILD)/online_host

clean:
	rm -rf $(BUILD)
