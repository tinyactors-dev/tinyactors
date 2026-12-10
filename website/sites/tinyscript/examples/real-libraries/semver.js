import semver from "semver";

const versions = ["1.0.0", "1.2.3", "2.0.0-beta.1", "2.1.4", "2.4.0", "3.0.0", "2.3.9", "1.9.9"];
const ranges = ["^2.0.0", ">=1.2.0 <3.0.0", "~2.1.0", "2.x", "^1.0.0 || ^2.3.0"];

export function main() {
  let hits = 0;
  for (let i = 0; i < 50; i++) {
    for (const r of ranges) {
      const best = semver.maxSatisfying(versions, r);
      if (best) hits += semver.major(best) * 10 + semver.minor(best);
    }
  }
  return hits;
}
