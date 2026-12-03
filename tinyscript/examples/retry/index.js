import { nextDelay } from "./policy.js";

export function main() {
  let total = 0;
  let attempt = 0;
  while (attempt < 5) {
    total += nextDelay(attempt);
    attempt += 1;
  }
  return total;
}
