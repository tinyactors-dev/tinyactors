#include "quickjs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
void JS_SwapGlobals(JSContext *ctx, JSValue *global, JSValue *global_var);
JSValue JS_NewGlobalVarRecord(JSContext *ctx);
static size_t used(JSRuntime *rt) { JSMemoryUsage u; JS_ComputeMemoryUsage(rt, &u); return (size_t)u.malloc_size; }
static void check(JSContext *ctx, JSValue v, const char *what) {
  if (JS_IsException(v)) { JSValue e = JS_GetException(ctx); fprintf(stderr, "%s: %s\n", what, JS_ToCString(ctx, e)); exit(1); } }
static const char *funcs = "function inc(n) { count += n; return count; }\nfunction total() { return items.reduce((a, b) => a + b, 0) + count; }\nfunction setMode(m) { mode = m; return mode; }\n";
static const char *vars = "var count = 0;\nvar items = [1, 2, 3];\n";
static const char *lets = "let mode = 'idle';\n";
static long measure(int n, const char *session_src, const char *chart_src, int with_var_record) {
  JSRuntime *rt = JS_NewRuntime(); JSContext *ctx = JS_NewContext(rt);
  JSValue shared = JS_GetGlobalObject(ctx), proto = JS_DupValue(ctx, shared);
  if (chart_src) { /* helpers made once per chart, on a chart object between the builtins and the sessions */
    JSValue cg = JS_NewObjectProto(ctx, shared), cv = JS_NewGlobalVarRecord(ctx);
    JS_SwapGlobals(ctx, &cg, &cv);
    JSValue v = JS_Eval(ctx, chart_src, strlen(chart_src), "chart", JS_EVAL_TYPE_GLOBAL); check(ctx, v, "chart");
    JS_SwapGlobals(ctx, &cg, &cv); proto = cg; }
  JSValue code = JS_UNDEFINED;
  if (session_src && *session_src) { code = JS_Eval(ctx, session_src, strlen(session_src), "s", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY); check(ctx, code, "compile"); }
  size_t before = used(rt);
  JSValue *g = malloc(sizeof *g * n), *gv = malloc(sizeof *gv * n); JSValue one = JS_NewGlobalVarRecord(ctx); before = used(rt);
  for (int i = 0; i < n; i++) {
    g[i] = JS_NewObjectProto(ctx, proto);
    gv[i] = with_var_record ? JS_NewGlobalVarRecord(ctx) : JS_DupValue(ctx, one);
    if (!JS_IsUndefined(code)) { JS_SwapGlobals(ctx, &g[i], &gv[i]);
      JSValue v = JS_EvalFunction(ctx, JS_DupValue(ctx, code)); check(ctx, v, "run"); JS_FreeValue(ctx, v);
      JS_SwapGlobals(ctx, &g[i], &gv[i]); } }
  size_t after = used(rt);
  if (chart_src) { /* helpers shared, state per session */
    JS_SwapGlobals(ctx, &g[3], &gv[3]); JSValue v = JS_Eval(ctx, "inc(7); inc(1)", 14, "e", 0); check(ctx, v, "call"); int32_t a; JS_ToInt32(ctx, &a, v);
    JS_SwapGlobals(ctx, &g[3], &gv[3]); JS_SwapGlobals(ctx, &g[4], &gv[4]); v = JS_Eval(ctx, "total()", 7, "e", 0); check(ctx, v, "call"); int32_t b; JS_ToInt32(ctx, &b, v);
    JS_SwapGlobals(ctx, &g[4], &gv[4]); printf("   (shared helpers: s3 inc→%d, s4 total→%d)\n", a, b); }
  return (long)((after - before) / n);
}
int main(void) {
  int n = 20000; char all[512]; snprintf(all, sizeof all, "%s%s%s", vars, lets, funcs);
  printf("empty session global + var record: %ld\n", measure(n, "", NULL, 1));
  printf("empty session global, no var record: %ld\n", measure(n, "", NULL, 0));
  printf("vars only: %ld\n", measure(n, vars, NULL, 0));
  printf("vars + let: %ld\n", measure(n, (char[256]){0} [0] ? "" : "var count = 0;\nvar items = [1, 2, 3];\nlet mode = 'idle';\n", NULL, 1));
  printf("whole script per session (3 functions): %ld\n", measure(n, all, NULL, 1));
  printf("functions once per chart, vars per session: %ld\n", measure(n, vars, funcs, 0));
  return 0; }
