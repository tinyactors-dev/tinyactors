/* Built-ins in bytecode (builtins/NAME.ts, d-bc-builtins): the guest code a built-in calls runs
 * as frames above the built-in's own, so it may call built-ins again, yield its fuel, wait for its
 * host while its session parks, and collect, and a built-in's errors are its realm's. The orders
 * below reach builtins/invoke.ts through Object.prototype.toLocaleString (Invoke(this,
 * "toString")) and Date.prototype.toJSON (Invoke(O, "toISOString")). */
#include "support.h"

static const char orders_source[] =
    "export function nested(): string {\n"
    "  const line = { toString() { return 'line-' + 3; } };\n"
    "  const shipment = { toISOString() { return 'shipped:' + line.toLocaleString(); } };\n"
    "  const order = { toString() { return 'order:' + Date.prototype.toJSON.call(shipment); } };\n"
    "  return order.toLocaleString();\n"
    "}\n"
    "export function stamped(): string {\n"
    "  const order = { toString() { return 'placed at ' + Date.now(); } };\n"
    "  return order.toLocaleString();\n"
    "}\n"
    "export function tally(): number {\n"
    "  const order = { toString() { let total = 0; for (let i = 0; i < 2000; i++) total += i; return String(total); } };\n"
    "  return Number(order.toLocaleString());\n"
    "}\n"
    "export function churn(): string {\n"
    "  const order = { lines: [1, 2, 3], toString() {\n"
    "    let kept = '';\n"
    "    for (let i = 0; i < 40000; i++) { const line = [i, { quantity: i }, 'sku-' + i]; if (i % 10000 === 0) kept += line[1].quantity + ','; }\n"
    "    return kept + this.lines.length;\n"
    "  } };\n"
    "  return order.toLocaleString();\n"
    "}\n"
    "export function recursive(): string {\n"
    "  const order: any = { toString() { return order.toLocaleString(); } };\n"
    "  try { return order.toLocaleString(); } catch (e) { return (e as Error).name; }\n"
    "}\n"
    "export function shadowed(): string {\n"
    "  const realm = new ShadowRealm();\n"
    "  const text = realm.evaluate(\"({ toString() { return 'refund' } }).toLocaleString()\");\n"
    "  const own = realm.evaluate(\"try { Object.prototype.toLocaleString.call(Object.create(null)); 'none' } \"\n"
    "    + \"catch (e) { (e instanceof TypeError) + ':' + (Object.getPrototypeOf(e) === TypeError.prototype) }\");\n"
    "  let outer = 'none';\n"
    "  try { Object.prototype.toLocaleString.call(Object.create(null)); } catch (e) { outer = String(e instanceof TypeError); }\n"
    "  return text + '|' + own + '|' + outer;\n"
    "}\n"
    "let disposal = 'pending';\n"
    "export async function disposed(): Promise<void> {\n"
    "  const log: string[] = [];\n"
    "  const asyncIterator = Object.getPrototypeOf(Object.getPrototypeOf(Object.getPrototypeOf((async function* () {})())));\n"
    "  const cursor = { async return() { log.push('closed ' + Date.now()); } };\n"
    "  log.push(String(await asyncIterator[Symbol.asyncDispose].call(cursor)));\n"
    "  disposal = log.join(',');\n"
    "}\n"
    "export function disposedLog(): string { return disposal; }\n";

static const ta_tinyscript_program *orders_module(regions memory)
{
    return prepare_source(memory, (ta_tinyscript_source){ta_text("orders.ts"),
        {(const uint8_t *)orders_source, sizeof orders_source - 1}});
}

/* A string result in UTF-16, against its ASCII text. */
static bool string_result(ta_tinyscript_session *realm, const char *wanted)
{
    uint8_t units[512];
    ta_tinyscript_buffer room = {units, sizeof units, 0};
    ta_tinyscript_value value;
    size_t length = strlen(wanted);
    if (ta_tinyscript_read_result(realm, &room, &value) != TA_TINYSCRIPT_OK || value.kind != TA_TINYSCRIPT_STRING_VALUE ||
        value.bytes.length != 2 * length) return false;
    for (size_t i = 0; i < length; ++i)
        if (value.bytes.data[2 * i] != (uint8_t)wanted[i] || value.bytes.data[2 * i + 1] != 0) return false;
    return true;
}

