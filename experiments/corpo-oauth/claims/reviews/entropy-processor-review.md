# Production entropy boundary

This audit verifies production code calls `crypto.randomBytes(32)` and losslessly encodes the result. Node 24 documentation states this API produces cryptographically strong pseudorandom data, returns the requested bytes synchronously when no callback is supplied, and throws on failure. The dependency contract is the cryptographic assumption; no sample test certifies OS entropy or OpenSSL seeding.

The upstream Google PKCE verifier uses one independently requested 32-byte value, with separate draws for state and nonce. The S256 challenge, not the raw verifier, appears in its request URL. A synthetic CSPRNG exception propagates through each host as an I/O failure and prevents registration success or credential storage.

The much broader credential-guessing obligations oauth21-17-b0482/b0483 remain outside these proposals: credential lifetime, the number of valid credentials, attacker attempts, password policy where applicable, and deployment controls are distinct from selecting a strong primitive. No blanket 2^-128 or 2^-160 end-to-end attacker bound is inferred from 32-byte outputs or distinct samples.

Official source inspected 2026-11-26: https://nodejs.org/download/release/v24.21.0/docs/api/crypto.html#cryptorandombytessize-callback, lines 3609-3635.
