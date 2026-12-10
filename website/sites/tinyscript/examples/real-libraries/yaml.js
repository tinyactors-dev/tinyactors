import { parse } from "yaml";

const config = `
service: billing-api
replicas: 6
env:
  NODE_ENV: production
  REGION: eu-central-1
routes:
  - path: /v1/orders
    timeout_ms: 1500
    retries: 3
    methods: [GET, POST]
  - path: /v1/refunds
    timeout_ms: 2500
    retries: 1
    methods: [POST]
limits:
  fuel_per_request: 250000
  max_session_bytes: 1800
`;

export function main() {
  let sum = 0;
  for (let i = 0; i < 30; i++) {
    const doc = parse(config);
    sum += doc.replicas + doc.routes.length + doc.routes[0].timeout_ms + doc.limits.max_session_bytes;
  }
  return sum;
}