static ta_tinyscript_session *open_orders(const ta_tinyscript_program *module, ta_tinyscript_engine *on, ta_buffer workspace)
{
    ta_tinyscript_session *realm = NULL;
    if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = on,
            .program = module, .workspace = workspace, .slot_count = 1}, &realm) != TA_TINYSCRIPT_OK) return NULL;
    return realm;
}

/* User -> built-in -> user -> built-in -> user -> built-in -> user, with no C frame between. */
static int nested_reentry(regions memory)
{
    const ta_tinyscript_program *module = orders_module(memory);
    ta_tinyscript_session *realm = module ? open_orders(module, executor(), (ta_buffer){memory.frames, RUN_BYTES, 0}) : NULL;
    ta_tinyscript_step out;
    int ok = check(realm && run_export(realm, (export_call){.name = "nested"}, &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "order:shipped:line-3"), "a built-in's guest call calls built-ins again, three deep");
    ok = ok && check(run_export(realm, (export_call){.name = "recursive"}, &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "RangeError"), "built-ins that call themselves through guest code end in a RangeError");
    if (realm) ta_tinyscript_session_close(realm);
    return ok;
}

/* A built-in's guest call waits for its host and runs out of fuel, while another session runs and
 * this one parks; it resumes where it stopped. */
static int suspended_builtin(regions memory)
{
    const ta_tinyscript_program *module = orders_module(memory);
    if (!module) return 0;
    ta_tinyscript_session *realm = open_orders(module, executor(), (ta_buffer){memory.frames, RUN_BYTES, 0});
    ta_tinyscript_session *other = open_orders(module, executor(), (ta_buffer){memory.other_frames, RUN_BYTES, 0});
    ta_tinyscript_step out;
    int ok = check(realm && other && run_export(realm, (export_call){.name = "stamped"}, &out) == TA_TINYSCRIPT_EFFECT &&
        check_request(out, "clock.now", (ta_wire_reply){.id = 1}), "a built-in's guest call asks its host");
    ok = ok && check(run_export(other, (export_call){.name = "nested"}, &out) == TA_TINYSCRIPT_DONE &&
        string_result(other, "order:shipped:line-3") &&
        reply(realm, (ta_wire_reply){1, {TA_WIRE_NUMBER, 1700, {0}}}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && string_result(realm, "placed at 1700"),
        "the session parks while it waits, and the built-in returns the reply's result");
    ta_tinyscript_status status = ok ? run_export(realm, (export_call){.name = "tally", .fuel = 200}, &out) : TA_TINYSCRIPT_TRAP;
    unsigned yields = 0;
    while (ok && status == TA_TINYSCRIPT_YIELD && yields < 10000) {
        ++yields;
        /* The other session runs between two slices: this one parks inside the built-in. */
        if (yields % 16 == 0 && run_export(other, (export_call){.name = "nested"}, &out) != TA_TINYSCRIPT_DONE) break;
        status = ta_tinyscript_run(realm, 200, &out);
    }
    ok = ok && check(status == TA_TINYSCRIPT_DONE && out.number == 1999000 && yields > 10,
        "a built-in's guest call yields its fuel many times, parked between slices, and finishes");
    if (realm) ta_tinyscript_session_close(realm);
    if (other) ta_tinyscript_session_close(other);
    return ok;
}

/* Collections while a built-in's frame holds its operands: its receiver and method stay alive. */
static int collected_builtin(regions memory)
{
    const ta_tinyscript_program *module = orders_module(memory);
    heap_count count = {0};
    ta_tinyscript_engine *own = NULL;
    if (!module || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}}, &own) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_session *realm = NULL;
    ta_tinyscript_step out;
    int ok = check(ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = own,
            .program = module, .workspace = {NULL, 1u << 20, 0}, .slot_count = 1}, &realm) == TA_TINYSCRIPT_OK &&
        run_export(realm, (export_call){.name = "churn", .fuel = 100000000}, &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "0,10000,20000,30000,3") && count.allocations > 1,
        "a built-in's operands survive the collections its guest call makes");
    if (realm) ta_tinyscript_session_close(realm);
    ta_tinyscript_engine_close(own);
    return check(ok && count.blocks == 0, "the session's heap gives back every block it took");
}

