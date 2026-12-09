/* Session offloading (ADR 0026): the hashes that bind an offload, then offload and reload. */
#include "support.h"

/* A digest's 64 hexadecimal digits. */
static bool digest_is(const ta_digest *digest, const char *hex)
{
    for (unsigned i = 0; i < TA_DIGEST_BYTES; ++i) {
        unsigned byte;
        if (sscanf(hex + 2 * i, "%2x", &byte) != 1 || byte != digest->bytes[i]) return false;
    }
    return true;
}

static ta_digest sha256_of(ta_bytes bytes)
{
    ta_sha256 hash;
    ta_digest digest;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, bytes);
    ta_sha256_end(&hash, &digest);
    return digest;
}

/* FIPS 180-4's examples (one block, two blocks, empty), and the two-block message taken a byte at a
 * time and in uneven pieces, which must hash as it does whole. */
static int sha256_vectors(regions memory)
{
    (void)memory;
    static const char two_blocks[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const char two_blocks_hex[] = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
    ta_digest abc = sha256_of(ta_text("abc")), empty = sha256_of(ta_text("")), two = sha256_of(ta_text(two_blocks));
    ta_sha256 hash;
    ta_digest bytewise, pieces;
    ta_sha256_begin(&hash);
    for (size_t i = 0; i < sizeof two_blocks - 1; ++i) ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + i, 1});
    ta_sha256_end(&hash, &bytewise);
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks, 3});
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + 3, 50});
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + 53, sizeof two_blocks - 54});
    ta_sha256_end(&hash, &pieces);
    /* A million 'a's: many whole blocks through the fast path. */
    static uint8_t million[1000000];
    memset(million, 'a', sizeof million);
    ta_digest many = sha256_of((ta_bytes){million, sizeof million});
    return check(digest_is(&abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") &&
                 digest_is(&empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") &&
                 digest_is(&two, two_blocks_hex) && digest_is(&bytewise, two_blocks_hex) && digest_is(&pieces, two_blocks_hex) &&
                 digest_is(&many, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"),
                 "SHA-256 gives FIPS 180-4's digests, whole or in pieces");
}

/* RFC 4231's test cases 2 (a short key) and 6 (a key longer than a block, hashed first). */
static int hmac_vectors(regions memory)
{
    (void)memory;
    ta_hmac hmac;
    ta_digest short_key, long_key;
    ta_hmac_begin(&hmac, ta_text("Jefe"));
    ta_hmac_add(&hmac, ta_text("what do ya want "));
    ta_hmac_add(&hmac, ta_text("for nothing?"));
    ta_hmac_end(&hmac, &short_key);
    uint8_t key[131];
    memset(key, 0xaa, sizeof key);
    ta_hmac_begin(&hmac, (ta_bytes){key, sizeof key});
    ta_hmac_add(&hmac, ta_text("Test Using Larger Than Block-Size Key - Hash Key First"));
    ta_hmac_end(&hmac, &long_key);
    return check(digest_is(&short_key, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") &&
                 digest_is(&long_key, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"),
                 "HMAC-SHA-256 gives RFC 4231's digests");
}

/* A program's hash is SHA-256 of its image: two programs of one source agree, another source's
 * differs. Programs of the same intrinsics share the image heap's digest, so the runtime ABI hash is
 * the same for both sources. */
static int program_fingerprints(regions memory)
{
    static const char order[] = "export function main() { return 1; }";
    static const char refund[] = "export function main() { return 2; }";
    const ta_tinyscript_program *first = prepare_source(memory, (ta_tinyscript_source){ta_text("order.ts"), ta_text(order)});
    if (!check(first != NULL, "prepare the first program")) return 0;
    ta_digest first_hash = first->program_hash, first_abi;
    uint64_t first_image = first->image_digest;
    ta_runtime_abi_hash(first, &first_abi);
    const ta_tinyscript_program *again = prepare_source(memory, (ta_tinyscript_source){ta_text("order.ts"), ta_text(order)});
    bool same = again && !memcmp(&again->program_hash, &first_hash, sizeof first_hash);
    const ta_tinyscript_program *other = prepare_source(memory, (ta_tinyscript_source){ta_text("refund.ts"), ta_text(refund)});
    ta_digest other_abi;
    if (other) ta_runtime_abi_hash(other, &other_abi);
    return check(same && other && memcmp(&other->program_hash, &first_hash, sizeof first_hash) != 0 &&
                 other->image_digest == first_image && first_image != 0 && !memcmp(&other_abi, &first_abi, sizeof first_abi),
                 "a program's hash names its image, and its image heap's digest its intrinsics");
}

#include "embedding/offload.inc"
