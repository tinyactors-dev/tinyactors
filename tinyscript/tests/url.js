// URL and URLSearchParams (the URL standard). Returns 0, or the number of the first check that
// failed.
function throws(kind, run) {
  try { run(); } catch (error) { return error instanceof kind; }
  return false;
}

export function main() {
  const api = new URL("https://shop.example:8443/orders/../carts/./42?coupon=SPRING#items", undefined);
  if (api.href !== "https://shop.example:8443/carts/42?coupon=SPRING#items") return 1;
  if (api.origin !== "https://shop.example:8443" || api.protocol !== "https:" || api.host !== "shop.example:8443") return 2;
  if (api.hostname !== "shop.example" || api.port !== "8443" || api.pathname !== "/carts/42") return 3;
  if (api.search !== "?coupon=SPRING" || api.hash !== "#items" || String(api) !== api.href || api.toJSON() !== api.href) return 4;
  const relative = new URL("../invoices?page=2", "https://billing.example/accounts/7/orders");
  if (relative.href !== "https://billing.example/accounts/invoices?page=2") return 5;
  if (new URL("HTTP://Billing.EXAMPLE:80/").href !== "http://billing.example/") return 6;
  if (new URL("http://192.168.257/").href !== "http://192.168.1.1/" || new URL("http://0x7f.1/").host !== "127.0.0.1") return 7;
  if (new URL("http://[2001:db8:0:0:0:0:0:1]:8080/").host !== "[2001:db8::1]:8080") return 8;
  if (new URL("file:///C|/orders.csv").pathname !== "/C:/orders.csv") return 9;
  if (new URL("mailto:support@shop.example").pathname !== "support@shop.example") return 10;
  if (!throws(TypeError, () => new URL("/orders")) || !throws(TypeError, () => new URL("http://exa mple.com/"))) return 11;
  if (URL.parse("nope") !== null || URL.canParse("nope") || !URL.canParse("/a", "https://x.example/")) return 12;
  if (!(URL.parse("https://x.example/") instanceof URL) || URL.parse("/a", "https://x.example/b").href !== "https://x.example/a") return 13;
  if (URL.parse.length !== 1 || URL.parse.name !== "parse" || URL.canParse.name !== "canParse") return 28;
  const edit = new URL("https://user:pass@shop.example/cart");
  edit.protocol = "wss";
  edit.username = "a b";
  edit.port = "443";
  edit.pathname = "/checkout session";
  edit.hash = "#paid";
  if (edit.href !== "wss://a%20b:pass@shop.example/checkout%20session#paid") return 14;
  edit.protocol = "mailto";
  edit.host = "billing.example:9";
  if (edit.href !== "wss://a%20b:pass@billing.example:9/checkout%20session#paid") return 15;
  if (!throws(TypeError, () => { edit.href = "relative"; }) || edit.hostname !== "billing.example") return 16;
  const params = new URLSearchParams("?status=open&tag=a+b&tag=%E2%9C%93&empty");
  if (params.get("status") !== "open" || params.getAll("tag").join("|") !== "a b|\u2713" || params.get("empty") !== "") return 17;
  if (params.size !== 4 || !params.has("tag", "a b") || params.has("tag", "c") || params.get("missing") !== null) return 18;
  params.append("note", "50% off & more");
  params.delete("tag", "a b");
  params.set("status", "paid");
  params.sort();
  if (params.toString() !== "empty=&note=50%25+off+%26+more&status=paid&tag=%E2%9C%93") return 19;
  const search = new URL("https://shop.example/orders?b=2&a=1");
  const linked = search.searchParams;
  if (linked !== search.searchParams || linked.get("b") !== "2") return 20;
  linked.sort();
  linked.append("c", "x y");
  if (search.search !== "?a=1&b=2&c=x+y") return 21;
  search.search = "?d=4";
  if (linked.get("d") !== "4" || linked.size !== 1) return 22;
  linked.delete("d");
  if (search.href !== "https://shop.example/orders") return 23;
  const pairs = new URLSearchParams([["a", "1"], ["b", 2]]);
  const record = new URLSearchParams({ first: "1", second: "2" });
  if (pairs.toString() !== "a=1&b=2" || record.toString() !== "first=1&second=2" || new URLSearchParams(pairs).toString() !== "a=1&b=2") return 24;
  if (!throws(TypeError, () => new URLSearchParams([["only"]])) || !throws(TypeError, () => URL("https://x.example/"))) return 25;
  if (Object.prototype.toString.call(api) !== "[object URL]" || Object.prototype.toString.call(params) !== "[object URLSearchParams]") return 26;
  class Endpoint extends URL {}
  if (!(new Endpoint("https://api.example/v1") instanceof Endpoint) || new Endpoint("https://api.example/v1").pathname !== "/v1") return 27;
  // forEach rereads the live list: a pair appended during the loop is visited, one removed is not.
  const cart = new URLSearchParams("sku=a1&sku=b2&coupon=x");
  const seen = [];
  cart.forEach(function (value, name, owner) {
    seen.push(name + ":" + value + ":" + (owner === cart) + ":" + (this === record));
    if (value === "a1") { cart.delete("coupon"); cart.append("gift", "yes"); }
  }, record);
  if (seen.join(",") !== "sku:a1:true:true,sku:b2:true:true,gift:yes:true:true") return 28;
  if (!throws(TypeError, () => cart.forEach(1)) || !throws(RangeError, () => cart.forEach(() => { throw new RangeError("stop"); }))) return 29;
  // Any other iterable is read on the iteration driver: a Map, a generator, a custom iterator.
  function* lines() { yield ["sku", "c3"]; yield ["qty", 2]; }
  if (new URLSearchParams(new Map([["order", "17"]])).toString() !== "order=17" || new URLSearchParams(lines()).toString() !== "sku=c3&qty=2") return 30;
  if (!throws(TypeError, () => new URLSearchParams(new Set([["only"]])))) return 31;
  class Query extends URLSearchParams {}
  if (!(new Query(new Set([["page", "2"]])) instanceof Query) || new Query(new Set([["page", "2"]])).get("page") !== "2") return 32;
  // The iterators read the list as it is at each step, in its order.
  const filters = new URLSearchParams("status=paid&status=open&sort=date");
  if ([...filters].join("|") !== "status,paid|status,open|sort,date" || [...filters.keys()].join() !== "status,status,sort") return 33;
  if ([...filters.values()].join() !== "paid,open,date" || filters[Symbol.iterator] !== filters.entries) return 34;
  const walk = filters.keys();
  if (walk.next().value !== "status") return 35;
  filters.delete("status");
  filters.append("page", "3");
  const step = walk.next();
  if (step.value !== "page" || step.done || !walk.next().done || !walk.next().done) return 36;
  if (Object.prototype.toString.call(walk) !== "[object URLSearchParams Iterator]" || typeof walk[Symbol.iterator] !== "function") return 37;
  if (!throws(TypeError, () => walk.next.call({})) || !throws(TypeError, () => walk.next.call(new Headers().keys()))) return 38;
  const visited = [];
  for (const [name, value] of new URLSearchParams({ order: "41", payment: "card" })) visited.push(name + "=" + value);
  if (visited.join("&") !== "order=41&payment=card") return 39;
  return 0;
}
