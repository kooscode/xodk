// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The PSA functions and the table that the parts of Mbed TLS in the host tests name and never reach: md.c's mapping of
// PSA errors, and in pk.c, pk_wrap.c and pkparse.c the keys held by PSA. XODK's configuration builds those paths, the
// hashes, HMACs and RSA public keys of the tests run in software, and the tests leave Mbed TLS's PSA core out. A linker
// that resolves every symbol before it drops unreferenced code (Apple's ld, lld for Windows) needs them defined; one
// that is called ends the test.

#include <cstdlib>

#include <mbedtls/ecp.h>
#include <psa/crypto.h>

extern "C" {

// Two headers written for Mbed TLS's C sources, without C linkage of their own: the second is the library's own
// (third_party/mbedtls/library) and declares the error mapping.
#include <mbedtls/psa_util.h>
#include "psa_util_internal.h"

const mbedtls_error_pair_t psa_to_md_errors[4] = {};

int psa_generic_status_to_mbedtls(psa_status_t status)
{
    std::abort();
}

int psa_status_to_mbedtls(psa_status_t status, const mbedtls_error_pair_t *local_translations, size_t local_errors_num,
                          int (*fallback_f)(psa_status_t))
{
    std::abort();
}

int psa_pk_status_to_mbedtls(psa_status_t status)
{
    std::abort();
}

int mbedtls_psa_get_random(void *p_rng, unsigned char *output, size_t output_size)
{
    std::abort();
}

psa_ecc_family_t mbedtls_ecc_group_to_psa(mbedtls_ecp_group_id grpid, size_t *bits)
{
    std::abort();
}

mbedtls_ecp_group_id mbedtls_ecc_group_from_psa(psa_ecc_family_t family, size_t bits)
{
    std::abort();
}

psa_status_t psa_get_key_attributes(mbedtls_svc_key_id_t key, psa_key_attributes_t *attributes)
{
    std::abort();
}

void psa_reset_key_attributes(psa_key_attributes_t *attributes)
{
    std::abort();
}

psa_status_t psa_import_key(const psa_key_attributes_t *attributes, const uint8_t *data, size_t data_length, mbedtls_svc_key_id_t *key)
{
    std::abort();
}

psa_status_t psa_export_key(mbedtls_svc_key_id_t key, uint8_t *data, size_t data_size, size_t *data_length)
{
    std::abort();
}

psa_status_t psa_export_public_key(mbedtls_svc_key_id_t key, uint8_t *data, size_t data_size, size_t *data_length)
{
    std::abort();
}

}  // extern "C"
