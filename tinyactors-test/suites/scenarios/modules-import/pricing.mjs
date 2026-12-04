// What a net amount owes with tax: the rate is tax.mjs's.
import { rate } from './tax.mjs';

export function due(net) {
  return net * (1 + rate);
}
