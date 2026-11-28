// The Worker: compiles the order chart once per isolate and sends every
// request under /orders/ to the shop's one Durable Object.
import wasm from '@tinyactors/wasm/tinyactors.wasm';
import { init, compileCharts } from '@tinyactors/wasm/init';
import order from './order.scxml';
import { shop } from './shop.mjs';

await init(wasm); // workerd compiles a module it imports, never bytes at run time
const compiled = compileCharts([{ name: 'order.scxml', text: order }]);
const image = compiled.image;
compiled.close();

export const Shop = shop(image, { resident: 1000 });

export default {
  async fetch(request, env) {
    if (!new URL(request.url).pathname.startsWith('/orders/')) return new Response('not found', { status: 404 });
    return env.SHOP.get(env.SHOP.idFromName('shop')).fetch(request);
  },
};
