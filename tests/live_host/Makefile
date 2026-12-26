# Xbox Live's title-facing API (src/live), run on the build machine through its public headers against a simulated
# service:
#     make -C tests/live_host        builds build/tests/live_host/live_host and runs it
# It compiles the live area but its console side (src/live/console_services.cpp), whose place main.cpp takes, the
# online area's sources but the console's own and the crypto area they use with the host's clang and clang++ (LLVM 21
# from XODK_LLVM, as make/toolchain.mk finds it), with Mbed TLS under XODK's configuration, the sign-in's simulated
# service of tests/online_logon_host, the simulated presence service of tests/online_presence_host, the simulated
# matchmaking service of tests/online_matchmaking_host, the simulated statistics service of tests/online_statistics_host
# and the simulated console of tests/online_sessions_host, and a
# C file that calls the C API (c_checks.c, as C17). It prints a PASS or FAIL line per check; the run fails when one fails.
# One test runs a second thread in the network thread's place, to show that it is not held up by the sign-in's disk
# work. The code takes packets from the network, so the test runs under the address and undefined-behaviour sanitizers and
# with the standard library's bounds checks; SANITIZERS= builds without the sanitizers on a host whose clang lacks
# their runtime.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
HOST_CC ?= $(if $(wildcard $(XODK_LLVM)/bin/clang),$(XODK_LLVM)/bin/clang,clang)
BUILD := $(XODK)/build/tests/live_host
LIVE := $(XODK)/src/live
ONLINE := $(XODK)/src/online
CRYPTO := $(XODK)/src/crypto
NETWORK := $(XODK)/src/network
TEST := $(XODK)/tests/live_host
LOGON_TEST := $(XODK)/tests/online_logon_host
PRESENCE_TEST := $(XODK)/tests/online_presence_host
MATCHMAKING_TEST := $(XODK)/tests/online_matchmaking_host
SESSIONS_TEST := $(XODK)/tests/online_sessions_host
STATISTICS_TEST := $(XODK)/tests/online_statistics_host
include $(XODK)/tests/common/host_test.mk
SANITIZERS ?= $(HOST_TEST_SANITIZERS)

SOURCES := $(LIVE)/live.cpp $(LIVE)/sessions.cpp $(LIVE)/friends.cpp $(LIVE)/statistics.cpp $(LIVE)/c_api.cpp \
    $(ONLINE)/keys/storage_keys.cpp $(ONLINE)/keys/configuration_sectors.cpp $(ONLINE)/keys/account_records.cpp \
    $(ONLINE)/keys/machine_credentials.cpp $(ONLINE)/keys/account_store.cpp $(ONLINE)/kerberos/der.cpp $(ONLINE)/kerberos/encryption.cpp \
    $(ONLINE)/kerberos/message_parts.cpp $(ONLINE)/kerberos/requests.cpp $(ONLINE)/kerberos/replies.cpp \
    $(ONLINE)/kerberos/service_authentication.cpp $(ONLINE)/kerberos/ticket_cache.cpp $(ONLINE)/ticket_cache/cache_file.cpp \
    $(ONLINE)/ticket_cache/cache_records.cpp $(ONLINE)/ticket_cache/cache_store.cpp $(ONLINE)/gateway/key_exchange.cpp \
    $(ONLINE)/gateway/protected_packet.cpp $(ONLINE)/gateway/control_messages.cpp $(ONLINE)/logon/logon.cpp \
    $(ONLINE)/logon/kerberos_exchanges.cpp $(ONLINE)/logon/gateway_association.cpp $(ONLINE)/logon/nat_detection.cpp $(ONLINE)/services/connection.cpp \
    $(ONLINE)/services/http.cpp $(ONLINE)/services/call.cpp $(ONLINE)/services/service_transport.cpp $(ONLINE)/presence/messages.cpp \
    $(ONLINE)/presence/presence.cpp $(ONLINE)/presence/friend_messages.cpp $(ONLINE)/presence/friends.cpp $(ONLINE)/presence/list_cache.cpp \
    $(ONLINE)/statistics/messages.cpp $(ONLINE)/statistics/statistics.cpp $(ONLINE)/matchmaking/messages.cpp $(ONLINE)/matchmaking/matchmaking.cpp \
    $(ONLINE)/sessions/session_keys.cpp $(ONLINE)/sessions/exchange_messages.cpp $(ONLINE)/sessions/peers.cpp \
    $(ONLINE)/sessions/quality_messages.cpp $(ONLINE)/sessions/quality.cpp $(ONLINE)/sessions/socket_packets.cpp \
    $(ONLINE)/sessions/socket_interface.cpp $(ONLINE)/sessions/bandwidth_limit.cpp \
    $(CRYPTO)/hash/hash.cpp $(CRYPTO)/cipher/cipher.cpp $(CRYPTO)/bignum/bignum.cpp \
    $(LOGON_TEST)/simulated_service.cpp $(PRESENCE_TEST)/simulated_presence.cpp $(MATCHMAKING_TEST)/simulated_matchmaking.cpp \
    $(SESSIONS_TEST)/simulated_console.cpp $(STATISTICS_TEST)/simulated_statistics.cpp $(TEST)/main.cpp
