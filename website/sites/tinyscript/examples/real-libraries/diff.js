import { diffLines } from "diff";

const before = Array.from({ length: 80 }, (_, i) => `order_${i}: status=pending amount=${1000 + i * 25} region=eu-west`).join("\n");
const after = Array.from({ length: 80 }, (_, i) =>
  i % 7 === 0 ? `order_${i}: status=settled amount=${1000 + i * 25} region=eu-west`
  : i % 19 === 0 ? `order_${i}: status=refunded amount=0 region=us-east`
  : `order_${i}: status=pending amount=${1000 + i * 25} region=eu-west`
).join("\n");

export function main() {
  let changed = 0;
  for (let i = 0; i < 25; i++) {
    const parts = diffLines(before, after);
    for (const p of parts) {
      if (p.added || p.removed) changed += p.count || 0;
    }
  }
  return changed;
}
