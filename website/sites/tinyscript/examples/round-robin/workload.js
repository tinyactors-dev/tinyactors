let count = 0;
let tokens = 100;
let risk = 0;
let tier = 0;
let last = 0;

export function init(seed) {
  count = 0;
  tokens = 100 + (seed % 50);
  risk = seed % 7;
  tier = 0;
  last = seed;
  return tokens + risk;
}

export function tick(amount) {
  count += 1;
  tokens -= amount;
  if (tokens < 0) {
    tokens += 100;
    risk += 3;
  } else if (risk > 0 && (count & 3) === 0) {
    risk -= 1;
  }
  tier = risk >= 6 ? 2 : risk >= 3 ? 1 : 0;
  last = (last * 31 + amount + tier) & 0x7fffffff;
  return count + tokens + risk * 16 + tier * 64 + (last & 255);
}
