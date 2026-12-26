# The Live sign-in test's title (tests/live_signin/run_in_xemu.py runs it in xemu against a service on this PC; on a
# console, deploy build/xbox/ and read the debug output). It uses the public API alone.
# It signs in for real: the machine's account in the configuration sector, the ticket files under E:\CACHE and the
# console's clock may change. The runner works on a copy of the xemu folder; on a console, use one whose accounts
# and clock may change.
XODK_TITLE := Live sign-in test
XODK_TITLE_ID := XO-986
# The version the title's certificate carries and the service is told (run_in_xemu.py reads it back from the XBE).
XODK_TITLE_VERSION := 3
XODK_SOURCES := main.cpp

# The DNS server that answers the names of the service's servers, when it is not one the console's network settings
# name: the network is then started with the console's settings and this server. xemu's guest sees the PC as 10.0.2.2.
# Empty: the console's own DNS servers, as a title signs in.
LIVE_SIGNIN_DNS ?=
XODK_CXXFLAGS_EXTRA += -DLIVE_SIGNIN_DNS='"$(LIVE_SIGNIN_DNS)"'

# Seconds the title stays signed in and watches the connection: the gateway answers a pulse every few seconds.
LIVE_SIGNIN_WATCH_SECONDS ?= 15
XODK_CXXFLAGS_EXTRA += -DLIVE_SIGNIN_WATCH_SECONDS=$(LIVE_SIGNIN_WATCH_SECONDS)

# Seconds between the state lines the title prints from its start (every thread's stack, the DPC stack, the free
# memory; <xodk/debug/output.hpp>). 0 or empty: none.
LIVE_SIGNIN_STATE_LINES ?= 0
XODK_CXXFLAGS_EXTRA += -DLIVE_SIGNIN_STATE_LINES=$(if $(LIVE_SIGNIN_STATE_LINES),$(LIVE_SIGNIN_STATE_LINES),0)

# Seconds for which the title, after its checks, keeps the network busy: it signs in, changes the user's state every
# second for ten, signs out, and starts over. For a run that watches the stacks under a console's interrupt load.
# 0 or empty: the title ends with its checks.
LIVE_SIGNIN_BUSY_SECONDS ?= 0
XODK_CXXFLAGS_EXTRA += -DLIVE_SIGNIN_BUSY_SECONDS=$(if $(LIVE_SIGNIN_BUSY_SECONDS),$(LIVE_SIGNIN_BUSY_SECONDS),0)

include ../console_test.mk