/* A built-in run from another realm makes that realm's errors; an async built-in resumes from jobs.
 * ShadowRealm's evaluate compiles at run time, so the executor has a compile cache. */
static int realm_builtins(regions memory)
{
    const ta_tinyscript_program *module = orders_module(memory);
    heap_count count = {0};
    ta_tinyscript_engine *own = NULL;
    if (!module || ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}, .compile_cache_bytes = 16u << 20}, &own) != TA_TINYSCRIPT_OK)
        return 0;
    ta_tinyscript_session *realm = open_orders(module, own, (ta_buffer){NULL, 16u << 20, 0});
    ta_tinyscript_step out;
    int ok = check(realm && run_whole(realm, "shadowed", &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "refund|true:true|true"), "a built-in throws its caller's realm's TypeError");
    ok = ok && check(run_export(realm, (export_call){.name = "disposed"}, &out) == TA_TINYSCRIPT_EFFECT &&
        check_request(out, "clock.now", (ta_wire_reply){.id = 1}) &&
        reply(realm, (ta_wire_reply){1, {TA_WIRE_NUMBER, 42, {0}}}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(realm, 100000, &out) == TA_TINYSCRIPT_DONE && ta_tinyscript_run_jobs(realm) == TA_TINYSCRIPT_DONE &&
        run_export(realm, (export_call){.name = "disposedLog"}, &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "closed 42,undefined"), "an async built-in's guest call waits for its host, and its promise settles");
    if (realm) ta_tinyscript_session_close(realm);
    ta_tinyscript_engine_close(own);
    return ok;
}

/* N-ary string '+' chains and template literals: ToPrimitive(DEFAULT) vs ToString, strict
 * left-to-right evaluation/conversion/throw order, Symbol rejection, local mutation, numeric/BigInt
 * formatting, and >8-part chunk folding. */
