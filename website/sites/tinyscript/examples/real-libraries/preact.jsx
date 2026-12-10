import { h } from "preact";
import { renderToString } from "preact-render-to-string";

function Badge({ status }) {
  return h("span", { class: `badge badge--${status}` }, status.toUpperCase());
}

function OrderRow({ order }) {
  const total = order.items.reduce((s, it) => s + it.qty * it.cents, 0);
  return h(
    "tr",
    { key: order.id, "data-currency": order.currency },
    h("td", null, order.id),
    h("td", null, order.customer),
    h("td", null, h(Badge, { status: order.status })),
    h("td", null, `${order.currency} ${(total / 100).toFixed(2)}`)
  );
}

function Dashboard({ orders }) {
  return h(
    "section",
    { class: "orders" },
    h("h1", null, `Orders (${orders.length})`),
    h(
      "table",
      null,
      h("tbody", null, orders.map((o) => h(OrderRow, { order: o })))
    )
  );
}

const orders = Array.from({ length: 24 }, (_, i) => ({
  id: `ord_${1000 + i}`,
  customer: i % 3 === 0 ? "Ada <Lovelace> & Co." : i % 3 === 1 ? "Grace Hopper" : "Linus Torvalds",
  status: i % 4 === 0 ? "pending" : i % 4 === 1 ? "paid" : i % 4 === 2 ? "shipped" : "refunded",
  currency: i % 2 === 0 ? "USD" : "EUR",
  items: [
    { qty: (i % 3) + 1, cents: 1995 + i * 50 },
    { qty: 1, cents: 4500 },
  ],
}));

export function main() {
  let len = 0;
  for (let i = 0; i < 20; i++) {
    const html = renderToString(h(Dashboard, { orders }));
    len += html.length;
  }
  return len;
}
