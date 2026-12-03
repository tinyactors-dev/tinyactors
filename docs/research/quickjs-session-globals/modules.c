/* spike: QuickJS modules for an "ecmascript" chart, loaded by the datamodel
   through the loader hook from texts an embedder's callback gives, then
   called by sessions whose global objects are swapped (quickjs.patch). */
#include "quickjs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
void JS_SwapGlobals(JSContext *ctx, JSValue *global, JSValue *global_var);
JSValue JS_NewGlobalVarRecord(JSContext *ctx);

/* the embedder's files: what a binding's loader callback would read */
static const char *files[][2] = {
  {"charts/lib/pricing.mjs",
   "import { rate } from './tax.mjs';\n"
   "import { round2 } from './util/round.mjs';\n"
   "let calls = 0;\n"
   "export function total(order) { calls++; return round2(order.net * (1 + rate)); }\n"
   "export function calls_so_far() { return calls; }\n"
   "export function read_data() { return tries; }\n"            /* a session's <data>, by name */
   "export function bump() { tries = tries + 1; return tries; }\n"
   "export function leak() { fresh = 1; }\n"
   "export function who() { return typeof globalThis.tries + ' ' + (this === undefined); }\n"},
  {"charts/lib/tax.mjs", "export const rate = 0.25;\n"},
  {"charts/lib/util/round.mjs",
   "import { rate } from '../tax.mjs';\n"
   "export const round2 = x => Math.round(x * 100) / 100;\n"},
  {"charts/lib/broken.mjs", "import { nope } from './missing.mjs';\nexport const x = 1;\n"},
};
static int loads;
static const char *find(const char *name) {
  for (size_t i = 0; i < sizeof files / sizeof files[0]; i++)
    if (!strcmp(files[i][0], name)) return files[i][1];
  return NULL; }
static JSModuleDef *loader(JSContext *ctx, const char *name, void *opaque, JSValueConst attributes) {
  (void)opaque; (void)attributes;
  const char *text = find(name);
  printf("    loader(%s)%s\n", name, text ? "" : ": not found");
  loads++;
  if (!text) { JS_ThrowReferenceError(ctx, "could not load module '%s'", name); return NULL; }
  JSValue f = JS_Eval(ctx, text, strlen(text), name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(f)) return NULL;
  JSModuleDef *m = JS_VALUE_GET_PTR(f); JS_FreeValue(ctx, f); return m; }

static JSContext *ctx; static JSValue g[2], gv[2];
static void show(const char *what, JSValue v) {
  if (JS_IsException(v)) v = JS_GetException(ctx);
  const char *t = JS_ToCString(ctx, v); printf("  %-52s -> %s\n", what, t); JS_FreeCString(ctx, t); JS_FreeValue(ctx, v); }
static void run(int s, const char *src) {
  char label[200]; snprintf(label, sizeof label, "s%d  %s", s, src);
  JS_SwapGlobals(ctx, &g[s], &gv[s]);
  JSValue v = JS_Eval(ctx, src, strlen(src), "e", 0);
  if (JS_IsException(v)) v = JS_GetException(ctx);
  JS_SwapGlobals(ctx, &g[s], &gv[s]); show(label, v); }

/* chart_attach: load a declared module (name as the image keeps it, resolved
   against the chart's file) and put its namespace on the chart's global */
static int attach_module(JSValue chart_global, const char *file, const char *as) {
  const char *text = find(file); loads = 0;
  JSValue f = JS_Eval(ctx, text, strlen(text), file, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
  if (JS_IsException(f)) { show("compile", f); return -1; }
  if (JS_ResolveModule(ctx, f) < 0) { JS_FreeValue(ctx, f); show("resolve", JS_GetException(ctx)); return -1; }
  printf("    %d loader calls for the graph under %s\n", loads, file);
  JSModuleDef *m = JS_VALUE_GET_PTR(f);
  JSValue p = JS_EvalFunction(ctx, f);                 /* a promise in quickjs-ng */
  if (JS_IsException(p)) { show("evaluate", p); return -1; }
  JS_FreeValue(ctx, p);
  JS_SetPropertyStr(ctx, chart_global, as, JS_GetModuleNamespace(ctx, m));
  return 0; }

int main(void) {
  JSRuntime *rt = JS_NewRuntime(); ctx = JS_NewContext(rt);
  JS_SetModuleLoaderFunc2(rt, NULL, loader, NULL, NULL);
  JSValue shared = JS_GetGlobalObject(ctx), cg = JS_NewObjectProto(ctx, shared);
  puts("1. chart_attach walks the import graph through the hook:");
  if (attach_module(cg, "charts/lib/pricing.mjs", "pricing")) return 1;
  puts("   a second chart declaring the same file: the context's instance, no load:");
  JSValue cg2 = JS_NewObjectProto(ctx, shared);
  if (attach_module(cg2, "charts/lib/pricing.mjs", "pricing")) return 1;
  puts("   an import that cannot be found, at attach:");
  attach_module(cg, "charts/lib/broken.mjs", "broken");

  for (int i = 0; i < 2; i++) { g[i] = JS_NewObjectProto(ctx, cg); gv[i] = JS_NewGlobalVarRecord(ctx);
    JS_SetPropertyStr(ctx, g[i], "globalThis", JS_DupValue(ctx, g[i]));
    JS_SetPropertyStr(ctx, g[i], "tries", JS_NewInt32(ctx, i * 10)); }  /* each session's <data> */

  puts("2. module functions run with the calling session's globals:");
  run(0, "pricing.read_data()"); run(1, "pricing.read_data()");
  run(0, "pricing.bump()"); run(0, "pricing.bump()"); run(1, "pricing.bump()"); run(0, "tries");
  run(0, "pricing.who()");
  puts("3. module scope is the context's, one per host, shared by every session:");
  run(0, "pricing.total({net: 10})"); run(1, "pricing.total({net: 3})"); run(1, "pricing.calls_so_far()");
  puts("4. module code is strict: an undeclared write throws, as the scope's does:");
  run(0, "pricing.leak()");
  puts("5. a module's bindings are read-only to a chart:");
  run(0, "pricing.total = null; typeof pricing.total");
  run(0, "'use strict'; try { pricing.total = null } catch (e) { e.name }");
  puts("6. what a session's blob or a snapshot could hold:");
  JSValue fn = JS_GetPropertyStr(ctx, JS_GetPropertyStr(ctx, cg, "pricing"), "total");
  size_t n; uint8_t *b = JS_WriteObject(ctx, &n, fn, 0);
  show("JS_WriteObject(pricing.total) without BYTECODE", b ? JS_NewString(ctx, "written") : JS_EXCEPTION);
  return 0; }
