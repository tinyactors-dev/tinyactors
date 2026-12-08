// Request and Response (the Fetch standard) as values. Returns 0, or the number of the first check
// that failed.
function typeError(make) {
  try { make(); } catch (error) { return error instanceof TypeError; }
  return false;
}

export async function main() {
  // A checkout posts an order: the method normalized, the body a string with its type.
  const order = new Request("https://shop.example/orders?draft=1", {
    method: "post", headers: { "X-Order-ID": "ord-41" }, body: JSON.stringify({ sku: "tea", qty: 2 }),
  });
  if (order.method !== "POST" || order.url !== "https://shop.example/orders?draft=1" || order.headers.get("x-order-id") !== "ord-41") return 1;
  if (order.headers.get("content-type") !== "text/plain;charset=UTF-8" || order.bodyUsed) return 2;
  if (order.mode !== "cors" || order.credentials !== "same-origin" || order.cache !== "default" || order.redirect !== "follow") return 3;
  if (order.referrer !== "about:client" || order.referrerPolicy !== "" || order.integrity !== "" || order.keepalive || order.destination !== "") return 4;
  if (!(order.signal instanceof AbortSignal) || order.signal.aborted || order.duplex !== "half" || order.isReloadNavigation) return 5;
  if ((await order.clone().json()).qty !== 2) return 6;
  if ((await order.text()) !== '{"sku":"tea","qty":2}' || !order.bodyUsed) return 7;
  let rejected = false;
  await order.text().catch((error) => { rejected = error instanceof TypeError; });
  if (!rejected || !typeError(() => order.clone())) return 8;
  // A GET request has no body; PATCH keeps its case; a Request made from another copies it.
  const lookup = new Request("https://shop.example/orders/41", { method: "patch", cache: "no-store", headers: [["Accept", "application/json"]] });
  if (lookup.method !== "patch" || lookup.cache !== "no-store" || lookup.body !== null || (await lookup.text()) !== "" || lookup.bodyUsed) return 9;
  const copy = new Request(lookup, { redirect: "manual" });
  if (copy.url !== lookup.url || copy.method !== "patch" || copy.redirect !== "manual" || copy.headers === lookup.headers) return 10;
  if (copy.headers.get("accept") !== "application/json") return 11;
  const moved = new Request("https://shop.example/pay", { method: "PUT", body: "card" });
  const forwarded = new Request(moved);
  if (!moved.bodyUsed || (await forwarded.text()) !== "card") return 12;
  // A signal given is followed by a signal of the Request's own, as are a clone's and a copy's.
  const controller = new AbortController();
  const cancellable = new Request("https://shop.example/orders", { signal: controller.signal });
  const copies = [cancellable.clone(), new Request(cancellable)];
  if (cancellable.signal === controller.signal || cancellable.signal.aborted) return 13;
  controller.abort("customer left");
  if (!cancellable.signal.aborted || cancellable.signal.reason !== "customer left" || copies.some((copy) => copy.signal.reason !== "customer left")) return 13;
  // A URLSearchParams body is form-encoded.
  const form = new Request("https://shop.example/search", { method: "POST", body: new URLSearchParams({ q: "green tea" }) });
  if (form.headers.get("content-type") !== "application/x-www-form-urlencoded;charset=UTF-8" || (await form.text()) !== "q=green+tea") return 14;
  // TypeErrors: GET with a body, forbidden and invalid methods, bad URLs, credentials, enumerations, no new.
  if (!typeError(() => new Request("https://shop.example/", { body: "x" })) || !typeError(() => new Request("https://shop.example/", { method: "TRACE" }))) return 15;
  if (!typeError(() => new Request("https://shop.example/", { method: "bad method" })) || !typeError(() => new Request("/orders"))) return 16;
  if (!typeError(() => new Request("https://ann:pw@shop.example/")) || !typeError(() => new Request("https://shop.example/", { mode: "navigate" }))) return 17;
  if (!typeError(() => new Request("https://shop.example/", { cache: "sometimes" })) || !typeError(() => Request("https://shop.example/"))) return 18;
  // A payment service's response.
  const paid = new Response(JSON.stringify({ id: "pay-9", status: "captured" }), { status: 201, statusText: "Created", headers: { "Content-Type": "application/json" } });
  if (paid.status !== 201 || !paid.ok || paid.statusText !== "Created" || paid.type !== "default" || paid.url !== "" || paid.redirected) return 19;
  if (paid.headers.get("content-type") !== "application/json" || (await paid.json()).status !== "captured" || !paid.bodyUsed) return 20;
  const empty = new Response();
  if (empty.status !== 200 || empty.statusText !== "" || empty.body !== null || (await empty.text()) !== "" || empty.headers.has("content-type")) return 21;
  if ((await new Response(42).text()) !== "42" || new Response("x").headers.get("content-type") !== "text/plain;charset=UTF-8") return 22;
  let syntax = false;
  await new Response("{not json").json().catch((error) => { syntax = error instanceof SyntaxError; });
  if (!syntax) return 23;
  // Statics.
  const failure = Response.error();
  if (failure.type !== "error" || failure.status !== 0 || failure.ok || failure.body !== null) return 24;
  const moved2 = Response.redirect("https://shop.example/orders/41", 303);
  if (moved2.status !== 303 || moved2.headers.get("location") !== "https://shop.example/orders/41" || Response.redirect("https://shop.example/").status !== 302) return 25;
  const data = Response.json({ total: 12.5, lines: ["tea"] }, { status: 202 });
  if (data.status !== 202 || data.headers.get("content-type") !== "application/json" || (await data.text()) !== '{"total":12.5,"lines":["tea"]}') return 26;
  // RangeErrors and TypeErrors.
  let range = 0;
  for (const make of [() => new Response("", { status: 99 }), () => new Response("", { status: 600 }), () => Response.redirect("https://shop.example/", 200)]) {
    try { make(); } catch (error) { if (error instanceof RangeError) range++; }
  }
  if (range !== 3) return 27;
  if (!typeError(() => new Response("x", { status: 204 })) || !typeError(() => new Response("", { statusText: "bad\nline" })) || !typeError(() => Response())) return 28;
  if (!typeError(() => Response.json(undefined)) || !typeError(() => Object.getOwnPropertyDescriptor(Response.prototype, "status").get.call(order))) return 29;
  // Clones and the prototypes' shape.
  const original = new Response("receipt", { headers: { "X-Receipt": "r-1" } });
  const twin = original.clone();
  if (twin.headers === original.headers || twin.headers.get("x-receipt") !== "r-1" || (await twin.text()) !== "receipt" || original.bodyUsed) return 30;
  if (Object.prototype.toString.call(original) !== "[object Response]" || Object.prototype.toString.call(lookup) !== "[object Request]") return 31;
  if (Request.length !== 1 || Response.length !== 0 || Response.json.length !== 1 || Response.redirect.length !== 1) return 32;
  if (!Object.keys(Request.prototype).includes("signal") || !Object.keys(Response.prototype).includes("ok")) return 33;
  class PaymentResponse extends Response { get captured() { return this.status === 201; } }
  if (!new PaymentResponse("", { status: 201 }).captured) return 34;
  // A BufferSource body is a copy of its bytes, with no Content-Type; bytes and arrayBuffer read any body.
  const receipt = new Uint8Array([0xef, 0xbb, 0xbf, 0x7b, 0x22, 0x69, 0x64, 0x22, 0x3a, 0x34, 0x31, 0x7d]);
  const binary = new Response(receipt);
  receipt[4] = 0;
  if (binary.headers.get("content-type") !== null || (await binary.text()) !== "{\"id\":41}") return 35;
  const window = await new Response(new DataView(receipt.buffer, 3, 4)).bytes();
  if (!(window instanceof Uint8Array) || window.join() !== "123,0,105,100") return 36;
  const encoded = new Response("añ€");
  if ((await encoded.bytes()).join() !== "97,195,177,226,130,172" || !encoded.bodyUsed) return 37;
  const none = await new Response(null).arrayBuffer();
  if (!(none instanceof ArrayBuffer) || none.byteLength !== 0) return 38;
  const upload = new Request("https://shop.example/orders", { method: "POST", body: new Uint16Array([0x41, 0x42]) });
  const replay = upload.clone();
  if (new Uint8Array(await upload.arrayBuffer()).join() !== "65,0,66,0" || (await replay.text()) !== "A\u0000B\u0000") return 39;
  if ((await new Response(new TextEncoder().encode('{"total":120}')).json()).total !== 120) return 40;
  // A Proxy as init or data is read through its traps, each member once and converted before the next.
  const reads = [];
  const traced = (target) => new Proxy(target, { get(t, key, r) { reads.push(String(key)); return Reflect.get(t, key, r); } });
  const created = new Response("ok", traced({ status: 201, headers: traced({ "X-Order-ID": "ord-42" }) }));
  if (created.status !== 201 || created.headers.get("x-order-id") !== "ord-42" || reads.join() !== "headers,Symbol(Symbol.iterator),X-Order-ID,status,statusText") return 41;
  if ((await Response.json(traced({ sku: "tea" })).text()) !== '{"sku":"tea"}') return 42;
  if (new Request("https://shop.example/orders", traced({ method: "PUT" })).method !== "PUT") return 43;
  return 0;
}
