# portable-modules

A portable chart with modules, the fixture every implementation runs: the
command line here, and each binding's tests read the same files from this
directory (`cart.scxml` and `lib/`). `cart` (`datamodel="ecmascript"`)
declares three modules with chart-level `<script src="....mjs">`: the
compiler stores each in the image's module table, and QuickJS loads them
at attach. `lib/pricing.mjs` imports `./tax.mjs` from the image;
`lib/receipts.mjs` keeps a counter that the image's sessions share.

`cart-1` adds 40, a price that `pricing.valid` refuses, and 60, then checks
out: done in `paid` with `{"due": 125, "receipt": 1}`. `cart-2` adds 10
and checks out: `{"due": 12.5, "receipt": 2}`, the second number of the one
counter. A binding's test asserts the same final state and done data.
