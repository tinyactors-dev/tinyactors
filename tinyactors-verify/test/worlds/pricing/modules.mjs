// The pricing module the shop's host gives its "node" charts.
export const modules = {
  pricing: {
    total(items) { return items.reduce((sum, item) => sum + item.price * item.quantity, 0); },
  },
};
