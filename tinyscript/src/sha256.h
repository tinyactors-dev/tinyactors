/* SHA-256 (FIPS 180-4) and HMAC-SHA-256 (RFC 2104), freestanding: a program's fingerprint and the
 * trailer of a session offload (d-session-offload). */
#ifndef TA_TINYSCRIPT_SHA256_H
#define TA_TINYSCRIPT_SHA256_H

#include "internal.h"

enum { TA_DIGEST_BYTES = 32, TA_SHA256_BLOCK = 64 };

typedef struct { uint8_t bytes[TA_DIGEST_BYTES]; } ta_digest;

/* A hash under way: its state, the bytes taken so far, and the block not yet compressed. */
typedef struct {
    uint32_t state[8];
    uint64_t length;
    uint8_t block[TA_SHA256_BLOCK];
} ta_sha256;

void ta_sha256_begin(ta_sha256 *hash);
void ta_sha256_add(ta_sha256 *hash, ta_bytes bytes);
void ta_sha256_end(ta_sha256 *hash, ta_digest *digest);

/* An HMAC under way: the inner hash, and the outer hash's key block. */
typedef struct {
    ta_sha256 inner;
    uint8_t outer_key[TA_SHA256_BLOCK];
} ta_hmac;

void ta_hmac_begin(ta_hmac *hmac, ta_bytes key);
void ta_hmac_add(ta_hmac *hmac, ta_bytes bytes);
void ta_hmac_end(ta_hmac *hmac, ta_digest *digest);

#endif
