// What a cart owes: its net total, and the total with tax.
import { rate } from './tax.mjs';

export function valid(price) {
  return typeof price === 'number' && price > 0;
}

export function add(net, price) {
  return net + price;
}

export function due(net) {
  return Math.round(net * (1 + rate) * 100) / 100;
}
