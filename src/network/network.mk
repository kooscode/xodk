# The network area: the nForce NIC driver, lwIP (unchanged, third_party/lwip) with XODK's port of it
# (src/network/lwip_port), the sockets on it (src/network/sockets.cpp), what SDK code uses on the stack's own thread
# (src/network/stack_thread.cpp), the console's network settings and the network's start; the standard socket functions
# (<sys/socket.h>, <netdb.h>, <winsock2.h>, ...; their headers in src/network/include, staged into the SDK's
# include/stdlib) in src/network/socket_api. libxodk_network.a. lwIP's file list is its own
# (third_party/lwip/src/Filelists.mk).

# Mbed TLS (make/mbedtls/mbedtls.mk) comes in with the crypto area (src/crypto/crypto.mk), included before this file.

LWIPDIR := third_party/lwip/src
include $(XODK)/$(LWIPDIR)/Filelists.mk

# lwIP's inet6.c only defines in6addr_any, which XODK's <netinet/in.h> has its own of (socket_api/address_text.cpp): with
# both in the library, a title that names it did not link.
NETWORK_SOURCES := \
    $(COREFILES) $(CORE4FILES) $(filter-out %/inet6.c,$(CORE6FILES)) $(APIFILES) $(filter-out %/slipif.c,$(NETIFFILES)) \
    src/network/lwip_port/sys_arch.cpp \
    src/network/nic/nic.cpp \
    src/network/nic/shared_card.cpp \
    src/network/nic/lwip_interface.cpp \
    src/network/settings.cpp \
    src/network/network_setup.cpp \
    src/network/sockets.cpp \
    src/network/stack_thread.cpp \
    src/network/socket_api/stack.cpp \
    src/network/socket_api/transfer_errors.cpp \
    src/network/socket_api/socket_functions.cpp \
    src/network/socket_api/waiting.cpp \
    src/network/socket_api/name_lookup.cpp \
    src/network/socket_api/address_text.cpp \
    src/network/socket_api/winsock.cpp \
    src/network/tls/mbedtls_platform.cpp \
    src/network/tls/random.cpp \
    src/network/tls/connection.cpp \
    src/network/tls/https.cpp \
    src/network/c_api.cpp

NETWORK_ARCHIVE := $(LIBRARIES)/libxodk_network.a
NETWORK_OBJECTS := $(call xodk_objects,$(NETWORK_SOURCES))
# Rebuilt when this file's flags or lwIP's options change (lwIP's headers are system headers, which -MMD leaves out).
LWIP_OPTIONS := $(XODK)/src/network/lwip_port/include/lwipopts.h
$(NETWORK_OBJECTS): $(XODK)/src/network/network.mk $(LWIP_OPTIONS)
# XODK's files name their private headers from src ("network/nic/nic_registers.h").
$(call xodk_objects,$(filter src/%,$(NETWORK_SOURCES))): EXTRA_FLAGS := -I$(XODK)/src
# The TLS code is built against Mbed TLS's headers (make/mbedtls/mbedtls.mk), which stay private.
$(call xodk_objects,$(filter src/network/tls/%,$(NETWORK_SOURCES))): EXTRA_FLAGS += $(MBEDTLS_FLAGS)
# lwIP's SO_LINGER code (LWIP_SO_LINGER) writes a comparison in double parentheses.
$(call xodk_objects,$(filter $(LWIPDIR)/%,$(NETWORK_SOURCES))): EXTRA_CFLAGS := -Wno-parentheses-equality
# The DHCP client's DNS servers go to network_setup.cpp, which keeps the title's own in place over a lease's renewal.
$(call xodk_objects,$(LWIPDIR)/core/ipv4/dhcp.c): EXTRA_CFLAGS += -Ddns_setserver=xodk_network_set_dhcp_dns_server
$(NETWORK_ARCHIVE): $(NETWORK_OBJECTS)
XODK_ARCHIVES += $(NETWORK_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/network/network.h:xodk/network/network.h \
    src/network/network.hpp:xodk/network/network.hpp \
    src/network/nic/nic.h:xodk/network/nic.h \
    src/network/nic/nic.hpp:xodk/network/nic.hpp \
    src/network/settings.h:xodk/network/settings.h \
    src/network/settings.hpp:xodk/network/settings.hpp \
    src/network/sockets.h:xodk/network/sockets.h \
    src/network/sockets.hpp:xodk/network/sockets.hpp \
    src/network/tls/tls.h:xodk/network/tls.h \
    src/network/tls/tls.hpp:xodk/network/tls.hpp
