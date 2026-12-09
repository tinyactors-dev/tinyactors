#include "sha256.h"

/* FIPS 180-4, 4.2.2: the first 32 bits of the fractional parts of the cube roots of the first 64 primes. */
static const uint32_t ta_sha256_rounds[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

/* 5.3.3: the first 32 bits of the fractional parts of the square roots of the first 8 primes. */
static const uint32_t ta_sha256_initial[8] = {
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

static uint32_t ta_rotate(uint32_t word, unsigned count)
{
    return word >> count | word << (32u - count);
}

/* 6.2.2: one block into the state. */
static void ta_sha256_compress(uint32_t state[8], const uint8_t block[TA_SHA256_BLOCK])
{
    uint32_t schedule[64];
    for (unsigned t = 0; t < 16; ++t)
        schedule[t] = (uint32_t)block[4 * t] << 24 | (uint32_t)block[4 * t + 1] << 16 |
            (uint32_t)block[4 * t + 2] << 8 | block[4 * t + 3];
    for (unsigned t = 16; t < 64; ++t) {
        uint32_t low = ta_rotate(schedule[t - 15], 7) ^ ta_rotate(schedule[t - 15], 18) ^ schedule[t - 15] >> 3;
        uint32_t high = ta_rotate(schedule[t - 2], 17) ^ ta_rotate(schedule[t - 2], 19) ^ schedule[t - 2] >> 10;
        schedule[t] = high + schedule[t - 7] + low + schedule[t - 16];
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned t = 0; t < 64; ++t) {
        uint32_t first = h + (ta_rotate(e, 6) ^ ta_rotate(e, 11) ^ ta_rotate(e, 25)) + ((e & f) ^ (~e & g)) +
            ta_sha256_rounds[t] + schedule[t];
        uint32_t second = (ta_rotate(a, 2) ^ ta_rotate(a, 13) ^ ta_rotate(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + first;
        d = c;
        c = b;
        b = a;
        a = first + second;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void ta_sha256_begin(ta_sha256 *hash)
{
    ta_copy(hash->state, ta_sha256_initial, sizeof hash->state);
    hash->length = 0;
}

void ta_sha256_add(ta_sha256 *hash, ta_bytes bytes)
{
    size_t taken = 0;
    while (taken < bytes.length) {
        size_t used = (size_t)(hash->length % TA_SHA256_BLOCK);
        size_t step = TA_SHA256_BLOCK - used < bytes.length - taken ? TA_SHA256_BLOCK - used : bytes.length - taken;
        if (used == 0 && step == TA_SHA256_BLOCK) ta_sha256_compress(hash->state, bytes.data + taken);
        else {
            ta_copy(hash->block + used, bytes.data + taken, step);
            if (used + step == TA_SHA256_BLOCK) ta_sha256_compress(hash->state, hash->block);
        }
        taken += step;
        hash->length += step;
    }
}

/* 5.1.1: a one bit, zeros, and the message's length in bits, big-endian. */
void ta_sha256_end(ta_sha256 *hash, ta_digest *digest)
{
    uint64_t bits = hash->length * 8;
    size_t used = (size_t)(hash->length % TA_SHA256_BLOCK);
    hash->block[used++] = 0x80;
    if (used > TA_SHA256_BLOCK - 8) {
        ta_zero(hash->block + used, TA_SHA256_BLOCK - used);
        ta_sha256_compress(hash->state, hash->block);
        used = 0;
    }
    ta_zero(hash->block + used, TA_SHA256_BLOCK - 8 - used);
    for (unsigned i = 0; i < 8; ++i) hash->block[TA_SHA256_BLOCK - 1 - i] = (uint8_t)(bits >> (8 * i));
    ta_sha256_compress(hash->state, hash->block);
    for (unsigned i = 0; i < 8; ++i)
        for (unsigned k = 0; k < 4; ++k) digest->bytes[4 * i + k] = (uint8_t)(hash->state[i] >> (24 - 8 * k));
}

/* RFC 2104: H(K ^ opad, H(K ^ ipad, text)), a key longer than a block hashed first. */
void ta_hmac_begin(ta_hmac *hmac, ta_bytes key)
{
    uint8_t padded[TA_SHA256_BLOCK];
    ta_zero(padded, sizeof padded);
    if (key.length > TA_SHA256_BLOCK) {
        ta_digest hashed;
        ta_sha256_begin(&hmac->inner);
        ta_sha256_add(&hmac->inner, key);
        ta_sha256_end(&hmac->inner, &hashed);
        ta_copy(padded, hashed.bytes, sizeof hashed.bytes);
    } else if (key.length) ta_copy(padded, key.data, key.length);
    uint8_t inner_key[TA_SHA256_BLOCK];
    for (unsigned i = 0; i < TA_SHA256_BLOCK; ++i) {
        inner_key[i] = (uint8_t)(padded[i] ^ 0x36);
        hmac->outer_key[i] = (uint8_t)(padded[i] ^ 0x5c);
    }
    ta_sha256_begin(&hmac->inner);
    ta_sha256_add(&hmac->inner, (ta_bytes){inner_key, sizeof inner_key});
}

void ta_hmac_add(ta_hmac *hmac, ta_bytes bytes)
{
    ta_sha256_add(&hmac->inner, bytes);
}

void ta_hmac_end(ta_hmac *hmac, ta_digest *digest)
{
    ta_digest inner;
    ta_sha256_end(&hmac->inner, &inner);
    ta_sha256 outer;
    ta_sha256_begin(&outer);
    ta_sha256_add(&outer, (ta_bytes){hmac->outer_key, sizeof hmac->outer_key});
    ta_sha256_add(&outer, (ta_bytes){inner.bytes, sizeof inner.bytes});
    ta_sha256_end(&outer, digest);
}
