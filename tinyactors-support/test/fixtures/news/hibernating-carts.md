---
title: Shopping carts that sleep between clicks
description: "A shop keeps a cart actor per visitor and hibernates the idle ones into SQLite: what that costs, and what we would change."
share_image: memory-by-population.png
mood_image: carts-at-rest.jpg
---

Most carts in a shop sit idle while their visitor reads a product page. We kept one actor per cart and let the idle ones *hibernate*, to see what it costs.

## One actor per cart

Each cart is an actor of one chart, `cart.scxml`, with three states: `browsing`, `checkout` and `paid`. The host keeps at most a thousand carts in memory.

Past that bound, the host writes the carts that have not run lately to the store and frees them. A cart comes back on its next event, **with the state it reached**.

```js
const host = new Host(compiled, {
  system: "shop",
  store: new SQLiteStore("carts.db"),
  resident: 1000,
});
host.spawn("cart", { name: "cart-42" });
```

![The cart chart: browsing, checkout and paid, with the events between them.](cart-states.png)

## What it costs in memory

A hibernated cart holds no memory in the process: its blob is a row in SQLite. The [hibernation guide](https://tinyactors.dev/guides/hibernation/#a-store-and-a-bound) shows the store and the bound.

![Resident memory of the shop at 10,000 to 2,000,000 carts, with a thousand in memory.](memory-by-population.png "Resident memory by population, measured with `examples/memory`.")

- A resident cart costs what its chart holds.
- A hibernated cart costs one row in the store.

## What we would *change*

We would load a cart before its visitor clicks, from the page view that precedes the click, because most visitors who open a product page come back to their cart within a minute or two, and a cart that is already in memory when they do answers their first click without a read from the store, which is the one wait a visitor of the shop could notice. The [decision record](https://github.com/tinyactors-dev/tinyactors/blob/main/docs/adr/0023-news-published-from-obsidian.md) says how this post was published.

1. Watch the page views.
2. Wake the cart with `host.wake`.
