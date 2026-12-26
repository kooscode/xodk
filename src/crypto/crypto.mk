# The crypto area: hashes (src/crypto/hash, xodk::crypto::hash), the older ciphers (src/crypto/cipher), big-number
# arithmetic (src/crypto/bignum) and RSA with a public key (src/crypto/rsa) on Mbed TLS (make/mbedtls/mbedtls.mk, included here
# for this area and the network area's TLS), whose names and headers stay private. libxodk_crypto.a, merged into
# libxodk.a.

include $(XODK)/make/mbedtls/mbedtls.mk

CRYPTO_SOURCES := \
    src/crypto/hash/hash.cpp \
    src/crypto/hash/c_api.cpp \
    src/crypto/cipher/cipher.cpp \
    src/crypto/cipher/c_api.cpp \
    src/crypto/bignum/bignum.cpp \
    src/crypto/bignum/c_api.cpp \
    src/crypto/rsa/rsa.cpp \
    src/crypto/rsa/console_platform.cpp \
    src/crypto/rsa/c_api.cpp

CRYPTO_ARCHIVE := $(LIBRARIES)/libxodk_crypto.a
CRYPTO_OBJECTS := $(call xodk_objects,$(CRYPTO_SOURCES))
# Rebuilt when this file's flags change.
$(CRYPTO_OBJECTS): $(XODK)/src/crypto/crypto.mk
$(call xodk_objects,src/crypto/hash/hash.cpp src/crypto/cipher/cipher.cpp src/crypto/bignum/bignum.cpp): EXTRA_FLAGS := $(MBEDTLS_FLAGS)
# RSA names its private header from src ("crypto/rsa/platform.h"), and its platform file the TLS code's, whose mutexes and random
# generator it uses.
$(call xodk_objects,src/crypto/rsa/rsa.cpp): EXTRA_FLAGS := $(MBEDTLS_FLAGS) -I$(XODK)/src
$(call xodk_objects,src/crypto/rsa/console_platform.cpp): EXTRA_FLAGS := -I$(XODK)/src
$(CRYPTO_ARCHIVE): $(CRYPTO_OBJECTS)
XODK_ARCHIVES += $(CRYPTO_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/crypto/hash/hash.h:xodk/crypto/hash.h \
    src/crypto/hash/hash.hpp:xodk/crypto/hash.hpp \
    src/crypto/cipher/cipher.h:xodk/crypto/cipher.h \
    src/crypto/cipher/cipher.hpp:xodk/crypto/cipher.hpp \
    src/crypto/bignum/bignum.h:xodk/crypto/bignum.h \
    src/crypto/bignum/bignum.hpp:xodk/crypto/bignum.hpp \
    src/crypto/rsa/rsa.h:xodk/crypto/rsa.h \
    src/crypto/rsa/rsa.hpp:xodk/crypto/rsa.hpp
