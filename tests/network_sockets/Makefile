XODK_TITLE := Network test
XODK_TITLE_ID := XO-950
XODK_SOURCES := main.cpp posix_checks.cpp winsock_checks.cpp tls_checks.cpp rsa_checks.cpp cryptography_benchmark.cpp
XODK_CA_BUNDLE := yes
# The test authority and the RSA server's certificate and key (the console's own TLS server uses them), as D:\certificates\... Throwaway keys, never committed:
# make_certificates.py makes them (with openssl) the first time the test is built.
XODK_DISC_FILES := certificates/test_ca.pem certificates/server_rsa.pem certificates/server_rsa.key
# The RSA server's public key and its signatures over the test authority's file, for the RSA checks.
XODK_DISC_FILES += certificates/server_rsa_public.pem certificates/test_ca_pss.sig certificates/test_ca_pkcs1.sig
# The benchmark calls Mbed TLS itself, with the SDK's configuration (its headers are not in the SDK).
XODK_CXXFLAGS_EXTRA := -isystem $(CURDIR)/../../third_party/mbedtls/include -I$(CURDIR)/../../make/mbedtls \
    -DMBEDTLS_CONFIG_FILE='"xodk_mbedtls_config.h"'
# On a console the PC is at its LAN address: make NETWORK_TEST_HOST=192.0.2.1 (host_servers.py --bind 192.0.2.1).
ifneq ($(NETWORK_TEST_HOST),)
XODK_CXXFLAGS_EXTRA += -DNETWORK_TEST_HOST='"$(NETWORK_TEST_HOST)"'
endif
include ../console_test.mk

# The test's keys and certificates (after the include, so `make` keeps its default goal).
# One run makes them all: the other files wait for the first.
$(CURDIR)/certificates/server_rsa.pem $(CURDIR)/certificates/server_rsa.key: $(CURDIR)/certificates/test_ca.pem
$(CURDIR)/certificates/server_rsa_public.pem: $(CURDIR)/certificates/server_rsa.key
	$(QUIET)timeout 60 openssl pkey -in $< -pubout -out $@
$(CURDIR)/certificates/test_ca_pss.sig: $(CURDIR)/certificates/server_rsa.key $(CURDIR)/certificates/test_ca.pem
	$(QUIET)timeout 60 openssl dgst -sha256 -sign $< -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 -out $@ $(CURDIR)/certificates/test_ca.pem
$(CURDIR)/certificates/test_ca_pkcs1.sig: $(CURDIR)/certificates/server_rsa.key $(CURDIR)/certificates/test_ca.pem
	$(QUIET)timeout 60 openssl dgst -sha256 -sign $< -out $@ $(CURDIR)/certificates/test_ca.pem
$(CURDIR)/certificates/test_ca.pem:
	@echo "[ CERT ] the test's throwaway certificates (make_certificates.py)"
	$(QUIET)timeout 300 python3 -I make_certificates.py $(if $(NETWORK_TEST_HOST),--address $(NETWORK_TEST_HOST))