static int nary_string_join(regions memory)
{
    static const char source[] =
        "export function checkHints() {\n"
        "  const both = { valueOf() { return 'V'; }, toString() { return 'S'; } };\n"
        "  const hints = [];\n"
        "  const custom = { [Symbol.toPrimitive](h) { hints.push(h); return h; } };\n"
        "  const a = 'x:' + both + ':' + custom + ':y';\n"
        "  const b = `x:${both}:${custom}:y`;\n"
        "  const d = new Date(0);\n"
        "  const sameDate = ('d=' + d + '!') === `d=${d}!`;\n"
        "  return a + '|' + b + '|' + hints.join(',') + '|' + sameDate;\n"
        "}\n"
        "export function checkOrderAndThrows() {\n"
        "  const log = [];\n"
        "  const mk = (tag, throwNow) => ({\n"
        "    valueOf() { log.push(tag + '.v'); if (throwNow) throw new RangeError(tag); return tag.toUpperCase(); },\n"
        "    toString() { log.push(tag + '.s'); if (throwNow) throw new RangeError(tag); return tag; }\n"
        "  });\n"
        "  const plus = 'p:' + (log.push('e1'), mk('a', false)) + ':' + (log.push('e2'), mk('b', false));\n"
        "  const tmpl = `t:${(log.push('e3'), mk('c', false))}:${(log.push('e4'), mk('d', false))}`;\n"
        "  let caughtPlus = '';\n"
        "  try {\n"
        "    '' + (log.push('tp1'), mk('ok', false)) + (log.push('tp2'), mk('boom', true)) + (log.push('NEVER_P'), 1);\n"
        "  } catch (e) { caughtPlus = e.name + ':' + e.message; }\n"
        "  let caughtTmpl = '';\n"
        "  try {\n"
        "    `z${(log.push('tt1'), mk('ok2', false))}${(log.push('tt2'), mk('boom2', true))}${(log.push('NEVER_T'), 1)}`;\n"
        "  } catch (e) { caughtTmpl = e.name + ':' + e.message; }\n"
        "  let symPlus = '', symTmpl = '', symRet = '';\n"
        "  try { 's' + Symbol('x') + (log.push('NEVER_SP'), 1); } catch (e) { symPlus = e.name; }\n"
        "  try { `s${Symbol('x')}${(log.push('NEVER_ST'), 1)}`; } catch (e) { symTmpl = e.name; }\n"
        "  try { 's' + { valueOf() { return Symbol('r'); } } + (log.push('NEVER_SR'), 1); } catch (e) { symRet = e.name; }\n"
        "  const nonStringLeft = { valueOf() { log.push('left.v'); return 1; } };\n"
        "  const nsl = nonStringLeft + (log.push('right.e'), '!');\n"
        "  return [plus, tmpl, caughtPlus, caughtTmpl, symPlus, symTmpl, symRet, nsl, log.join(',')].join('|');\n"
        "}\n"
        "export function checkMutationAndTypes() {\n"
        "  let x = 'old';\n"
        "  const m1 = x + (x = 'new') + x;\n"
        "  let y = 'old';\n"
        "  const m2 = `${y}${y = 'new'}${y}`;\n"
        "  const neg0 = -0;\n"
        "  const nums = 'n:' + neg0 + ',' + (-2147483648) + ',' + 2147483647 + ',' + 1.5 + ',' + NaN + ',' + Infinity + ',' + (-Infinity) + ',' + true + ',' + false + ',' + null + ',' + undefined;\n"
        "  const big = 'b:' + 9007199254740993n + ':' + (-42n) + '!' + '😀'.codePointAt(0);\n"
        "  const longPlus = 'L' + 1 + 2 + 3 + 4 + 5 + 6 + 7 + 8 + 9 + 10;\n"
        "  const longTmpl = `T${1}${2}${3}${4}${5}${6}${7}${8}${9}${10}`;\n"
        "  const sur = ('a' + '😀' + 'b').length + ',' + ('a' + '😀' + 'b').codePointAt(1);\n"
        "  let chunkLog = [];\n"
        "  let chunkErr = '';\n"
        "  try {\n"
        "    'C' + 1 + 2 + 3 + 4 + 5 + 6 + 7 + (chunkLog.push('b8'), { valueOf() { chunkLog.push('v8'); throw new TypeError('c8'); } }) + (chunkLog.push('NEVER_C9'), 9);\n"
        "  } catch (e) { chunkErr = e.name + ':' + e.message; }\n"
        "  return [m1, m2, nums, big, sur, longPlus, longTmpl, chunkErr, chunkLog.join(',')].join('|');\n"
        "}\n";
    const ta_tinyscript_program *module = prepare_source(memory, (ta_tinyscript_source){ta_text("nary-string-join.js"),
        {(const uint8_t *)source, sizeof source - 1}});
    ta_tinyscript_session *realm = module ? open_orders(module, executor(), (ta_buffer){memory.frames, RUN_BYTES, 0}) : NULL;
    ta_tinyscript_step out;
    int ok = check(realm != NULL, "n-ary string join fixture compiles and opens");
    ok = ok && check(run_whole(realm, "checkHints", &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm, "x:V:default:y|x:S:string:y|default,string|true"),
        "+ chains use ToPrimitive(DEFAULT) while template literals use ToString");
    ok = ok && check(run_whole(realm, "checkOrderAndThrows", &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm,
            "p:A:B|t:c:d|RangeError:boom|RangeError:boom2|TypeError|TypeError|TypeError|1!|"
            "e1,a.v,e2,b.v,e3,c.s,e4,d.s,tp1,ok.v,tp2,boom.v,tt1,ok2.s,tt2,boom2.s,right.e,left.v"),
        "n-ary string joins preserve strict left-to-right evaluation, conversion, Symbol rejection and throw order");
    ok = ok && check(run_whole(realm, "checkMutationAndTypes", &out) == TA_TINYSCRIPT_DONE &&
        string_result(realm,
            "oldnewnew|oldnewnew|n:0,-2147483648,2147483647,1.5,NaN,Infinity,-Infinity,true,false,null,undefined|"
            "b:9007199254740993:-42!128512|4,128512|L12345678910|T12345678910|TypeError:c8|b8,v8"),
        "n-ary string joins protect mutated locals, format all primitives and fold >8-part chains cleanly");
    if (realm) ta_tinyscript_session_close(realm);
    return ok;
}

#include "embedding/builtins.inc"