HEADERS := $(LIVE)/live.hpp $(LIVE)/live.h $(LIVE)/sessions.hpp $(LIVE)/sessions.h $(LIVE)/friends.hpp $(LIVE)/friends.h $(LIVE)/statistics.hpp \
    $(LIVE)/statistics.h $(ONLINE)/presence/friends.h $(ONLINE)/presence/list_cache.h $(ONLINE)/statistics/statistics.h \
    $(STATISTICS_TEST)/simulated_statistics.h $(LIVE)/services.h $(LIVE)/sign_in.h $(ONLINE)/byte_fields.h \
    $(ONLINE)/keys/keys.h $(ONLINE)/kerberos/kerberos.h $(ONLINE)/kerberos/der.h $(ONLINE)/kerberos/message_parts.h \
    $(ONLINE)/ticket_cache/ticket_cache.h $(ONLINE)/gateway/gateway.h $(ONLINE)/gateway/bytes.h $(ONLINE)/logon/logon.h \
    $(ONLINE)/services/services.h $(ONLINE)/presence/presence.h $(ONLINE)/matchmaking/matchmaking.h $(ONLINE)/sessions/sessions.h \
    $(ONLINE)/sessions/peers.h $(ONLINE)/sessions/bandwidth_limit.h $(ONLINE)/sessions/quality.h \
    $(ONLINE)/sessions/socket_interface.h $(LOGON_TEST)/simulated_service.h \
    $(PRESENCE_TEST)/simulated_presence.h $(PRESENCE_TEST)/service_test.h $(MATCHMAKING_TEST)/simulated_matchmaking.h \
    $(SESSIONS_TEST)/simulated_console.h $(TEST)/c_checks.h
CRYPTO_HEADERS := $(CRYPTO)/hash/hash.hpp $(CRYPTO)/cipher/cipher.hpp $(CRYPTO)/bignum/bignum.hpp
LIVE_HEADERS := $(LIVE)/live.hpp $(LIVE)/live.h $(LIVE)/sessions.hpp $(LIVE)/sessions.h $(LIVE)/friends.hpp $(LIVE)/friends.h \
    $(LIVE)/statistics.hpp $(LIVE)/statistics.h
NETWORK_HEADERS := $(NETWORK)/network.hpp $(NETWORK)/network.h
# The same switches as make/mbedtls/mbedtls.mk. The link drops what the crypto area does not reach.
MBEDTLS := $(XODK)/third_party/mbedtls
MBEDTLS_FLAGS := -isystem $(MBEDTLS)/include -I$(XODK)/make/mbedtls -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
MBEDTLS_OBJECTS := $(addprefix $(BUILD)/c/,sha256.o sha1.o md5.o sha512.o md.o des.o bignum.o bignum_core.o constant_time.o \
    platform_util.o)
MBEDTLS_OBJECTS += $(BUILD)/c/mbedtls_psa_stubs.o
WARNINGS := -Wall -Wextra -Werror
FLAGS := -O1 -g -pthread $(WARNINGS) $(SANITIZERS) -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE -D_GLIBCXX_ASSERTIONS \
    -I$(BUILD)/include -I$(XODK)/src -I$(TEST) -I$(PRESENCE_TEST) -I$(LOGON_TEST) -I$(MATCHMAKING_TEST) -I$(SESSIONS_TEST) -I$(STATISTICS_TEST) $(MBEDTLS_FLAGS)

.PHONY: all run clean
all: run

# The public headers the code names where the SDK puts them (<xodk/live/live.hpp>, <xodk/crypto/hash.hpp>, ...).
$(BUILD)/include.stamp: $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/crypto $(BUILD)/include/xodk/live $(BUILD)/include/xodk/network
	ln -sf $(CRYPTO_HEADERS) $(BUILD)/include/xodk/crypto/
	ln -sf $(LIVE_HEADERS) $(BUILD)/include/xodk/live/
	ln -sf $(NETWORK_HEADERS) $(BUILD)/include/xodk/network/
	touch $@

$(BUILD)/c/%.o: $(MBEDTLS)/library/%.c $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=gnu11 -O1 -g -w -ffunction-sections $(MBEDTLS_FLAGS) -I$(MBEDTLS)/library -c $< -o $@

# The C API's caller, as a C title compiles it.
$(BUILD)/c_checks.o: $(TEST)/c_checks.c $(TEST)/c_checks.h $(LIVE_HEADERS) $(NETWORK_HEADERS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CC) -std=c17 -pedantic -O1 -g $(WARNINGS) $(SANITIZERS) -I$(BUILD)/include -I$(TEST) -c $< -o $@

# Each source is compiled by itself, so that a change to the test compiles the test alone.
$(BUILD)/objects/%.o: $(XODK)/%.cpp $(HEADERS) $(CRYPTO_HEADERS) $(NETWORK_HEADERS) $(BUILD)/include.stamp $(firstword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) -std=c++23 $(FLAGS) -c $< -o $@

OBJECTS := $(patsubst $(XODK)/%.cpp,$(BUILD)/objects/%.o,$(SOURCES))

$(BUILD)/live_host: $(OBJECTS) $(BUILD)/c_checks.o $(MBEDTLS_OBJECTS)
	$(HOST_CXX) $(FLAGS) $(OBJECTS) $(BUILD)/c_checks.o $(MBEDTLS_OBJECTS) $(HOST_TEST_DROP_UNUSED) -o $@

run: $(BUILD)/live_host
	timeout 300 $(BUILD)/live_host

clean:
	rm -rf $(BUILD)
