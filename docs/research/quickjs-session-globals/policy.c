#include "quickjs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
void JS_SwapGlobals(JSContext *ctx, JSValue *global, JSValue *global_var);
JSValue JS_NewGlobalVarRecord(JSContext *ctx);
static size_t used(JSRuntime *rt) { JSMemoryUsage u; JS_ComputeMemoryUsage(rt, &u); return (size_t)u.malloc_size; }
static void check(JSContext *ctx, JSValue v, const char *what) {
  if (JS_IsException(v)) { JSValue e = JS_GetException(ctx); fprintf(stderr, "%s: %s\n", what, JS_ToCString(ctx, e)); exit(1); } }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static char *src;
static const char *data = "var client = 'c1'; var scope = 'read write'; var log = [];";
static const char *event = "log.push(subset('read', scope)); scope = scope + ' x'; log.length";
int main(int argc, char **argv) {
  int n = atoi(argv[1]); const char *mode = argv[2];
  FILE *f = fopen(argv[3], "rb"); fseek(f, 0, SEEK_END); long sz = ftell(f); rewind(f); src = malloc(sz + 1); fread(src, 1, sz, f); src[sz] = 0;
  JSRuntime *rt = JS_NewRuntime(); JS_SetMemoryLimit(rt, (size_t)-1); JSContext *ctx = JS_NewContext(rt);
  size_t before = used(rt); double t0 = now();
  if (!strcmp(mode, "context")) {
    JSContext **cs = malloc(sizeof *cs * n);
    for (int i = 0; i < n; i++) { cs[i] = JS_NewContext(rt);
      JSValue v = JS_Eval(cs[i], data, strlen(data), "d", 0); check(cs[i], v, "data"); JS_FreeValue(cs[i], v);
      v = JS_Eval(cs[i], src, sz, "policy.js", 0); check(cs[i], v, "run"); JS_FreeValue(cs[i], v); }
    double t1 = now(); size_t after = used(rt);
    JSValue v = JS_Eval(cs[1], event, strlen(event), "e", 0); check(cs[1], v, "event");
    printf("context:      %6zu B/session, %.1f us to start each\n", (after - before) / n, (t1 - t0) / n * 1e6); return 0; }
  JSValue shared = JS_GetGlobalObject(ctx), proto = JS_DupValue(ctx, shared);
  JSValue code = JS_Eval(ctx, src, sz, "policy.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY); check(ctx, code, "compile");
  JSValue dcode = JS_Eval(ctx, data, strlen(data), "d", JS_EVAL_FLAG_COMPILE_ONLY); check(ctx, dcode, "compile");
  JSPropertyEnum *helpers = NULL; uint32_t nhelpers = 0;
  int once = !strcmp(mode, "helpers-once");
  if (once) { /* the chart's run, once: its functions become the chart's, on a prototype between the builtins and the sessions */
    JSValue cg = JS_NewObjectProto(ctx, shared), cv = JS_NewGlobalVarRecord(ctx);
    JS_SwapGlobals(ctx, &cg, &cv); JSValue v = JS_EvalFunction(ctx, JS_DupValue(ctx, code)); check(ctx, v, "chart"); JS_SwapGlobals(ctx, &cg, &cv);
    JS_GetOwnPropertyNames(ctx, &helpers, &nhelpers, cg, JS_GPN_STRING_MASK); proto = cg; }
  JSValue empty = JS_NewGlobalVarRecord(ctx);
  before = used(rt); t0 = now();
  JSValue *g = malloc(sizeof *g * n), *gv = malloc(sizeof *gv * n);
  for (int i = 0; i < n; i++) {
    g[i] = JS_NewObjectProto(ctx, proto); gv[i] = JS_DupValue(ctx, empty); /* no lexical declarations: share one record */
    JS_SwapGlobals(ctx, &g[i], &gv[i]);
    JSValue v = JS_EvalFunction(ctx, JS_DupValue(ctx, dcode)); check(ctx, v, "data"); JS_FreeValue(ctx, v);
    v = JS_EvalFunction(ctx, JS_DupValue(ctx, code)); check(ctx, v, "run"); JS_FreeValue(ctx, v);
    JS_SwapGlobals(ctx, &g[i], &gv[i]);
  }
  double t1 = now(); JS_RunGC(rt); size_t after = used(rt);
  int32_t a, b; JSValue v;
  JS_SwapGlobals(ctx, &g[1], &gv[1]); v = JS_Eval(ctx, event, strlen(event), "e", 0); check(ctx, v, "event"); v = JS_Eval(ctx, event, strlen(event), "e", 0); JS_ToInt32(ctx, &a, v); JS_SwapGlobals(ctx, &g[1], &gv[1]);
  JS_SwapGlobals(ctx, &g[2], &gv[2]); v = JS_Eval(ctx, event, strlen(event), "e", 0); check(ctx, v, "event"); JS_ToInt32(ctx, &b, v); JS_SwapGlobals(ctx, &g[2], &gv[2]);
  /* an event: swap in, evaluate, swap out */
  double t2 = now(); for (int i = 0; i < 100000; i++) { JS_SwapGlobals(ctx, &g[i % n], &gv[i % n]); JS_SwapGlobals(ctx, &g[i % n], &gv[i % n]); } double t3 = now();
  printf("%-13s %6zu B/session, %.1f us to start each, swap pair %.0f ns; s1 log %d, s2 log %d\n", mode, (after - before) / n, (t1 - t0) / n * 1e6, (t3 - t2) / 100000 * 1e9, a, b);
  return 0; }
