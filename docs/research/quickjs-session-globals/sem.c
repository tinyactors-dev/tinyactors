#include "quickjs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
void JS_SwapGlobals(JSContext *ctx, JSValue *global, JSValue *global_var);
JSValue JS_NewGlobalVarRecord(JSContext *ctx);
static JSContext *ctx; static JSValue g[3], gv[3];
static void run(int s, const char *src) {
  JS_SwapGlobals(ctx, &g[s], &gv[s]);
  JSValue v = JS_Eval(ctx, src, strlen(src), "e", 0);
  if (JS_IsException(v)) v = JS_GetException(ctx);
  const char *t = JS_ToCString(ctx, v); printf("  s%d  %-58s -> %s\n", s, src, t);
  JS_SwapGlobals(ctx, &g[s], &gv[s]); }
int main(void) {
  JSRuntime *rt = JS_NewRuntime(); ctx = JS_NewContext(rt);
  const char *chart = "var n = 0; let k = 1; function bump() { n++; return n; } function self() { return this === globalThis; }";
  JSValue shared = JS_GetGlobalObject(ctx), cg = JS_NewObjectProto(ctx, shared), cv = JS_NewGlobalVarRecord(ctx);
  JSValue code = JS_Eval(ctx, chart, strlen(chart), "c", JS_EVAL_FLAG_COMPILE_ONLY);
  JS_SwapGlobals(ctx, &cg, &cv); JS_FreeValue(ctx, JS_EvalFunction(ctx, JS_DupValue(ctx, code))); JS_SwapGlobals(ctx, &cg, &cv);
  for (int i = 0; i < 3; i++) { g[i] = JS_NewObjectProto(ctx, cg); gv[i] = JS_NewGlobalVarRecord(ctx);
    JS_SetPropertyStr(ctx, g[i], "globalThis", JS_DupValue(ctx, g[i]));
    JS_SwapGlobals(ctx, &g[i], &gv[i]); JSValue v = JS_EvalFunction(ctx, JS_DupValue(ctx, code));
    if (JS_IsException(v)) { printf("chart failed in s%d: %s\n", i, JS_ToCString(ctx, JS_GetException(ctx))); return 1; }
    JS_SwapGlobals(ctx, &g[i], &gv[i]); }
  puts("state per session, helpers per chart:");
  run(0, "bump(); bump()"); run(1, "bump()"); run(1, "k = k + 10"); run(0, "k");
  run(0, "self()"); run(0, "typeof Math.max + ' ' + [1,2].map(x => x * 2)");
  puts("a session replaces a helper:");
  run(0, "bump = function () { return 'mine'; }; bump()"); run(1, "bump()");
  puts("an undeclared assignment, and a delete:");
  run(0, "fresh = 5; fresh"); run(1, "typeof fresh");
  puts("where it differs from a context each:");
  run(0, "self.calls = 1; 'set'"); run(1, "self.calls");
  run(0, "Object.prototype.hasOwnProperty.call(globalThis, 'self')");
  run(0, "Array.prototype.leak = 1; 'set'"); run(1, "[].leak");
  run(2, "self === (function(){ return self; })()");
  return 0; }
