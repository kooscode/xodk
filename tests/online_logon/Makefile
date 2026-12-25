XODK_TITLE := Online logon test
XODK_TITLE_ID := XO-975
XODK_SOURCES := main.cpp
# The online area's headers are private: the test names them from src, as the SDK's own code does.
XODK_CXXFLAGS_EXTRA := -I$(CURDIR)/../../src

# The DNS server that answers the sign-in's three names: the service under test. The default is the PC as xemu's
# guest sees it; on a console: make ONLINE_LOGON_DNS=192.0.2.1
ONLINE_LOGON_DNS ?= 10.0.2.2
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_DNS='"$(ONLINE_LOGON_DNS)"'

# The services asked for, separated by commas. Presence (1) is what a sign-in holds its gateway association for.
ONLINE_LOGON_SERVICES ?= 1
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_SERVICES='$(ONLINE_LOGON_SERVICES)'

# yes: the sign-in writes what a title's does (the machine account's sector, the ticket cache files, the clock).
# Otherwise all three stay in memory and the console is left as it was.
ifeq ($(ONLINE_LOGON_REAL_WRITES),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_REAL_WRITES=1
endif

# yes: prints the console's serial number, keys and Ethernet address, which a test service must be told before it
# knows the console. Only for a console whose keys may be shown (an emulator's).
ifeq ($(ONLINE_LOGON_PRINT_IDENTITY),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_PRINT_IDENTITY=1
endif

# yes: prints what the console's configuration sectors hold of accounts before the sign-in: each sector's frame and
# checks, the user index entry by entry, and each user slot's record with the result of every check on it. No key
# and no signature is printed.
ifeq ($(ONLINE_LOGON_DUMP_ACCOUNTS),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_DUMP_ACCOUNTS=1
endif

# yes: the sign-in fetches new tickets whatever the cache holds.
ifeq ($(ONLINE_LOGON_SKIP_CACHE),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_SKIP_CACHE=1
endif

# How many times the console signs in, one after another. The sign-ins after the first use the stored machine account
# and, without ONLINE_LOGON_SKIP_CACHE, the cached tickets: each is one key exchange with the gateway.
ONLINE_LOGON_SIGN_INS ?= 1
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_SIGN_INS=$(ONLINE_LOGON_SIGN_INS)

# Seconds the sign-in's clock starts away from the console's, for a server to correct (not with real writes, which
# use the console's clock as it is).
ONLINE_LOGON_CLOCK_OFFSET ?= 0
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_CLOCK_OFFSET=$(ONLINE_LOGON_CLOCK_OFFSET)

# The packets from the gateway the test waits for on the established association: the gateway answers each pulse.
ONLINE_LOGON_WATCHED_PACKETS ?= 2
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_WATCHED_PACKETS=$(ONLINE_LOGON_WATCHED_PACKETS)

# yes: after the sign-in and the presence step the title advertises a session with the matchmaking service, searches
# for it, updates it, searches again, deletes it and searches once more. The sign-in then asks for the matchmaking
# service besides ONLINE_LOGON_SERVICES.
ifeq ($(ONLINE_LOGON_MATCHMAKING),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_MATCHMAKING=1
endif

# yes: after the sign-in and the presence step the title writes stats for its user on a leaderboard, reads them back,
# reads the board's first page, tries to reset another user's entry, resets its own and reads both once more. The sign-in then asks for the statistics service
# besides ONLINE_LOGON_SERVICES.
ifeq ($(ONLINE_LOGON_STATISTICS),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_STATISTICS=1
endif

# yes: in the presence step the title keeps its user's friends list for a while (fetching what the service queues),
# mutes and unmutes an invented user and sends that user a friend request.
ifeq ($(ONLINE_LOGON_FRIENDS),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_FRIENDS=1
endif

# host or guest: the title is one of two consoles whose users are friends, run side by side (run_pair.py). Both sign in,
# tell the presence service about their user and keep the friends list. The host writes stats, waits for the guest,
# advertises a session, invites the guest, updates the session after the guest's answer, deletes it and waits for the
# guest to leave; the guest waits for the host's session, searches for it, answers the invite, watches the update and
# the delete and reads the board. Each waits for the other through what the service brings it, with a time limit.
ifneq ($(filter host guest,$(ONLINE_LOGON_ROLE)),)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_PAIR=1 -DONLINE_LOGON_MATCHMAKING=1 -DONLINE_LOGON_STATISTICS=1
ifeq ($(ONLINE_LOGON_ROLE),host)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_ROLE_HOST=1
endif
endif

# yes, with a role: the two consoles also talk to each other. The host registers its session's key, listens for
# quality probes and opens a datagram socket and a listener; the guest, with the search's result, measures the
# connection to the host, gets the host's secure address and uses sockets to it: datagrams that wait for the key
# exchange they start, datagrams timed one by one, the largest datagram and one too long, a stream over a connection
# and back, and what the sockets see when it gives the key back. The sessions' datagrams are handled on the network's
# thread. This needs two consoles that reach each other: two emulators behind one emulated NAT each do not, unless
# run_pair.py gives each a public address (--separate-addresses).
ifeq ($(ONLINE_LOGON_PEER),yes)
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_PEER=1
endif

# The host's console address as 72 hexadecimal digits, for the guest to use in place of the address in the search's
# result when a service under test does not give the host's own back. Empty: the search's result.
ONLINE_LOGON_PEER_HOST_ADDRESS ?=
XODK_CXXFLAGS_EXTRA += -DONLINE_LOGON_PEER_HOST_ADDRESS='"$(ONLINE_LOGON_PEER_HOST_ADDRESS)"'

include ../console_test.mk
