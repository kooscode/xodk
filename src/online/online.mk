# The online area: what a console keeps for signing in to an online service (src/online/keys), the Kerberos messages of
# the sign-in (src/online/kerberos), the tickets kept on the hard disk between runs (src/online/ticket_cache) and the
# security gateway's packet layer (src/online/gateway), the sign-in that drives them (src/online/logon), the requests a
# signed-in console sends to the services behind the gateway (src/online/services), the clients of those services
# (src/online/presence, src/online/matchmaking, src/online/statistics) and the sessions consoles hold with each other,
# with the interface that carries a title's sockets over them (src/online/sessions), on the crypto area's hashes,
# ciphers and big numbers and the network area's stack. Its headers are private.
# libxodk_online.a, merged into libxodk.a.

ONLINE_SOURCES := \
    src/online/keys/storage_keys.cpp \
    src/online/keys/configuration_sectors.cpp \
    src/online/keys/account_records.cpp \
    src/online/keys/machine_credentials.cpp \
    src/online/keys/account_store.cpp \
    src/online/keys/console_access.cpp \
    src/online/kerberos/der.cpp \
    src/online/kerberos/encryption.cpp \
    src/online/kerberos/message_parts.cpp \
    src/online/kerberos/requests.cpp \
    src/online/kerberos/replies.cpp \
    src/online/kerberos/service_authentication.cpp \
    src/online/kerberos/ticket_cache.cpp \
    src/online/ticket_cache/cache_file.cpp \
    src/online/ticket_cache/cache_records.cpp \
    src/online/ticket_cache/cache_store.cpp \
    src/online/ticket_cache/console_storage.cpp \
    src/online/gateway/key_exchange.cpp \
    src/online/gateway/protected_packet.cpp \
    src/online/gateway/control_messages.cpp \
    src/online/logon/logon.cpp \
    src/online/logon/kerberos_exchanges.cpp \
    src/online/logon/gateway_association.cpp \
    src/online/logon/nat_detection.cpp \
    src/online/logon/console_services.cpp \
    src/online/services/connection.cpp \
    src/online/services/http.cpp \
    src/online/services/call.cpp \
    src/online/services/service_transport.cpp \
    src/online/presence/messages.cpp \
    src/online/presence/presence.cpp \
    src/online/presence/friend_messages.cpp \
    src/online/presence/friends.cpp \
    src/online/presence/list_cache.cpp \
    src/online/matchmaking/messages.cpp \
    src/online/matchmaking/matchmaking.cpp \
    src/online/statistics/messages.cpp \
    src/online/statistics/statistics.cpp \
    src/online/sessions/session_keys.cpp \
    src/online/sessions/exchange_messages.cpp \
    src/online/sessions/bandwidth_limit.cpp \
    src/online/sessions/peers.cpp \
    src/online/sessions/quality_messages.cpp \
    src/online/sessions/quality.cpp \
    src/online/sessions/socket_packets.cpp \
    src/online/sessions/socket_interface.cpp \
    src/online/sessions/console_stack.cpp

ONLINE_ARCHIVE := $(LIBRARIES)/libxodk_online.a
ONLINE_OBJECTS := $(call xodk_objects,$(ONLINE_SOURCES))
# Rebuilt when this file's flags change.
$(ONLINE_OBJECTS): $(XODK)/src/online/online.mk
$(ONLINE_ARCHIVE): $(ONLINE_OBJECTS)
XODK_ARCHIVES += $(ONLINE_ARCHIVE)
