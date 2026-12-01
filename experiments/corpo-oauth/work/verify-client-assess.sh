#!/bin/sh
# verify-client stream: no assessment to record.
#
# The brief (work/VERIFIER-BRIEF.md) records here only implementation-defined
# claims that were not built before and become green through the verifier's
# check of a deployment. The client roles have none: every client claim the
# verifier judges (oauth-client, mcp-client, relying-party, native-application,
# and the publisher of a Client ID Metadata Document) is client behaviour that
# the client charts implement and their own tests prove (work/clients-assess.sh,
# the lab tests). The client-side TLS claims (oauth21-17-b0438, oauth21-13-b0422,
# rfc6750-b0167, rfc6750-b0168, oauth21-13-b0423, rfc8414-b0139, rfc9728-b0117,
# oidc-discovery-b0137) were built in lab/processors.mjs; the verifier checks the
# same behaviour over real TLS, which a coordinator may add as a second test of
# those assessments:
#
#   --tests scenarios/verify-client.xml#verify-client-transport
#
# The verifier does not make a claim green by itself. What it judges, claim by
# claim, is work/verify-client-verify-coverage.xml; the verdicts are
# evidence/verify-client-lab-*.xml and evidence/verify-client-oauth4webapi*.xml.
exit 0
