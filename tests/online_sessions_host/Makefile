# The consoles' own sessions (src/online/sessions): the registered sessions, the key exchange between two consoles, the
# packets on their association and the measuring of a connection, run on the build machine:
#     make -C tests/online_sessions_host        builds build/tests/online_sessions_host/online_sessions_host and runs it
# Two consoles sign in, each against the sign-in's simulated service of tests/online_logon_host, and reach each other
# over a simulated network with a NAT in front of each; a second console written for this suite alone, from the formats
# and not from the SDK's builders, stands in for one of them where the SDK's code must not be checked against itself; a
# test's own network stack stands behind each console's socket interface. It compiles the online area's sources but the
# console's own and the crypto area they use with the host's clang and clang++ (LLVM 21 from XODK_LLVM, as
# make/toolchain.mk finds it), with Mbed TLS under XODK's configuration, and prints a PASS or FAIL line per check; the
# run fails when one fails. The code takes packets from the network, so the test runs under the address and
# undefined-behaviour sanitizers and with the standard library's bounds checks; SANITIZERS= builds without the
# sanitizers on a host whose clang lacks their runtime.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/online_sessions_host
ONLINE := $(XODK)/src/online
CRYPTO := $(XODK)/src/crypto
TEST := $(XODK)/tests/online_sessions_host
LOGON_TEST := $(XODK)/tests/online_logon_host
PRESENCE_TEST := $(XODK)/tests/online_presence_host
include $(XODK)/tests/common/host_test.mk
SANITIZERS ?= $(HOST_TEST_SANITIZERS)

SOURCES := $(ONLINE)/keys/storage_keys.cpp $(ONLINE)/keys/configuration_sectors.cpp $(ONLINE)/keys/account_records.cpp \
    $(ONLINE)/keys/machine_credentials.cpp $(ONLINE)/keys/account_store.cpp $(ONLINE)/kerberos/der.cpp $(ONLINE)/kerberos/encryption.cpp \
    $(ONLINE)/kerberos/message_parts.cpp $(ONLINE)/kerberos/requests.cpp $(ONLINE)/kerberos/replies.cpp \
    $(ONLINE)/kerberos/service_authentication.cpp $(ONLINE)/kerberos/ticket_cache.cpp $(ONLINE)/ticket_cache/cache_file.cpp \
    $(ONLINE)/ticket_cache/cache_records.cpp $(ONLINE)/ticket_cache/cache_store.cpp $(ONLINE)/gateway/key_exchange.cpp \
    $(ONLINE)/gateway/protected_packet.cpp $(ONLINE)/gateway/control_messages.cpp $(ONLINE)/logon/logon.cpp \
    $(ONLINE)/logon/kerberos_exchanges.cpp $(ONLINE)/logon/gateway_association.cpp $(ONLINE)/logon/nat_detection.cpp $(ONLINE)/services/connection.cpp \
    $(ONLINE)/services/http.cpp $(ONLINE)/services/call.cpp $(ONLINE)/services/service_transport.cpp $(ONLINE)/presence/messages.cpp \
    $(ONLINE)/presence/presence.cpp $(ONLINE)/sessions/session_keys.cpp $(ONLINE)/sessions/exchange_messages.cpp \
    $(ONLINE)/sessions/peers.cpp $(ONLINE)/sessions/quality_messages.cpp $(ONLINE)/sessions/quality.cpp \
    $(ONLINE)/sessions/socket_packets.cpp $(ONLINE)/sessions/socket_interface.cpp $(ONLINE)/sessions/bandwidth_limit.cpp \
    $(CRYPTO)/hash/hash.cpp $(CRYPTO)/cipher/cipher.cpp $(CRYPTO)/bignum/bignum.cpp \
    $(LOGON_TEST)/simulated_service.cpp $(PRESENCE_TEST)/simulated_presence.cpp $(TEST)/simulated_console.cpp $(TEST)/main.cpp
HEADERS := $(ONLINE)/byte_fields.h $(ONLINE)/keys/keys.h $(ONLINE)/kerberos/kerberos.h $(ONLINE)/kerberos/der.h \
    $(ONLINE)/kerberos/message_parts.h $(ONLINE)/ticket_cache/ticket_cache.h $(ONLINE)/gateway/gateway.h $(ONLINE)/gateway/bytes.h \
    $(ONLINE)/logon/logon.h $(ONLINE)/services/services.h $(ONLINE)/presence/presence.h $(LOGON_TEST)/simulated_service.h \
    $(PRESENCE_TEST)/simulated_presence.h $(PRESENCE_TEST)/service_test.h $(ONLINE)/sessions/sessions.h \
    $(ONLINE)/sessions/peers.h $(ONLINE)/sessions/bandwidth_limit.h $(ONLINE)/sessions/quality.h \
    $(ONLINE)/sessions/socket_interface.h $(TEST)/simulated_console.h
CRYPTO_HEADERS := $(CRYPTO)/hash/hash.hpp $(CRYPTO)/cipher/cipher.hpp $(CRYPTO)/bignum/bignum.hpp
# The same switches as make/mbedtls/mbedtls.mk. The link drops what the crypto area does not reach.
MBEDTLS := $(XODK)/third_party/mbedtls
MBEDTLS_FLAGS := -isystem $(MBEDTLS)/include -I$(XODK)/make/mbedtls -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
MBEDTLS_OBJECTS := $(addprefix $(BUILD)/c/,sha256.o sha1.o md5.o sha512.o md.o des.o bignum.o bignum_core.o constant_time.o \
    platform_util.o)
MBEDTLS_OBJECTS += $(BUILD)/c/mbedtls_psa_stubs.o
FLAGS := -O1 -g -Wall -Wextra -Werror $(SANITIZERS) -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE -D_GLIBCXX_ASSERTIONS \
    -I$(BUILD)/include -I$(XODK)/src -I$(TEST) -I$(LOGON_TEST) -I$(PRESENCE_TEST) $(MBEDTLS_FLAGS)

.PHONY: all run clean
all: run

# The crypto area's public headers where the SDK puts them (<xodk/crypto/hash.hpp>, ...).
$(BUILD)/include.stamp: $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/crypto
	ln -sf $(CRYPTO_HEADERS) $(BUILD)/include/xodk/crypto/
	touch $@

$(BUILD)/c/%.o: $(MBEDTLS)/library/%.c $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -O1 -g -w -ffunction-sections $(MBEDTLS_FLAGS) -I$(MBEDTLS)/library -c $< -o $@

# Each source is compiled by itself, so that a change to the test compiles the test alone.
$(BUILD)/objects/%.o: $(XODK)/%.cpp $(HEADERS) $(CRYPTO_HEADERS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) -std=c++23 $(FLAGS) -c $< -o $@

OBJECTS := $(patsubst $(XODK)/%.cpp,$(BUILD)/objects/%.o,$(SOURCES))

$(BUILD)/online_sessions_host: $(OBJECTS) $(MBEDTLS_OBJECTS)
	$(HOST_CXX) $(FLAGS) $(OBJECTS) $(MBEDTLS_OBJECTS) $(HOST_TEST_DROP_UNUSED) -o $@

run: $(BUILD)/online_sessions_host
	timeout 300 $(BUILD)/online_sessions_host

clean:
	rm -rf $(BUILD)
