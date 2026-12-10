globalThis.process = { env: { NODE_ENV: "production" } };
import React from "react";
import { renderToString } from "react-dom/server.browser";

const ORDERS = [
  { id: "ord_1001", customer: "Ada Lovelace", status: "paid", total: 8498, items: ["Relay Pack", "Bracket"] },
  { id: "ord_1002", customer: "Grace Hopper", status: "pending", total: 4250, items: ["Sensor Kit"] },
  { id: "ord_1003", customer: "Alan Turing", status: "shipped", total: 12900, items: ["Actuator", "Cable", "Mount"] },
  { id: "ord_1004", customer: "Barbara Liskov", status: "paid", total: 3600, items: ["Controller"] },
];

function OrderRow({ order }) {
  return React.createElement(
    "tr",
    { "data-status": order.status },
    React.createElement("td", null, React.createElement("code", null, order.id)),
    React.createElement("td", null, order.customer),
    React.createElement("td", null, order.items.join(", ")),
    React.createElement("td", { className: "num" }, "$" + (order.total / 100).toFixed(2))
  );
}

function OrderTable({ batch }) {
  return React.createElement(
    "section",
    { className: "orders", "data-batch": String(batch) },
    React.createElement("h2", null, "Batch ", batch),
    React.createElement(
      "table",
      null,
      React.createElement(
        "tbody",
        null,
        ORDERS.map((o) => React.createElement(OrderRow, { key: o.id, order: o }))
      )
    )
  );
}

export function main() {
  let bytes = 0;
  for (let i = 0; i < 20; i++) {
    const html = renderToString(React.createElement(OrderTable, { batch: i + 1 }));
    bytes += html.length;
  }
  return bytes;
}
