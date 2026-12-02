#!/bin/sh
# Ledger stream, second part (docs/PLAN.md, decision 18): the five attestation
# claims left unbuilt by work/ledger-assess.sh. Run from the project directory:
#   sh work/ledger-final-assess.sh
#   ASSESSMENTS=/path/to/copy.xml sh work/ledger-final-assess.sh
set -e
FILE=${ASSESSMENTS:-claims/assessments.xml}
A="python3 scripts/assess.py --add --file $FILE"
L=scenarios/ledger.xml
LAB=scenarios/lab-ledger.xml

$A --claims client-attestation-12-b0096 --applicability resource-server \
 --reason "Behind resource-client-attestation the protected resource checks a Client Attestation and its PoP JWT (audience: the resource identifier; the attestation's subject the client the access token was issued to). Where the deployment requires challenges, a PoP without one, or with one used before or never given, is answered with 401, use_attestation_challenge in WWW-Authenticate and a fresh challenge in OAuth-Client-Attestation-Challenge; a resource that requires attestations asks a request without one the same way. A strict profile ignores the headers." \
 --impl charts/resource-attestation.scxml#popSignature charts/resource-attestation.scxml#challengeLoad charts/resource-attestation.scxml#issue charts/resource.scxml#attestation charts/resource.scxml#attestationRefused gateway.mjs protocol/policy.js \
 --tests $L#client-attestation-12-resource
$A --claims client-attestation-12-b0179 --applicability oauth-client \
 --reason "The lab's attested instance gets its tokens through the device grant and so holds a refresh token, which the server binds to its instance key. It records with each bound artifact the key it is bound to (the thumbprint of its attestation's cnf key); before refreshing it asks its attester for an attestation of the key the platform holds now, refreshes while the key is the same, and when the platform has replaced it discards the access and refresh tokens bound to the old key without presenting them." \
 --impl charts/instance-client.scxml#attestedKey charts/instance-client.scxml#keyThumbprint charts/instance-client.scxml#keyCheck charts/instance-client.scxml#rotated charts/instance-client.scxml#requestToken lab/instance-client.mjs \
 --tests $LAB#lab-instance-artifacts
$A --claims client-attestation-12-b0195 --applicability oauth-client \
 --reason "The lab's instance holds an instance key per authorization server (lab processors' instanceKeys, chosen by the audience of each proof), and its attester issues each server's attestation for that server's key: between two servers no attestation and no cnf key is shared, each server sees one key only, and their access tokens are bound to different keys." \
 --impl charts/instance-client.scxml#attest lab/instance-client.mjs lab/processors.mjs \
 --tests $LAB#lab-instance-per-server
$A --claims client-attestation-12-b0203 \
 --reason "Replay detection uses the recommended options: the list of witnessed PoP jti values per client (a replayed PoP is refused) and challenges from the challenge endpoint, each used once (a PoP replayed with its challenge is refused); the third option, challenges bound to a client instance session, is one of these alternatives and is not needed beside them." \
 --impl charts/client-auth.scxml#attestationPopReplay charts/client-auth.scxml#challengeLoad charts/client-auth.scxml#challengeUse charts/attestation-challenge.scxml#saveChallenge \
 --tests $L#client-attestation-12-replay $L#client-attestation-12-method $L#client-attestation-12-challenge
$A --claims client-attestation-12-b0184 \
 --reason "Accepted deviation (decision 18): seen values are kept in the store's key-value namespaces (a hash map in the deterministic and lab stores, a SQLite primary-key index in production) rather than a trie. They give what the trie is recommended for: a value is found by its exact key only, never by a prefix or in another namespace, a second insert fails, and collection deletes exactly the values past their window, in all three stores." \
 --impl adapters.mjs testing/deterministic-adapters.mjs lab/processors.mjs charts/maintenance-cycle.scxml#collect \
 --tests $L#client-attestation-12-seen-values
