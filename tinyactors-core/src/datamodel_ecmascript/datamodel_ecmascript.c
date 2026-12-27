/* datamodel_ecmascript.c — SCXML ECMAScript datamodel on quickjs-ng (no I/O).
 *
 * Mapping (SCXML 1.0 §B.2):
 *   - a session is a global object of its own in the datamodel's one
 *     context; <data> ids and system variables are its properties;
 *   - _sessionid, _name, _ioprocessors are read-only; _event is read-only
 *     and only exists once the first event has been processed;
 *   - value expressions compile once per chart to `function(){return(e)}`;
 *     locations compile to strict setters (assigning an undeclared location
 *     or a read-only system variable throws -> error.execution);
 *   - <script> compiles once per chart to global code;
 *   - <content>/<data> text is JSON-parsed if possible, otherwise a string;
 *   - In('id') is a global function answered by the SCXML kernel;
 *   - payloads are JS values shared by all sessions of the runtime.
 */
#include <tinyactors/cbor.h>
#include <tinyactors/datamodel_ecmascript.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quickjs.h"

/* Realms. The shared realm is one context per datamodel holding the
 * builtins, In(), the clocks and the XML DOM. A chart has one object in it,
 * a global whose prototype is the realm's global object: its chart-level
 * <script>s run once on that object, so their function declarations are made
 * once per chart. A session is a global whose prototype is its chart's
 * object, with a let/const record of its own; it is swapped in as the
 * context's global (JS_SwapGlobals, our patch of quickjs) for every entry
 * that runs code for the session. So the session's var, let, const and
 * <data> are its own, and the chart's functions are shared and see the
 * session's globals. TA_DATAMODEL_ECMASCRIPT_REALM_ISOLATED gives each
 * session a context of its own (~54 KB of builtins), with its chart's object
 * in it, for charts that must not share builtins. */

/* Where a chart's code runs: a context, the chart's code compiled in it,
 * and the chart's object and lexical record. */
typedef struct ecmascript_code {
    JSContext *context;       /* the shared realm, or an isolated session's own */
    JSValue *getter, *setter; /* per expression: compiled at its first evaluation */
    JSValue global;           /* the chart's object: JS_UNDEFINED until prepared */
    JSValue global_var;       /* the lexical record its scripts' let/const went to */
    int owns_context;         /* an isolated session's: freed with the code */
} ecmascript_code;

typedef struct ecmascript_chart {
    const ta_image *image;
    uint64_t hash; /* the image's content hash */
    uint32_t chart, binding, expression_count;
    uint32_t segment;        /* the host's segment of its attachment: a snapshot names it with chart */
    ecmascript_code code;    /* in the shared realm (context NULL until a session needs it) */
    uint32_t refs;           /* systems attached (attach/detach) */
    uint32_t instance_count; /* live sessions of this chart */
    uint64_t idle_since; /* refs == instance_count == 0: when (ecmascript->clock), for eviction */
    /* the namespaces of the modules it declares, in declaration order, in
     * the shared realm (NULL: none, or an isolated datamodel's, which loads
     * them into each session's context) */
    JSValue *namespaces;
    uint32_t namespace_count;
} ecmascript_chart;

/* A module a context holds: its name (the image's hash, '/', its key) and
 * its definition. quickjs keeps the list of a context's modules; this one
 * finds a declared module's definition by name. */
typedef struct ecmascript_module {
    JSContext *context;
    char *name;
    JSModuleDef *definition;
} ecmascript_module;

typedef struct ecmascript_instance {
    JSContext *context; /* code->context */
    ecmascript_chart *chart_context;
    ecmascript_code *code; /* the chart's, or own (isolated) */
    ecmascript_code own;   /* isolated: a context of the session's own */
    JSValue global;        /* the session's global object */
    JSValue global_var;    /* its let/const record */
    JSValue init;          /* invoke params (object) overriding <data>, or undefined */
    ta_datamodel_environment *environment; /* valid during a datamodel call */
    char *string;                          /* last string returned to the core */
    int live;
    uint32_t next_free; /* slot free list */
} ecmascript_instance;

/* A session swapped in as its context's global (session_enter), and what
 * it replaced. */
typedef struct ecmascript_entry {
    ecmascript_instance *instance;
    ecmascript_instance *previous; /* ecmascript->current before */
    JSValue global, global_var;    /* the context's pair while the session is in */
} ecmascript_entry;

typedef struct ecmascript_iterator {
    JSContext *context;
    JSValue *items;
    uint32_t count;
} ecmascript_iterator;

struct ta_datamodel_ecmascript {
    JSRuntime *runtime;
    size_t heap;          /* bytes allocated by the engine (counted by es_alloc_*) */
    size_t blocks;        /* the blocks they are in, each behind an ecmascript_header */
    JSContext *auxiliary; /* context for host-side payload operations */
    uint32_t max_ops, operations;
    ecmascript_instance **instances;
    uint32_t instance_count, instance_capacity, instance_live, free_slot; /* slots reused (churn) */
    JSContext *shared;            /* the shared realm, created on first use */
    ecmascript_instance *current; /* session being evaluated (In(), shared) */
    uint32_t realm;               /* TA_DATAMODEL_ECMASCRIPT_REALM_* */
    JSValue *payloads;
    uint32_t *payload_refs, *payload_next;
    uint32_t payload_count, payload_capacity, payload_live, payload_free;
    ecmascript_iterator *iterations;
    uint32_t iteration_count, iteration_capacity, iteration_live, iteration_free;
    ecmascript_chart **charts;
    uint32_t chart_count, chart_capacity;
    uint32_t idle_count; /* charts nobody uses, kept for their compiled expressions */
    uint64_t clock;      /* idle order */
    JSValue explain; /* finds what in a value cannot be stored, in aux (JS_UNDEFINED until used) */
    char error[512]; /* why the last serialize/snapshot failed */
    /* why the last evaluation failed (the vtable's failure): a
     * TA_DATAMODEL_FAILURE_*, set where its exception is cleared, forgotten
     * when the next evaluation starts */
    uint32_t failure;
    uint32_t failure_length;
    char failure_message[256];
    ta_datamodel_environment
        *environment; /* of the vtable call in progress (NULL outside one): JS work is charged */
    const volatile int *abort_flag; /* the host's "stop now" (ta_datamodel_ecmascript_config) */
    /* Math.random's xorshift64* state, one per datamodel (0: the engine's
     * own, per context), and the clock Date and performance.now() read
     * (ta_datamodel_ecmascript_config); `time` is the system's clocks as the
     * last evaluation read them */
    uint64_t random_state;
    uint32_t time_source; /* a ta_datamodel_ecmascript_clock */
    ta_datamodel_time time;
    size_t stack_size;              /* the engine's stack limit (bytes) */
    size_t memory_limit;            /* the engine's memory limit (bytes; 0: the default) */
    /* where the last to_wire, serialize or payload_serialize was written: the
     * view it gave is valid until the next call (datamodel.h); it keeps the
     * size of the largest */
    unsigned char *output;
    size_t output_capacity;
    /* the modules every context holds (ecmascript_module), and the load in
     * progress: the image whose table the loader reads, the refusal's text,
     * and the importer and specifier the normalizer was last given (valid
     * for the loader call that follows it) */
    ecmascript_module *modules;
    uint32_t module_count, module_capacity;
    const ta_image *loading_image;
    uint64_t loading_hash;
    ta_buffer *refusal;
    const char *import_base, *import_name;
};

/* Fuel charged per interrupt check (quickjs checks every 10,000 operations):
 * one unit per 100 JavaScript operations, so a script costs what it does. */
#define FUEL_PER_CHECK 100u

/* Charts no system uses and no session needs are kept (their compiled
 * expressions are reused when the same image is attached again — a host
 * that builds a system per actor, like the PostgreSQL binding, attaches the
 * same chart over and over), up to this many; the oldest go first. */
#define ECMASCRIPT_IDLE_CHARTS 16

#define NONE 0xFFFFFFFFu

/* ---- helpers ------------------------------------------------------------------- */

static void *grow(void *p, uint32_t *capacity, uint32_t need, size_t elem) {
    if (need <= *capacity) return p;
    uint32_t nc = *capacity ? *capacity * 2 : 16;
    while (nc < need)
        nc *= 2;
    void *np = realloc(p, (size_t)nc * elem);
    if (!np) return NULL;
    *capacity = nc;
    return np;
}

static int interrupt(JSRuntime *rt, void *opaque) {
    (void)rt;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)opaque;
    if (ecmascript->environment)
        ta_datamodel_environment_charge(ecmascript->environment, FUEL_PER_CHECK);
    if (ecmascript->abort_flag && *ecmascript->abort_flag) return 1; /* the host wants it to stop */
    return ++ecmascript->operations > ecmascript->max_ops;
}

/* A lone surrogate in a thrown string comes out of JS_ToCStringLen as the
 * three bytes ED A0..BF xx, which are not UTF-8, and a message that is not
 * UTF-8 gives the event no data: each becomes U+FFFD (EF BF BD), the same
 * length. The message is a diagnostic, not a value. */
static void failure_without_surrogates(ta_datamodel_ecmascript *ecmascript) {
    unsigned char *m = (unsigned char *)ecmascript->failure_message;
    for (uint32_t i = 0; i + 2 < ecmascript->failure_length; i++)
        if (m[i] == 0xEDu && m[i + 1] >= 0xA0u && m[i + 1] <= 0xBFu) {
            m[i] = 0xEFu;
            m[i + 1] = 0xBFu;
            m[i + 2] = 0xBDu;
            i += 2;
        }
    /* a cut at the end may leave the first two of the three */
    uint32_t n = ecmascript->failure_length;
    if (n >= 2 && m[n - 2] == 0xEDu && m[n - 1] >= 0xA0u && m[n - 1] <= 0xBFu) ecmascript->failure_length -= 2;
}

/* What an exception says about the evaluation it ends (ecmascript_failure):
 * past max_ops is fuel, the engine's out of memory is memory, anything else
 * the exception, with its text. On the error path only. */
static void failure_note(ta_datamodel_ecmascript *ecmascript, JSContext *context, JSValueConst exception) {
    if (JS_IsUninitialized(exception)) return; /* none was pending: nothing to say */
    ecmascript->failure_length = 0;
    if (ecmascript->operations > ecmascript->max_ops) {
        ecmascript->failure = TA_DATAMODEL_FAILURE_FUEL;
        return;
    }
    size_t length = 0;
    const char *text = JS_IsNull(exception) ? NULL : JS_ToCStringLen(context, &length, exception);
    if (!text) JS_FreeValue(context, JS_GetException(context)); /* its toString threw */
    int memory = JS_IsNull(exception) /* thrown when even the error could not be made */ ||
                 (text && length == 28 && !memcmp(text, "InternalError: out of memory", 28));
    ecmascript->failure = memory ? TA_DATAMODEL_FAILURE_MEMORY : TA_DATAMODEL_FAILURE_EXCEPTION;
    if (text && !memory) {
        if (length > sizeof ecmascript->failure_message) { /* cut at a character's start */
            length = sizeof ecmascript->failure_message;
            while (length && ((unsigned char)text[length] & 0xC0u) == 0x80u)
                length--;
        }
        memcpy(ecmascript->failure_message, text, length);
        ecmascript->failure_length = (uint32_t)length;
        failure_without_surrogates(ecmascript);
    }
    if (text) JS_FreeCString(context, text);
}

/* An exception a success path expects and goes on from (the JSON that
 * plain <content> is not): dropped, nothing noted, no text made. */
static void drop_exception(JSContext *context) {
    JS_FreeValue(context, JS_GetException(context));
}

/* An exception that ends the call with an error: noted for `failure`. */
static void clear_exception(JSContext *context) {
    JSValue exception = JS_GetException(context);
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)JS_GetRuntimeOpaque(JS_GetRuntime(context));
    if (ecmascript) failure_note(ecmascript, context, exception);
    JS_FreeValue(context, exception);
}

static ecmascript_instance *I(ta_datamodel_ecmascript *ecmascript, uint64_t handle) {
    return handle && handle <= ecmascript->instance_count ? ecmascript->instances[handle - 1]
                                                          : NULL;
}

static ta_string_view expression_source(ecmascript_instance *instance, ta_expression expression,
                                        uint32_t *kind) {
    ta_expression_info info;
    ta_string_view none = {"", 0};
    if (ta_image_expression(instance->chart_context->image,
                            (ta_chart_item){instance->chart_context->chart, expression},
                            &info) != TA_OK)
        return none;
    if (kind) *kind = info.kind;
    return info.source;
}

/* Evaluate `pre` + src + `post` as global code named `file`. Chart code is
 * "<script:N>" (an isolated session's <script>) or "<expr:N>" (a wrapper),
 * both starting on the code's second line: expr N's line in the document is
 * then known for messages (function_line). */
static JSValue eval_file(JSContext *context, const char *pre, ta_string_view source,
                         const char *post, const char *file, int flags) {
    size_t lp = strlen(pre), lq = strlen(post), n = lp + source.length + lq;
    char *buffer = (char *)malloc(n + 1);
    if (!buffer) return JS_ThrowOutOfMemory(context);
    memcpy(buffer, pre, lp);
    if (source.length) memcpy(buffer + lp, source.pointer, source.length);
    memcpy(buffer + lp + source.length, post, lq);
    buffer[n] = 0;
    JSValue v = JS_Eval(context, buffer, n, file, flags);
    free(buffer);
    return v;
}

static JSValue eval_wrapped(JSContext *context, const char *pre, ta_string_view source,
                            const char *post, int flags) {
    return eval_file(context, pre, source, post, "<scxml>", flags);
}

static JSValue eval_expression(JSContext *context, const char *pre, ta_string_view source,
                               const char *post, ta_expression expression, int flags) {
    char file[32];
    snprintf(file, sizeof file, "<expr:%u>", (unsigned)expression);
    return eval_file(context, pre, source, post, file, flags);
}

static ta_string_view trim_expression(ta_string_view source) {
    /* tolerate a trailing ';' as in expr="new Foo();" */
    while (source.length &&
           (source.pointer[source.length - 1] == ';' || source.pointer[source.length - 1] == ' ' ||
            source.pointer[source.length - 1] == '\n' ||
            source.pointer[source.length - 1] == '\t' || source.pointer[source.length - 1] == '\r'))
        source.length--;
    return source;
}

/* a <script>: in executable content, or the chart's top-level one */
static int is_script(uint32_t kind) {
    return kind == TA_EXPRESSION_SCRIPT || kind == TA_EXPRESSION_GLOBAL_SCRIPT;
}

/* A <script> in executable content that begins with a "use strict"
 * directive: its block is strict code, so the directive goes before it. */
static int starts_strict(ta_string_view source) {
    uint32_t i = 0;
    while (i < source.length && (source.pointer[i] == ' ' || source.pointer[i] == '\t' ||
                                 source.pointer[i] == '\n' || source.pointer[i] == '\r'))
        i++;
    static const char directive[] = "use strict";
    uint32_t length = sizeof directive - 1;
    if (i + length + 2 > source.length) return 0;
    char quote = source.pointer[i];
    return (quote == '\'' || quote == '"') &&
           !memcmp(source.pointer + i + 1, directive, length) &&
           source.pointer[i + 1 + length] == quote;
}

static JSValue get_getter(ecmascript_instance *instance, ta_expression expression) {
    if (expression >= instance->chart_context->expression_count)
        return JS_ThrowRangeError(instance->context, "bad expression id");
    JSValue *slot = &instance->code->getter[expression];
    if (JS_IsUndefined(*slot)) {
        uint32_t kind = 0;
        ta_string_view source = expression_source(instance, expression, &kind);
        JSValue f;
        if (is_script(kind)) {
            /* global code, one line down (function_line); one in executable
             * content in a block, so its declarations stay its own */
            char file[32];
            int block = kind == TA_EXPRESSION_SCRIPT;
            snprintf(file, sizeof file, "<script:%u>", (unsigned)expression);
            f = eval_file(instance->context,
                          !block ? "\n" : starts_strict(source) ? "'use strict';{\n" : "{\n",
                          source, block ? "\n}" : "", file,
                          JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        } else {
            f = eval_expression(instance->context, "(function(){return (\n",
                                trim_expression(source), "\n);})", expression, JS_EVAL_TYPE_GLOBAL);
        }
        if (JS_IsException(f)) return f;
        *slot = f;
    }
    return JS_DupValue(instance->context, *slot);
}

static JSValue get_setter(ecmascript_instance *instance, ta_expression expression) {
    if (expression >= instance->chart_context->expression_count)
        return JS_ThrowRangeError(instance->context, "bad expression id");
    JSValue *slot = &instance->code->setter[expression];
    if (JS_IsUndefined(*slot)) {
        ta_string_view source = expression_source(instance, expression, NULL);
        JSValue f = eval_expression(instance->context, "(function(__ta_v){'use strict';(\n", source,
                                    "\n) = __ta_v;})", expression, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(f)) return f;
        *slot = f;
    }
    return JS_DupValue(instance->context, *slot);
}

/* Minimal XML DOM for XML <content>/<data> (SCXML B.2: XML content becomes a
 * DOM object). Installed into a session's context on first use. */
static const char XML_PRELUDE[] =
    "(function(g){\n"
    "function N(t,n){this.nodeType=t;this.nodeName=n;this.childNodes=[];this.parentNode=null;}\n"
    "N.prototype.appendChild=function(c){c.parentNode=this;this.childNodes.push(c);return c;};\n"
    "Object.defineProperty(N.prototype,'firstChild',{get:function(){return "
    "this.childNodes[0]||null;}});\n"
    "Object.defineProperty(N.prototype,'textContent',{get:function(){\n"
    "  if(this.nodeType===3)return this.nodeValue;var s='';\n"
    "  for(var i=0;i<this.childNodes.length;i++)s+=this.childNodes[i].textContent;return s;}});\n"
    "N.prototype.getElementsByTagName=function(n){var r=[];(function w(e){\n"
    "  for(var i=0;i<e.childNodes.length;i++){var c=e.childNodes[i];\n"
    "    "
    "if(c.nodeType===1){if(n==='*'||c.nodeName===n||c.localName===n)r.push(c);w(c);}}})(this);"
    "return r;};\n"
    "N.prototype.getAttribute=function(n){return "
    "this.attributes&&Object.prototype.hasOwnProperty.call(this.attributes,n)?this.attributes[n]:"
    "null;};\n"
    "N.prototype.hasAttribute=function(n){return this.getAttribute(n)!==null;};\n"
    /* as a neutral value (to_wire, JSON.stringify) a node is its XML text: a
     * document's the text it was read from, any other node written out */
    "function esc(s,q){s=String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');\n"
    "  return q?s.replace(/\"/g,'&quot;'):s;}\n"
    "function xml(n){if(n.nodeType===9&&n.hasOwnProperty('toString'))return n.toString();\n"
    "  var s='',i;for(i=0;i<n.childNodes.length;i++)s+=xml(n.childNodes[i]);\n"
    "  if(n.nodeType===3)return esc(n.nodeValue,false);\n"
    "  if(n.nodeType===4)return '<![CDATA['+n.nodeValue+']]>';\n"
    "  if(n.nodeType!==1)return s;var t='<'+n.nodeName,k;\n"
    "  for(k in n.attributes)if(Object.prototype.hasOwnProperty.call(n.attributes,k))\n"
    "    t+=' '+k+'=\"'+esc(n.attributes[k],true)+'\"';\n"
    "  return n.childNodes.length?t+'>'+s+'</'+n.nodeName+'>':t+'/>';}\n"
    "N.prototype.toJSON=function(){return xml(this);};\n"
    "function ent(s){return "
    "s.replace(/&(lt|gt|amp|quot|apos|#x[0-9a-fA-F]+|#[0-9]+);/g,function(m,e){\n"
    "  return e==='lt'?'<':e==='gt'?'>':e==='amp'?'&':e==='quot'?'\"':e==='apos'?\"'\":\n"
    "  "
    "e[1]==='x'?String.fromCharCode(parseInt(e.slice(2),16)):String.fromCharCode(parseInt(e.slice("
    "1),10));});}\n"
    "g.__ta_xml=function(src){\n"
    "  var doc=new "
    "N(9,'#document'),cur=doc,re=/"
    "<!--[\\s\\S]*?-->|<!\\[CDATA\\[([\\s\\S]*?)\\]\\]>|<\\?[\\s\\S]*?\\?>|<!DOCTYPE[^>]*>|<\\/"
    "([^\\s>]+)\\s*>|<([^\\s\\/>]+)([^>]*?)(\\/?)>|([^<]+)/g,m;\n"
    "  while((m=re.exec(src))){\n"
    "    if(m[1]!==undefined){var t=new "
    "N(4,'#cdata-section');t.nodeValue=m[1];cur.appendChild(t);}\n"
    "    else if(m[2]){if(cur.parentNode)cur=cur.parentNode;}\n"
    "    else if(m[3]){var e=new N(1,m[3]);e.tagName=m[3];var "
    "k=m[3].indexOf(':');e.localName=k<0?m[3]:m[3].slice(k+1);\n"
    "      e.attributes={};var ar=/([^\\s=]+)\\s*=\\s*(\"([^\"]*)\"|'([^']*)')/g,a;\n"
    "      while((a=ar.exec(m[4])))e.attributes[a[1]]=ent(a[3]!==undefined?a[3]:a[4]);\n"
    "      cur.appendChild(e);if(!m[5])cur=e;}\n"
    "    else if(m[6]!==undefined&&!/^\\s*$/.test(m[6])){var x=new "
    "N(3,'#text');x.nodeValue=ent(m[6]);cur.appendChild(x);}\n"
    "  }\n"
    "  for(var "
    "i=0;i<doc.childNodes.length;i++)if(doc.childNodes[i].nodeType===1)doc.documentElement=doc."
    "childNodes[i];\n"
    "  Object.defineProperty(doc,'toString',{value:function(){return src;}});\n"
    "  return doc;};\n"
    "})(globalThis);\n";

static JSValue xml_value(JSContext *context, ta_string_view source) {
    JSValue g = JS_GetGlobalObject(context);
    JSValue function = JS_GetPropertyStr(context, g, "__ta_xml");
    if (!JS_IsFunction(context, function)) {
        JS_FreeValue(context, function);
        JSValue r =
            JS_Eval(context, XML_PRELUDE, sizeof XML_PRELUDE - 1, "<xml>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(r)) {
            JS_FreeValue(context, g);
            return r;
        }
        JS_FreeValue(context, r);
        function = JS_GetPropertyStr(context, g, "__ta_xml");
    }
    JSValue arg = JS_NewStringLen(context, source.pointer, source.length);
    JSValue v = JS_Call(context, function, JS_UNDEFINED, 1, (JSValueConst *)&arg);
    JS_FreeValue(context, arg);
    JS_FreeValue(context, function);
    JS_FreeValue(context, g);
    return v;
}

static int is_whitespace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* SCXML B.2: JSON if it parses, a DOM if it is XML, else a space-normalized string. */
static JSValue content_value(JSContext *context, ta_string_view source) {
    char *buffer = (char *)malloc(source.length + 1);
    if (!buffer) return JS_ThrowOutOfMemory(context);
    if (source.length) memcpy(buffer, source.pointer, source.length);
    buffer[source.length] = 0;
    /* JSON starts with one of these: text that does not is not parsed (the
     * SyntaxError a parse would make is most of plain text's cost) */
    uint32_t first = 0;
    while (first < source.length && is_whitespace(source.pointer[first]))
        first++;
    char c = first < source.length ? source.pointer[first] : 0;
    int json = c == '{' || c == '[' || c == '"' || c == '-' || (c >= '0' && c <= '9') || c == 't' ||
               c == 'f' || c == 'n';
    JSValue v = json ? JS_ParseJSON(context, buffer, source.length, "<content>") : JS_EXCEPTION;
    if (JS_IsException(v)) {
        if (json) drop_exception(context); /* not JSON: XML or text, no failure */
        uint32_t i = 0;
        while (i < source.length && is_whitespace(source.pointer[i]))
            i++;
        if (i < source.length && source.pointer[i] == '<') {
            v = xml_value(context, source);
            if (JS_IsException(v))
                drop_exception(context);
            else {
                free(buffer);
                return v;
            }
        }
        uint32_t n = 0; /* collapse whitespace runs, trim */
        for (i = 0; i < source.length; i++) {
            if (is_whitespace(source.pointer[i])) {
                if (n && buffer[n - 1] != ' ') buffer[n++] = ' ';
            } else {
                buffer[n++] = source.pointer[i];
            }
        }
        while (n && buffer[n - 1] == ' ')
            n--;
        v = JS_NewStringLen(context, buffer, n);
    }
    free(buffer);
    return v;
}

/* Evaluate expression `e` to a value (owned by the caller). */
static ta_status value_of(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                          ta_expression expression, JSValue *out) {
    uint32_t kind = 0;
    ta_string_view source = expression_source(instance, expression, &kind);
    ecmascript->operations = 0;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    if (kind == TA_EXPRESSION_CONTENT) {
        *out = content_value(instance->context, source);
        return JS_IsException(*out) ? (clear_exception(instance->context), TA_ERROR_EXECUTION)
                                    : TA_OK;
    }
    JSValue f = get_getter(instance, expression);
    if (JS_IsException(f)) {
        clear_exception(instance->context);
        return TA_ERROR_EXECUTION;
    }
    JSValue v;
    if (is_script(kind)) {
        v = JS_EvalFunction(instance->context, f); /* consumes f */
    } else {
        v = JS_Call(instance->context, f, JS_UNDEFINED, 0, NULL);
        JS_FreeValue(instance->context, f);
    }
    if (JS_IsException(v)) {
        clear_exception(instance->context);
        return TA_ERROR_EXECUTION;
    }
    *out = v;
    return TA_OK;
}

/* Assign `v` (consumed) to location `loc`. */
static ta_status assign_to(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                           ta_expression location, JSValue v) {
    JSValue f = get_setter(instance, location);
    if (JS_IsException(f)) {
        clear_exception(instance->context);
        JS_FreeValue(instance->context, v);
        return TA_ERROR_EXECUTION;
    }
    ecmascript->operations = 0;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    JSValue r = JS_Call(instance->context, f, JS_UNDEFINED, 1, (JSValueConst *)&v);
    JS_FreeValue(instance->context, f);
    JS_FreeValue(instance->context, v);
    if (JS_IsException(r)) {
        clear_exception(instance->context);
        return TA_ERROR_EXECUTION;
    }
    JS_FreeValue(instance->context, r);
    return TA_OK;
}

static int is_identifier(ta_string_view s) {
    if (!s.length) return 0;
    for (uint32_t i = 0; i < s.length; i++) {
        char c = s.pointer[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' ||
                 (i && c >= '0' && c <= '9');
        if (!ok) return 0;
    }
    return 1;
}

/* <foreach> may introduce new variables for item/index: the session's own. */
static void declare_if_missing(ecmascript_instance *instance, ta_expression location) {
    ta_string_view s = expression_source(instance, location, NULL);
    while (s.length && (s.pointer[0] == ' ' || s.pointer[0] == '\t' || s.pointer[0] == '\n')) {
        s.pointer++;
        s.length--;
    }
    while (s.length && (s.pointer[s.length - 1] == ' ' || s.pointer[s.length - 1] == '\t' ||
                        s.pointer[s.length - 1] == '\n'))
        s.length--;
    if (!is_identifier(s)) return;
    JSAtom a = JS_NewAtomLen(instance->context, s.pointer, s.length);
    if (a == JS_ATOM_NULL) {
        clear_exception(instance->context);
        return;
    }
    if (JS_GetOwnProperty(instance->context, NULL, instance->global_var, a) == 0 &&
        JS_GetOwnProperty(instance->context, NULL, instance->global, a) == 0)
        JS_DefinePropertyValue(instance->context, instance->global, a, JS_UNDEFINED,
                               JS_PROP_WRITABLE | JS_PROP_ENUMERABLE);
    JS_FreeAtom(instance->context, a);
}

static ta_status to_string_out(ecmascript_instance *instance, JSValue v, int json_objects,
                               ta_string_view *out) {
    JSValue s = v;
    int free_s = 0;
    if (json_objects && JS_IsObject(v) && !JS_IsFunction(instance->context, v)) {
        s = JS_JSONStringify(instance->context, v, JS_UNDEFINED, JS_UNDEFINED);
        free_s = 1;
        if (JS_IsException(s)) {
            drop_exception(instance->context); /* not JSON (a cycle): its text, then */
            s = v;
            free_s = 0;
        }
    }
    size_t length;
    const char *c = JS_ToCStringLen(instance->context, &length, s);
    if (free_s) JS_FreeValue(instance->context, s);
    JS_FreeValue(instance->context, v);
    if (!c) {
        clear_exception(instance->context);
        return TA_ERROR_EXECUTION;
    }
    free(instance->string);
    instance->string = (char *)malloc(length + 1);
    if (instance->string) {
        memcpy(instance->string, c, length);
        instance->string[length] = 0;
    }
    JS_FreeCString(instance->context, c);
    out->pointer = instance->string ? instance->string : "";
    out->length = instance->string ? (uint32_t)length : 0;
    return TA_OK;
}

/* ---- payload table -------------------------------------------------------------- */

static ta_payload payload_new(ta_datamodel_ecmascript *ecmascript, JSValue v) {
    uint32_t i;
    if (ecmascript->payload_free != NONE) {
        i = ecmascript->payload_free;
        ecmascript->payload_free = ecmascript->payload_next[i];
    } else {
        uint32_t capacity = ecmascript->payload_capacity;
        JSValue *p = (JSValue *)grow(ecmascript->payloads, &capacity, ecmascript->payload_count + 1,
                                     sizeof(JSValue));
        if (!p) return 0;
        ecmascript->payloads = p;
        uint32_t c2 = ecmascript->payload_capacity;
        uint32_t *r = (uint32_t *)grow(ecmascript->payload_refs, &c2, ecmascript->payload_count + 1,
                                       sizeof(uint32_t));
        if (!r) return 0;
        ecmascript->payload_refs = r;
        uint32_t c3 = ecmascript->payload_capacity;
        uint32_t *n = (uint32_t *)grow(ecmascript->payload_next, &c3, ecmascript->payload_count + 1,
                                       sizeof(uint32_t));
        if (!n) return 0;
        ecmascript->payload_next = n;
        ecmascript->payload_capacity = capacity;
        i = ecmascript->payload_count++;
    }
    ecmascript->payloads[i] = v;
    ecmascript->payload_refs[i] = 1;
    ecmascript->payload_live++;
    return (ta_payload)i + 1;
}

static JSValue payload_get(ta_datamodel_ecmascript *ecmascript, ta_payload payload) {
    if (!payload || payload > ecmascript->payload_count || !ecmascript->payload_refs[payload - 1])
        return JS_UNDEFINED;
    return ecmascript->payloads[payload - 1];
}

static void ecmascript_retain(void *datamodel, ta_payload payload) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    if (payload && payload <= ecmascript->payload_count && ecmascript->payload_refs[payload - 1])
        ecmascript->payload_refs[payload - 1]++;
}

static void ecmascript_release(void *datamodel, ta_payload payload) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    if (!payload || payload > ecmascript->payload_count || !ecmascript->payload_refs[payload - 1])
        return;
    uint32_t i = (uint32_t)(payload - 1);
    if (--ecmascript->payload_refs[i]) return;
    JS_FreeValueRT(ecmascript->runtime, ecmascript->payloads[i]);
    ecmascript->payloads[i] = JS_UNDEFINED;
    ecmascript->payload_next[i] = ecmascript->payload_free;
    ecmascript->payload_free = i;
    ecmascript->payload_live--;
}

/* ---- In() -------------------------------------------------------------------------- */

static JSValue js_in(JSContext *context, JSValueConst this_value, int argc, JSValueConst *argv) {
    (void)this_value;
    /* the session swapped in (session_enter) */
    ecmascript_instance *instance =
        ((ta_datamodel_ecmascript *)JS_GetRuntimeOpaque(JS_GetRuntime(context)))->current;
    if (argc < 1 || !instance || !instance->environment) return JS_FALSE;
    size_t length;
    const char *s = JS_ToCStringLen(context, &length, argv[0]);
    if (!s) return JS_EXCEPTION;
    ta_string_view id = {s, (uint32_t)length};
    uint32_t state =
        ta_image_state_by_name(instance->chart_context->image, instance->chart_context->chart, id);
    JS_FreeCString(context, s);
    return JS_NewBool(context,
                      state != TA_NIL && ta_datamodel_environment_in(instance->environment, state));
}

/* ---- Math.random, Date and performance.now() on request -------------------------------
 * The engine seeds Math.random from the time of day per context and reads the
 * machine's clocks for Date and performance.now(), with no hook for either
 * (quickjs-ng 0.17.0). So, when the config asks, every context that runs a
 * chart's code gets replacements: a Math.random drawing from the datamodel's
 * one generator, and a Date and performance.now() reading the system's
 * clocks through the environment of the evaluation in progress. */

/* quickjs's own generator (xorshift64*), with its state in the datamodel */
static uint64_t random_next(uint64_t *state) {
    uint64_t x = *state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1Dull;
}

/* The first state from a seed (splitmix64's mix), so that nearby seeds start
 * far apart; never 0, which xorshift never leaves. */
static uint64_t random_state_of(uint64_t seed) {
    uint64_t z = seed + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return z ? z : 0x9E3779B97F4A7C15ull;
}

static ta_datamodel_ecmascript *datamodel_of(JSContext *context) {
    return (ta_datamodel_ecmascript *)JS_GetRuntimeOpaque(JS_GetRuntime(context));
}

/* 2^-53: the 53 high bits of a draw as a double in [0, 1) */
static const double random_unit = 1.0 / 9007199254740992.0;

static JSValue js_random(JSContext *context, JSValueConst this_value, int argc,
                         JSValueConst *argv) {
    (void)this_value, (void)argc, (void)argv;
    uint64_t bits = random_next(&datamodel_of(context)->random_state);
    return JS_NewFloat64(context, (double)(bits >> 11) * random_unit);
}

/* The system's clocks as the evaluation in progress reads them; outside one,
 * what the last evaluation read. */
static ta_datamodel_time clock_now(ta_datamodel_ecmascript *ecmascript) {
    ta_datamodel_time time;
    if (ecmascript->environment &&
        ta_datamodel_environment_time(ecmascript->environment, &time) == TA_OK)
        ecmascript->time = time;
    return ecmascript->time;
}

/* Date.now(): the wall clock in whole milliseconds since the epoch */
static JSValue js_wall_now(JSContext *context, JSValueConst this_value, int argc,
                           JSValueConst *argv) {
    (void)this_value, (void)argc, (void)argv;
    ta_datamodel_time time = clock_now(datamodel_of(context));
    return JS_NewFloat64(context, (double)(time.wall_ns / 1000000u));
}

/* performance.now(): the monotonic clock in milliseconds */
static JSValue js_monotonic_now(JSContext *context, JSValueConst this_value, int argc,
                                JSValueConst *argv) {
    (void)this_value, (void)argc, (void)argv;
    ta_datamodel_time time = clock_now(datamodel_of(context));
    double milliseconds = time.ticks_per_second ? (double)time.monotonic * 1000.0 /
                                                      (double)time.ticks_per_second
                                                : 0.0;
    return JS_NewFloat64(context, milliseconds);
}

/* Installs what it is given: Math.random; a `performance` whose now() is
 * `monotonic` and whose timeOrigin is 0 (the engine's `now` cannot be
 * redefined, and its timeOrigin is the machine's time); and a Date whose call
 * without arguments, call as a function and Date.now() read `wall`, over the
 * intrinsic Date.prototype (instanceof and every method hold). Each property
 * keeps the builtin's attributes. */
static const char CLOCKS_JS[] =
    "(function (random, wall, monotonic) {\n"
    "'use strict';\n"
    "const property = (value) => ({ value, writable: true, enumerable: false, configurable: true });\n"
    "if (random) Object.defineProperty(Math, 'random', property(random));\n"
    "if (monotonic) {\n"
    "  const clock = {};\n"
    "  Object.defineProperty(clock, 'now', { value: monotonic, enumerable: true });\n"
    "  Object.defineProperty(clock, 'timeOrigin', { value: 0, enumerable: true });\n"
    "  Object.defineProperty(globalThis, 'performance', { ...property(clock), enumerable: true });\n"
    "}\n"
    "if (!wall) return;\n"
    "const Intrinsic = Date;\n"
    "const Clocked = function Date(...values) {\n"
    "  if (new.target === undefined) return Intrinsic.prototype.toString.call(new Intrinsic(wall()));\n"
    "  return Reflect.construct(Intrinsic, values.length ? values : [wall()], new.target);\n"
    "};\n"
    "Object.defineProperty(Clocked, 'length', { value: 7, writable: false, enumerable: false, configurable: true });\n"
    "Object.defineProperty(Clocked, 'prototype', { value: Intrinsic.prototype, writable: false, enumerable: false, configurable: false });\n"
    "Object.defineProperty(Clocked, 'now', property(wall));\n"
    "Object.defineProperty(Clocked, 'UTC', property(Intrinsic.UTC));\n"
    "Object.defineProperty(Clocked, 'parse', property(Intrinsic.parse));\n"
    "Object.defineProperty(Intrinsic.prototype, 'constructor', property(Clocked));\n"
    "Object.defineProperty(globalThis, 'Date', property(Clocked));\n"
    "})";

enum { CLOCKS_ARGUMENTS = 3 };

/* The replacements the config asks for, in `context` (before the shared realm
 * is frozen). 1 when done or none is asked, 0 if out of memory. */
static int clocks_install(ta_datamodel_ecmascript *ecmascript, JSContext *context) {
    int host_clock = ecmascript->time_source == TA_DATAMODEL_ECMASCRIPT_CLOCK_HOST;
    if (!ecmascript->random_state && !host_clock) return 1;
    JSValue install =
        JS_Eval(context, CLOCKS_JS, sizeof CLOCKS_JS - 1, "<clocks>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(install)) {
        clear_exception(context);
        return 0;
    }
    JSValue arguments[CLOCKS_ARGUMENTS] = {
        ecmascript->random_state ? JS_NewCFunction(context, js_random, "random", 0)
                                 : JS_UNDEFINED,
        host_clock ? JS_NewCFunction(context, js_wall_now, "now", 0) : JS_UNDEFINED,
        host_clock ? JS_NewCFunction(context, js_monotonic_now, "now", 0) : JS_UNDEFINED};
    JSValue result = JS_Call(context, install, JS_UNDEFINED, CLOCKS_ARGUMENTS, arguments);
    int installed = !JS_IsException(result);
    if (!installed) clear_exception(context);
    JS_FreeValue(context, result);
    for (uint32_t i = 0; i < CLOCKS_ARGUMENTS; i++)
        JS_FreeValue(context, arguments[i]);
    JS_FreeValue(context, install);
    return installed;
}

static int32_t int_prop(JSContext *context, JSValueConst o, const char *name) {
    int32_t r = 0;
    JSValue v = JS_GetPropertyStr(context, o, name);
    if (JS_ToInt32(context, &r, v) < 0) clear_exception(context);
    JS_FreeValue(context, v);
    return r;
}

/* The document line of a function defined by chart code (0: unknown). */
static uint32_t function_line(JSContext *context, const ecmascript_chart *chart, JSValueConst f) {
    JSValue fv = JS_GetPropertyStr(context, f, "fileName");
    const char *s = JS_IsString(fv) ? JS_ToCString(context, fv) : NULL;
    int32_t ln = int_prop(context, f, "lineNumber");
    unsigned id = 0; /* the source starts on the code's second line */
    int ok = s && (sscanf(s, "<script:%u>", &id) == 1 || sscanf(s, "<expr:%u>", &id) == 1);
    if (s) JS_FreeCString(context, s);
    JS_FreeValue(context, fv);
    clear_exception(context);
    ta_expression_info info;
    if (!ok || ln < 2 ||
        ta_image_expression(chart->image, (ta_chart_item){chart->chart, id}, &info) != TA_OK ||
        !info.line)
        return 0;
    return info.line + (uint32_t)(ln - 2);
}

/* globalThis in a chart: the global swapped in, the session's. */
static JSValue js_global_this(JSContext *context, JSValueConst this_value, int argc,
                              JSValueConst *argv) {
    (void)this_value, (void)argc, (void)argv;
    return JS_GetGlobalObject(context);
}

/* A realm: a context with In(), the clocks the config asks for, the XML DOM
 * prelude, and a globalThis that is the session's. Builtins stay mutable
 * (freezing them breaks ordinary code through the "override mistake"):
 * charts that do not trust each other should use
 * TA_DATAMODEL_ECMASCRIPT_REALM_ISOLATED. NULL if out of memory. */
static JSContext *realm_new(ta_datamodel_ecmascript *ecmascript) {
    JSContext *context = JS_NewContext(ecmascript->runtime);
    if (!context) return NULL;
    JSValue g = JS_GetGlobalObject(context);
    JS_DefinePropertyValueStr(context, g, "In", JS_NewCFunction(context, js_in, "In", 1), 0);
    JSAtom global_this = JS_NewAtom(context, "globalThis");
    int defined = global_this != JS_ATOM_NULL &&
                  JS_DefinePropertyGetSet(context, g, global_this,
                                          JS_NewCFunction(context, js_global_this, "globalThis", 0),
                                          JS_UNDEFINED, JS_PROP_CONFIGURABLE) >= 0;
    JS_FreeAtom(context, global_this);
    JS_FreeValue(context, g);
    if (!defined || !clocks_install(ecmascript, context)) {
        clear_exception(context);
        JS_FreeContext(context);
        return NULL;
    }
    JSValue r = JS_Eval(context, XML_PRELUDE, sizeof XML_PRELUDE - 1, "<xml>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        clear_exception(context);
        JS_FreeContext(context);
        return NULL;
    }
    JS_FreeValue(context, r);
    return context;
}

/* The shared realm, made at its first use. */
static int engine_open(ta_datamodel_ecmascript *ecmascript);

static JSContext *shared_realm(ta_datamodel_ecmascript *ecmascript) {
    if (!engine_open(ecmascript)) return NULL;
    if (!ecmascript->shared) ecmascript->shared = realm_new(ecmascript);
    return ecmascript->shared;
}

/* ---- modules ------------------------------------------------------------------- */

/* A chart declares a module with a chart-level <script src="pricing.mjs">
 * (TA_EXPRESSION_MODULE, its source the module's key in the image's table).
 * A context holds each module once, named by its image's content hash and
 * its key ("0123456789abcdef/lib/pricing.mjs"), so two versions of a file in
 * two images live side by side and a second chart of the same image loads
 * nothing more. An import resolves against its importer's key and is loaded
 * from the same image's table: nothing is read at run time. A module's
 * namespace sits on its chart's object, read-only, under the key's base name
 * (pricing); its functions run with the calling session's globals. A
 * module's state is the context's: it is in no blob or snapshot, and a
 * restore evaluates the modules again. */

enum { MODULE_HASH_DIGITS = 16, MODULE_PREFIX = MODULE_HASH_DIGITS + 1 };

static void hex_hash(uint64_t handle, char out[24]);

/* The refusal's text, once: the first reason a load gives is the one kept. */
static void module_refuse(ta_datamodel_ecmascript *ecmascript, const char *format, ...) {
    ta_buffer *refusal = ecmascript->refusal;
    if (!refusal || refusal->length) return;
    char text[512];
    va_list ap;
    va_start(ap, format);
    int length = vsnprintf(text, sizeof text, format, ap);
    va_end(ap);
    if (length <= 0) return;
    size_t written = (size_t)length < sizeof text ? (size_t)length : sizeof text - 1;
    if (refusal->pointer && refusal->capacity)
        memcpy(refusal->pointer, text, written < refusal->capacity ? written : refusal->capacity);
    refusal->length = written;
}

/* A module's key from its name: past the image's hash, NULL for a name of
 * no image (a bare specifier, a path above the image's root). */
static const char *module_key(const char *name) {
    size_t length = strlen(name);
    if (length <= MODULE_PREFIX || name[MODULE_HASH_DIGITS] != '/') return NULL;
    for (uint32_t i = 0; i < MODULE_HASH_DIGITS; i++) {
        char c = name[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return NULL;
    }
    return name + MODULE_PREFIX;
}

static ecmascript_module *module_find(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                                      const char *name) {
    for (uint32_t i = 0; i < ecmascript->module_count; i++) {
        ecmascript_module *module = &ecmascript->modules[i];
        if (module->context == context && !strcmp(module->name, name)) return module;
    }
    return NULL;
}

/* Forgets the modules recorded from `mark` on (quickjs freed them), or a
 * context's (it is freed). */
static void modules_forget(ta_datamodel_ecmascript *ecmascript, JSContext *context, uint32_t mark) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < ecmascript->module_count; i++) {
        ecmascript_module module = ecmascript->modules[i];
        if (i >= mark || (context && module.context == context))
            free(module.name);
        else
            ecmascript->modules[kept++] = module;
    }
    ecmascript->module_count = kept;
}

/* `./tax.mjs` against `<hash>/lib/pricing.mjs`: `<hash>/lib/tax.mjs`. The
 * dot segments resolve inside the importer's key, as the engine's own
 * normalizer does; one that climbs above the image's root, or a bare
 * specifier, names no module of the image. */
static char *module_normalize(JSContext *context, const char *base, const char *name,
                              void *opaque) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)opaque;
    ecmascript->import_base = base;
    ecmascript->import_name = name;
    size_t base_length = strlen(base), name_length = strlen(name);
    char *out = (char *)js_malloc(context, base_length + name_length + 1);
    if (!out) return NULL;
    size_t prefix = module_key(base) ? MODULE_PREFIX : 0;
    if (name[0] != '.' || !prefix) {
        memcpy(out, name, name_length + 1);
        return out;
    }
    size_t length = base_length;
    while (length > prefix && base[length - 1] != '/') length--;
    memcpy(out, base, length);
    const char *rest = name;
    for (;;) {
        if (rest[0] == '.' && rest[1] == '/') {
            rest += 2;
        } else if (rest[0] == '.' && rest[1] == '.' && rest[2] == '/') {
            if (length <= prefix) { /* above the image's root */
                memcpy(out, name, name_length + 1);
                return out;
            }
            length--;
            while (length > prefix && out[length - 1] != '/') length--;
            rest += 3;
        } else {
            break;
        }
    }
    memcpy(out + length, rest, strlen(rest) + 1);
    return out;
}

/* The line a compile error names, read from its stack ("at <name>:3:7"). */
static uint32_t module_error_line(JSContext *context, JSValueConst error, const char *name) {
    uint32_t line = 0;
    JSValue stack = JS_GetPropertyStr(context, error, "stack");
    const char *text = JS_IsString(stack) ? JS_ToCString(context, stack) : NULL;
    const char *at = text ? strstr(text, name) : NULL;
    if (at && at[strlen(name)] == ':')
        for (const char *digit = at + strlen(name) + 1; *digit >= '0' && *digit <= '9'; digit++)
            line = line * 10 + (uint32_t)(*digit - '0');
    if (text) JS_FreeCString(context, text);
    JS_FreeValue(context, stack);
    clear_exception(context);
    return line;
}

/* Compiles the image's module named `name` (its key's entry) in `context`
 * and records it; NULL with an exception, the refusal written. */
static JSModuleDef *module_compile(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                                   const char *name) {
    const char *key = module_key(name);
    uint32_t index = TA_NIL;
    if (key && ecmascript->loading_image) { /* only the image the load reads */
        char hash[24];
        hex_hash(ecmascript->loading_hash, hash);
        if (!strncmp(name, hash, MODULE_HASH_DIGITS))
            index = ta_image_module_by_key(ecmascript->loading_image,
                                           (ta_string_view){key, (uint32_t)strlen(key)});
    }
    ta_image_module_info info = {{0}, {0}};
    if (index == TA_NIL || ta_image_module(ecmascript->loading_image, index, &info) != TA_OK) {
        const char *base = ecmascript->import_base ? ecmascript->import_base : "";
        const char *importer = module_key(base) ? module_key(base) : base;
        module_refuse(ecmascript,
                      "`%s`, imported by `%s`, is not in the image: declare it with `<script src>`",
                      ecmascript->import_name ? ecmascript->import_name : name, importer);
        JS_ThrowReferenceError(context, "`%s` is not in the image",
                               ecmascript->import_name ? ecmascript->import_name : name);
        return NULL;
    }
    ecmascript_module *list = (ecmascript_module *)grow(
        ecmascript->modules, &ecmascript->module_capacity, ecmascript->module_count + 1,
        sizeof(ecmascript_module));
    char *copy = (char *)malloc(strlen(name) + 1);
    if (!list || !copy) {
        free(copy);
        if (list) ecmascript->modules = list;
        JS_ThrowOutOfMemory(context);
        return NULL;
    }
    ecmascript->modules = list;
    memcpy(copy, name, strlen(name) + 1);
    JSValue compiled =
        eval_file(context, "", (ta_string_view){(const char *)info.text.pointer, (uint32_t)info.text.length},
                  "", name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(compiled)) {
        free(copy);
        JSValue error = JS_GetException(context);
        const char *message = JS_ToCString(context, error);
        uint32_t line = module_error_line(context, error, name);
        if (line)
            module_refuse(ecmascript, "`%s` line %u: %s", key, line, message ? message : "an error");
        else
            module_refuse(ecmascript, "`%s`: %s", key, message ? message : "an error");
        if (message) JS_FreeCString(context, message);
        JS_Throw(context, error);
        return NULL;
    }
    JSModuleDef *definition = (JSModuleDef *)JS_VALUE_GET_PTR(compiled);
    JS_FreeValue(context, compiled); /* the context's list keeps it */
    ecmascript->modules[ecmascript->module_count++] = (ecmascript_module){context, copy, definition};
    return definition;
}

static JSModuleDef *module_loader(JSContext *context, const char *name, void *opaque,
                                  JSValueConst attributes) {
    (void)attributes;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)opaque;
    JSModuleDef *definition = module_compile(ecmascript, context, name);
    ecmascript->import_base = ecmascript->import_name = NULL;
    return definition;
}

/* What a failed evaluation threw, as the refusal: `lib/pricing.mjs`: Error: ... */
static void module_failed(ta_datamodel_ecmascript *ecmascript, JSContext *context, JSValue error,
                          const char *key) {
    const char *message = JS_ToCString(context, error);
    module_refuse(ecmascript, "`%s`: %s", key, message ? message : "an error");
    if (message) JS_FreeCString(context, message);
    JS_FreeValue(context, error);
    clear_exception(context);
}

/* Loads, links and evaluates the module `key` of the loading image in
 * `context`, and gives its namespace; TA_ERROR_UNSUPPORTED with the refusal
 * written (the chart is refused). A module is evaluated once per context. */
static ta_status module_load(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                             ta_string_view key, JSValue *out) {
    char *name = (char *)malloc(MODULE_PREFIX + key.length + 1);
    if (!name) return TA_ERROR_NO_MEMORY;
    hex_hash(ecmascript->loading_hash, name);
    name[MODULE_HASH_DIGITS] = '/';
    memcpy(name + MODULE_PREFIX, key.pointer, key.length);
    name[MODULE_PREFIX + key.length] = 0;
    char *own_key = name + MODULE_PREFIX;
    uint32_t mark = ecmascript->module_count;
    ecmascript_module *found = module_find(ecmascript, context, name);
    ecmascript->import_base = ecmascript->import_name = NULL;
    JSModuleDef *definition = found ? found->definition : module_compile(ecmascript, context, name);
    ta_status status = TA_OK;
    if (!definition) {
        clear_exception(context);
        status = TA_ERROR_UNSUPPORTED;
    } else {
        JSValue module = JS_DupValue(context, JS_MKPTR(JS_TAG_MODULE, definition));
        if (JS_ResolveModule(context, module) < 0) {
            /* quickjs freed every module not linked (our patch), this one too */
            modules_forget(ecmascript, NULL, mark);
            clear_exception(context);
            status = TA_ERROR_UNSUPPORTED;
        } else {
            ecmascript->operations = 0;
            JSValue promise = JS_EvalFunction(context, module);
            if (JS_IsException(promise)) {
                module_failed(ecmascript, context, JS_GetException(context), own_key);
                status = TA_ERROR_UNSUPPORTED;
            } else {
                JSPromiseStateEnum state = JS_PromiseState(context, promise);
                if (state == JS_PROMISE_REJECTED) {
                    module_failed(ecmascript, context, JS_PromiseResult(context, promise), own_key);
                    status = TA_ERROR_UNSUPPORTED;
                } else if (state == JS_PROMISE_PENDING) {
                    module_refuse(ecmascript,
                                  "`%s` awaits at its top level: a chart's module runs to its end "
                                  "when the chart is attached",
                                  own_key);
                    status = TA_ERROR_UNSUPPORTED;
                }
                JS_FreeValue(context, promise);
            }
            if (status == TA_OK) {
                *out = JS_GetModuleNamespace(context, definition);
                if (JS_IsException(*out)) {
                    clear_exception(context);
                    status = TA_ERROR_NO_MEMORY;
                }
            }
        }
    }
    free(name);
    return status;
}

/* The base name a chart gives a module's namespace: `lib/pricing.mjs` is
 * pricing. */
static ta_string_view module_base_name(ta_string_view key) {
    uint32_t start = key.length;
    while (start > 0 && key.pointer[start - 1] != '/' && key.pointer[start - 1] != '\\') start--;
    uint32_t end = key.length >= 4 && !memcmp(key.pointer + key.length - 4, ".mjs", 4)
                       ? key.length - 4
                       : key.length;
    return (ta_string_view){key.pointer + start, end > start ? end - start : 0};
}

/* Where a chart's modules load: a context, room for their namespaces in
 * declaration order (NULL: loaded only, to check them), and the buffer the
 * refusal's text goes to (NULL: none). */
typedef struct module_target {
    JSContext *context;
    JSValue *namespaces; /* room for the chart's modules, or NULL */
    ta_buffer *refusal;
} module_target;

/* Loads the chart's modules from its image; TA_ERROR_UNSUPPORTED with the
 * refusal written. */
static ta_status modules_load(ta_datamodel_ecmascript *ecmascript, const ecmascript_chart *chart,
                              const module_target *target) {
    const ta_image *image = ecmascript->loading_image;
    uint64_t hash = ecmascript->loading_hash;
    ta_buffer *refusal = ecmascript->refusal;
    ta_datamodel_environment *environment = ecmascript->environment;
    ecmascript->loading_image = chart->image;
    ecmascript->loading_hash = chart->hash;
    ecmascript->refusal = target->refusal;
    ecmascript->environment = NULL; /* the chart's, charged to no actor */
    if (target->refusal) target->refusal->length = 0;
    ta_status status = TA_OK;
    uint32_t module = 0;
    for (uint32_t e = 0; e < chart->expression_count && status == TA_OK; e++) {
        ta_expression_info info = {0, 0, 0, {0, 0}};
        if (ta_image_expression(chart->image, (ta_chart_item){chart->chart, e}, &info) != TA_OK ||
            info.kind != TA_EXPRESSION_MODULE)
            continue;
        JSValue space = JS_UNDEFINED;
        status = module_load(ecmascript, target->context, info.source, &space);
        if (status == TA_OK && target->namespaces)
            target->namespaces[module] = space;
        else
            JS_FreeValue(target->context, space);
        module++;
    }
    ecmascript->loading_image = image;
    ecmascript->loading_hash = hash;
    ecmascript->refusal = refusal;
    ecmascript->environment = environment;
    return status;
}

static uint32_t modules_declared(const ta_image *image, uint32_t chart, uint32_t expression_count) {
    uint32_t count = 0;
    for (uint32_t e = 0; e < expression_count; e++) {
        ta_expression_info info = {0, 0, 0, {0, 0}};
        if (ta_image_expression(image, (ta_chart_item){chart, e}, &info) == TA_OK &&
            info.kind == TA_EXPRESSION_MODULE)
            count++;
    }
    return count;
}

/* Puts each namespace on the chart's object, read-only. 0 if out of memory. */
static int modules_define(const ecmascript_chart *chart, JSContext *context, JSValueConst global,
                          const JSValue *namespaces) {
    uint32_t module = 0;
    for (uint32_t e = 0; e < chart->expression_count; e++) {
        ta_expression_info info = {0, 0, 0, {0, 0}};
        if (ta_image_expression(chart->image, (ta_chart_item){chart->chart, e}, &info) != TA_OK ||
            info.kind != TA_EXPRESSION_MODULE)
            continue;
        ta_string_view base = module_base_name(info.source);
        JSAtom atom = JS_NewAtomLen(context, base.pointer, base.length);
        int defined = atom != JS_ATOM_NULL &&
                      JS_DefinePropertyValue(context, global, atom,
                                             JS_DupValue(context, namespaces[module]),
                                             JS_PROP_ENUMERABLE) >= 0;
        JS_FreeAtom(context, atom);
        if (!defined) {
            clear_exception(context);
            return 0;
        }
        module++;
    }
    return 1;
}

/* A chart's code in `context`: its expressions not compiled yet, its object
 * not made. 0 if out of memory (nothing left allocated). */
static int code_open(ecmascript_code *code, JSContext *context, uint32_t expression_count) {
    code->getter = (JSValue *)malloc(sizeof(JSValue) * (expression_count + 1));
    code->setter = (JSValue *)malloc(sizeof(JSValue) * (expression_count + 1));
    if (!code->getter || !code->setter) {
        free(code->getter);
        free(code->setter);
        code->getter = code->setter = NULL;
        return 0;
    }
    for (uint32_t i = 0; i < expression_count; i++)
        code->getter[i] = code->setter[i] = JS_UNDEFINED;
    code->context = context;
    code->global = code->global_var = JS_UNDEFINED;
    return 1;
}

static void code_free(JSRuntime *runtime, ecmascript_code *code, uint32_t expression_count) {
    if (!code->context) return;
    for (uint32_t e = 0; code->getter && e < expression_count; e++) {
        JS_FreeValueRT(runtime, code->getter[e]);
        JS_FreeValueRT(runtime, code->setter[e]);
    }
    free(code->getter);
    free(code->setter);
    JS_FreeValueRT(runtime, code->global);
    JS_FreeValueRT(runtime, code->global_var);
    if (code->owns_context) {
        ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)JS_GetRuntimeOpaque(runtime);
        modules_forget(ecmascript, code->context, ecmascript->module_count);
        JS_FreeContext(code->context);
    }
    memset(code, 0, sizeof *code);
}

/* Swaps the session in as its context's global; session_leave swaps it
 * back. In() reads ecmascript->current. Entries nest. */
static void session_enter(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                          ecmascript_entry *entry) {
    entry->instance = instance;
    entry->previous = ecmascript->current;
    entry->global = JS_DupValue(instance->context, instance->global);
    entry->global_var = JS_DupValue(instance->context, instance->global_var);
    JS_SwapGlobals(instance->context, &entry->global, &entry->global_var);
    ecmascript->current = instance;
}

static void session_leave(ta_datamodel_ecmascript *ecmascript, ecmascript_entry *entry) {
    JSContext *context = entry->instance->context;
    JS_SwapGlobals(context, &entry->global, &entry->global_var);
    JS_FreeValue(context, entry->global);
    JS_FreeValue(context, entry->global_var);
    ecmascript->current = entry->previous;
}

/* Swaps in the session `handle` names, if it lives: 1 when entered. */
static int session_open(ta_datamodel_ecmascript *ecmascript, uint64_t handle,
                        ecmascript_entry *entry) {
    ecmascript_instance *instance = I(ecmascript, handle);
    if (!instance || !instance->live) return 0;
    session_enter(ecmascript, instance, entry);
    return 1;
}

/* The chart's modules on its object: the shared realm's namespaces, or, in a
 * session's own context, the modules loaded there (they were checked when
 * the chart was attached). 0 if out of memory. */
static int code_modules(ta_datamodel_ecmascript *ecmascript, ecmascript_chart *chart,
                        ecmascript_code *code) {
    if (!code->owns_context) return modules_define(chart, code->context, code->global, chart->namespaces);
    JSValue *namespaces = (JSValue *)calloc(chart->namespace_count, sizeof(JSValue));
    if (!namespaces) return 0;
    for (uint32_t i = 0; i < chart->namespace_count; i++) namespaces[i] = JS_UNDEFINED;
    int defined = modules_load(ecmascript, chart, &(module_target){code->context, namespaces, NULL}) ==
                      TA_OK &&
                  modules_define(chart, code->context, code->global, namespaces);
    for (uint32_t i = 0; i < chart->namespace_count; i++) JS_FreeValue(code->context, namespaces[i]);
    free(namespaces);
    return defined;
}

/* The chart's object: made once, its chart-level <script>s run on it, so
 * their function declarations are made once and every session of the chart
 * inherits them. What the scripts do besides declaring stays on the chart's
 * object, which a session shadows when its own run of the scripts makes its
 * variables; an exception there is the session's to raise. 0 if out of
 * memory. */
static int code_prepare(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance) {
    ecmascript_code *code = instance->code;
    if (!JS_IsUndefined(code->global)) return 1;
    JSContext *context = code->context;
    JSValue base = JS_GetGlobalObject(context);
    JSValue global = JS_NewObjectProto(context, base);
    JS_FreeValue(context, base);
    JSValue global_var = JS_NewGlobalVarRecord(context);
    if (JS_IsException(global) || JS_IsException(global_var)) {
        clear_exception(context);
        JS_FreeValue(context, global);
        JS_FreeValue(context, global_var);
        return 0;
    }
    code->global = global;
    code->global_var = global_var;
    ecmascript_chart *chart = instance->chart_context;
    if (chart->namespace_count && !code_modules(ecmascript, chart, code)) return 0;
    ecmascript_entry entry = {NULL, ecmascript->current, JS_DupValue(context, global),
                              JS_DupValue(context, global_var)};
    JS_SwapGlobals(context, &entry.global, &entry.global_var);
    ecmascript->current = NULL; /* In() is false here: no session runs */
    ta_datamodel_environment *environment = ecmascript->environment;
    ecmascript->environment = NULL; /* the chart's, charged to no actor */
    for (uint32_t e = 0; e < chart->expression_count; e++) {
        uint32_t kind = 0;
        expression_source(instance, e, &kind);
        if (kind != TA_EXPRESSION_GLOBAL_SCRIPT) continue;
        ecmascript->operations = 0;
        JSValue f = get_getter(instance, e);
        JSValue r = JS_IsException(f) ? f : JS_EvalFunction(context, f);
        if (JS_IsException(r))
            drop_exception(context); /* the session's run raises it */
        else
            JS_FreeValue(context, r);
    }
    ecmascript->environment = environment;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    JS_SwapGlobals(context, &entry.global, &entry.global_var);
    JS_FreeValue(context, entry.global);
    JS_FreeValue(context, entry.global_var);
    ecmascript->current = entry.previous;
    return 1;
}

/* ---- vtable ---------------------------------------------------------------------------- */

static void chart_free(ta_datamodel_ecmascript *ecmascript, ecmascript_chart *chart) {
    code_free(ecmascript->runtime, &chart->code, chart->expression_count);
    for (uint32_t i = 0; chart->namespaces && i < chart->namespace_count; i++)
        JS_FreeValueRT(ecmascript->runtime, chart->namespaces[i]);
    free(chart->namespaces);
    free(chart);
}

/* a chart lost its last system or session: idle (kept), evicting the oldest */
static void chart_unused(ta_datamodel_ecmascript *ecmascript, ecmascript_chart *chart) {
    if (chart->refs || chart->instance_count) return;
    chart->idle_since = ++ecmascript->clock;
    ecmascript->idle_count++;
    while (ecmascript->idle_count > ECMASCRIPT_IDLE_CHARTS) {
        uint32_t old = NONE;
        for (uint32_t i = 0; i < ecmascript->chart_count; i++) {
            ecmascript_chart *c = ecmascript->charts[i];
            if (!c->refs && !c->instance_count &&
                (old == NONE || c->idle_since < ecmascript->charts[old]->idle_since))
                old = i;
        }
        if (old == NONE) break;
        chart_free(ecmascript, ecmascript->charts[old]);
        ecmascript->charts[old] = ecmascript->charts[--ecmascript->chart_count];
        ecmascript->idle_count--;
    }
}

static void chart_use(ta_datamodel_ecmascript *ecmascript, ecmascript_chart *chart, int session) {
    if (!chart->refs && !chart->instance_count) ecmascript->idle_count--;
    if (session)
        chart->instance_count++;
    else
        chart->refs++;
}

/* A new chart's modules, loaded and evaluated now, so an import the image
 * lacks or a module that does not compile refuses the attach with its text:
 * into the shared realm, where its sessions find them, or, for an isolated
 * datamodel, into a context made to check them (each session loads them
 * into its own). */
static ta_status chart_modules(ta_datamodel_ecmascript *ecmascript, ecmascript_chart *chart,
                               ta_buffer *refusal) {
    uint32_t count = modules_declared(chart->image, chart->chart, chart->expression_count);
    if (!count) return TA_OK;
    if (ecmascript->realm == TA_DATAMODEL_ECMASCRIPT_REALM_ISOLATED) {
        chart->namespace_count = count;
        JSContext *check = realm_new(ecmascript);
        if (!check) return TA_ERROR_NO_MEMORY;
        ta_status status = modules_load(ecmascript, chart, &(module_target){check, NULL, refusal});
        modules_forget(ecmascript, check, ecmascript->module_count);
        JS_FreeContext(check);
        return status;
    }
    JSContext *shared = shared_realm(ecmascript);
    chart->namespaces = (JSValue *)calloc(count, sizeof(JSValue));
    if (!shared || !chart->namespaces) return TA_ERROR_NO_MEMORY;
    for (uint32_t i = 0; i < count; i++) chart->namespaces[i] = JS_UNDEFINED;
    chart->namespace_count = count;
    return modules_load(ecmascript, chart, &(module_target){shared, chart->namespaces, refusal});
}

static ta_status ecmascript_attach(void *datamodel, const ta_datamodel_chart *chart,
                                   void **context) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    if (!engine_open(ecmascript)) return TA_ERROR_NO_MEMORY;
    ta_image_info image_info;
    image_info.size = sizeof image_info;
    ta_image_get_info(chart->image, &image_info);
    /* the same chart attached again: share it. A chart in use is shared only
     * through the same image (its image must stay valid while used); an idle
     * one is adopted by any image with the same content. */
    for (uint32_t i = 0; i < ecmascript->chart_count; i++) {
        ecmascript_chart *c = ecmascript->charts[i];
        if (c->hash != image_info.content_hash || c->chart != chart->chart ||
            c->binding != chart->binding)
            continue;
        int idle = !c->refs && !c->instance_count;
        if (!idle && c->image != chart->image) continue;
        c->image = chart->image;
        c->segment = chart->segment;
        chart_use(ecmascript, c, 0);
        *context = c;
        return TA_OK;
    }
    ecmascript_chart *chart_state = (ecmascript_chart *)calloc(1, sizeof *chart_state);
    ecmascript_chart **list =
        (ecmascript_chart **)grow(ecmascript->charts, &ecmascript->chart_capacity,
                                  ecmascript->chart_count + 1, sizeof(ecmascript_chart *));
    if (!chart_state || !list) {
        free(chart_state);
        return TA_ERROR_NO_MEMORY;
    }
    ecmascript->charts = list;
    ecmascript->charts[ecmascript->chart_count++] = chart_state;
    chart_state->image = chart->image;
    chart_state->hash = image_info.content_hash;
    chart_state->refs = 1;
    chart_state->chart = chart->chart;
    chart_state->segment = chart->segment;
    chart_state->binding = chart->binding;
    chart_state->expression_count = ta_image_expression_count(chart->image, chart->chart);
    chart_state->code.global = chart_state->code.global_var = JS_UNDEFINED;
    ta_status status = chart_modules(ecmascript, chart_state, chart->error);
    if (status != TA_OK) {
        ecmascript->chart_count--;
        chart_free(ecmascript, chart_state);
        return status;
    }
    *context = chart_state;
    return TA_OK;
}

static void ecmascript_detach(void *datamodel, void *context) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ecmascript_chart *chart = (ecmascript_chart *)context;
    if (!chart || !chart->refs) return;
    chart->refs--;
    chart_unused(ecmascript,
                 chart); /* kept while sessions of it live (they may outlive the detach) */
}

static void def_ro(JSContext *context, JSValueConst obj, const char *name, JSValue v) {
    JS_DefinePropertyValueStr(context, obj, name, v, JS_PROP_ENUMERABLE);
}

static int record_empty(JSContext *context, JSValueConst record) {
    JSPropertyEnum *props;
    uint32_t n;
    if (JS_GetOwnPropertyNames(context, &props, &n, record, JS_GPN_STRING_MASK) < 0) {
        clear_exception(context);
        return 0;
    }
    JS_FreePropertyEnum(context, props, n);
    return n == 0;
}

/* The session's global: in its chart's code in the shared realm, or in a
 * context of its own (isolated), its chart's object prepared there.
 * 0 if out of memory (nothing left allocated). */
static int instance_realm(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                          ecmascript_chart *chart) {
    instance->chart_context = chart;
    instance->init = instance->global = instance->global_var = JS_UNDEFINED;
    if (ecmascript->realm == TA_DATAMODEL_ECMASCRIPT_REALM_ISOLATED) {
        JSContext *context = realm_new(ecmascript);
        if (!context) return 0;
        if (!code_open(&instance->own, context, chart->expression_count)) {
            JS_FreeContext(context);
            return 0;
        }
        instance->own.owns_context = 1;
        instance->code = &instance->own;
    } else {
        if (!chart->code.context) {
            JSContext *context = shared_realm(ecmascript);
            if (!context || !code_open(&chart->code, context, chart->expression_count)) return 0;
        }
        instance->code = &chart->code;
    }
    instance->context = instance->code->context;
    if (code_prepare(ecmascript, instance)) {
        instance->global = JS_NewObjectProto(instance->context, instance->code->global);
        /* a chart whose scripts declare no global let or const: no session
         * makes one (a script in executable content runs in a block), so
         * its sessions share the chart's empty record */
        instance->global_var = record_empty(instance->context, instance->code->global_var)
                                   ? JS_DupValue(instance->context, instance->code->global_var)
                                   : JS_NewGlobalVarRecord(instance->context);
        if (!JS_IsException(instance->global) && !JS_IsException(instance->global_var)) return 1;
        clear_exception(instance->context);
    }
    JS_FreeValue(instance->context, instance->global);
    JS_FreeValue(instance->context, instance->global_var);
    instance->global = instance->global_var = JS_UNDEFINED;
    code_free(ecmascript->runtime, &instance->own, chart->expression_count);
    instance->code = NULL;
    instance->context = NULL;
    return 0;
}

static ta_status ecmascript_create(void *datamodel, const ta_datamodel_start *start_,
                                   uint64_t *out) {
    void *chart_context = start_->chart_context;
    const ta_datamodel_system_variables *variables = start_->system_variables;
    ta_payload init = start_->init;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ecmascript_chart *chart = (ecmascript_chart *)chart_context;
    /* freed sessions stay in their slot as non-live tombstones, threaded
     * through next_free, and are reused (sessions churn under <invoke>) */
    uint32_t slot = ecmascript->free_slot;
    ecmascript_instance *instance;
    if (slot != NONE) {
        instance = ecmascript->instances[slot];
        ecmascript->free_slot = instance->next_free;
        memset(instance, 0, sizeof *instance);
    } else {
        ecmascript_instance **list = (ecmascript_instance **)grow(
            ecmascript->instances, &ecmascript->instance_capacity, ecmascript->instance_count + 1,
            sizeof(ecmascript_instance *));
        if (list) ecmascript->instances = list;
        instance = list ? (ecmascript_instance *)calloc(1, sizeof *instance) : NULL;
        if (!instance) return TA_ERROR_NO_MEMORY;
        slot = ecmascript->instance_count++;
        ecmascript->instances[slot] = instance;
    }
    chart_use(ecmascript, chart, 1);
    if (!instance_realm(ecmascript, instance, chart)) goto nomem;
    JSContext *context = instance->context;
    JSValue g = instance->global;
    def_ro(context, g, "_sessionid",
           JS_NewStringLen(context, variables->sessionid.pointer, variables->sessionid.length));
    def_ro(context, g, "_name",
           JS_NewStringLen(context, variables->name.pointer, variables->name.length));
    JSValue io = JS_NewObject(context);
    for (uint32_t i = 0; i < variables->io_processor_count; i++) {
        JSValue e = JS_NewObject(context);
        JS_SetPropertyStr(context, e, "location",
                          JS_NewStringLen(context, variables->io_processors[i].location.pointer,
                                          variables->io_processors[i].location.length));
        char key[256];
        uint32_t kl = variables->io_processors[i].type.length < 255
                          ? variables->io_processors[i].type.length
                          : 255;
        memcpy(key, variables->io_processors[i].type.pointer, kl);
        key[kl] = 0;
        JS_DefinePropertyValueStr(context, io, key, JS_DupValue(context, e), JS_PROP_C_W_E);
        /* short names used by many documents and the W3C tests */
        const char *alias = NULL;
        if (kl > 20 && !strcmp(key + kl - 20, "#SCXMLEventProcessor")) alias = "scxml";
        if (kl > 24 && !strcmp(key + kl - 24, "#BasicHTTPEventProcessor")) alias = "basichttp";
        if (alias) JS_SetPropertyStr(context, io, alias, JS_DupValue(context, e));
        JS_FreeValue(context, e);
    }
    def_ro(context, g, "_ioprocessors", io);
    uint32_t nd = ta_image_data_count(chart->image, chart->chart);
    for (uint32_t i = 0; i < nd; i++) { /* declared from the start (late binding: undefined);
                                           configurable: a live migration may drop them */
        ta_data_info data_info;
        ta_image_data(chart->image, (ta_chart_item){chart->chart, i}, &data_info);
        JS_DefinePropertyValueStr(context, g, data_info.id.pointer, JS_UNDEFINED, JS_PROP_C_W_E);
    }
    instance->init = JS_DupValue(context, payload_get(ecmascript, init));
    ecmascript_release(ecmascript, init); /* the init payload reference is passed to us */
    instance->live = 1;
    ecmascript->instance_live++;
    *out = (uint64_t)slot + 1;
    return TA_OK;
nomem:
    chart->instance_count--;
    chart_unused(ecmascript, chart);
    memset(instance, 0, sizeof *instance);
    instance->next_free = ecmascript->free_slot;
    ecmascript->free_slot = slot;
    ecmascript_release(ecmascript, init);
    return TA_ERROR_NO_MEMORY;
}

static void instance_free(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance) {
    if (!instance || !instance->live) return;
    JS_FreeValue(instance->context, instance->init);
    JS_FreeValue(instance->context, instance->global);
    JS_FreeValue(instance->context, instance->global_var);
    free(instance->string);
    instance->string = NULL;
    code_free(ecmascript->runtime, &instance->own, instance->chart_context->expression_count);
    instance->init = instance->global = instance->global_var = JS_UNDEFINED;
    instance->code = NULL;
    instance->context = NULL;
    instance->live = 0;
    ecmascript->instance_live--;
    if (ecmascript->current == instance) ecmascript->current = NULL;
    instance->chart_context->instance_count--;
    chart_unused(ecmascript, instance->chart_context);
}

static void ecmascript_destroy(const ta_datamodel_call *call) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ecmascript_instance *instance = I(ecmascript, handle);
    if (!instance || !instance->live) return;
    instance_free(ecmascript, instance);
    instance->next_free = ecmascript->free_slot;
    ecmascript->free_slot = (uint32_t)(handle - 1);
}

#define ENTER(es, h, env_)                                                                         \
    ecmascript_instance *instance = I((es), (h));                                                  \
    if (!instance || !instance->live) return TA_ERROR_EXECUTION;                                   \
    instance->environment = (env_)

static ta_status ecmascript_init_data_(void *datamodel, uint64_t handle,
                                       ta_datamodel_environment *environment,
                                       uint32_t declaration) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    ta_data_info data_info;
    if (ta_image_data(instance->chart_context->image,
                      (ta_chart_item){instance->chart_context->chart, declaration},
                      &data_info) != TA_OK)
        return TA_ERROR_EXECUTION;
    JSValue v = JS_UNDEFINED;
    ta_status status = TA_OK;
    int from_init = 0;
    if (JS_IsObject(instance->init)) {
        JSAtom a = JS_NewAtom(instance->context, data_info.id.pointer);
        if (JS_HasProperty(instance->context, instance->init, a) == 1) {
            v = JS_GetProperty(instance->context, instance->init, a);
            from_init = 1;
        }
        JS_FreeAtom(instance->context, a);
    }
    if (!from_init && data_info.expression != TA_NIL) {
        status = value_of(ecmascript, instance, data_info.expression, &v);
        if (status != TA_OK) v = JS_UNDEFINED;
    }
    int assigned;
    if (!strcmp(data_info.id.pointer, "__proto__"))
        assigned = JS_DefinePropertyValueStr(instance->context, instance->global,
                                            data_info.id.pointer, v, JS_PROP_C_W_E);
    else
        assigned = JS_SetPropertyStr(instance->context, instance->global,
                                     data_info.id.pointer, v);
    if (assigned != 1) { /* a failed assignment is error.execution, never silent */
        clear_exception(instance->context);
        status = TA_ERROR_EXECUTION;
    }
    instance->environment = NULL;
    return status;
}

static JSValue str_or_undef(JSContext *context, ta_string_view s) {
    return s.length ? JS_NewStringLen(context, s.pointer, s.length) : JS_UNDEFINED;
}

static ta_status ecmascript_bind_event_(void *datamodel, uint64_t handle,
                                        ta_datamodel_environment *environment,
                                        const ta_event_view *view) {
    (void)environment;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ecmascript_instance *instance = I(ecmascript, handle);
    if (!instance || !instance->live) return TA_ERROR_EXECUTION;
    JSContext *context = instance->context;
    static const char *const types[] = {"platform", "internal", "external"};
    JSValue o = JS_NewObject(context);
    JS_SetPropertyStr(context, o, "name",
                      JS_NewStringLen(context, view->name.pointer, view->name.length));
    JS_SetPropertyStr(context, o, "type", JS_NewString(context, types[view->type % 3]));
    JS_SetPropertyStr(context, o, "sendid", str_or_undef(context, view->sendid));
    JS_SetPropertyStr(context, o, "origin", str_or_undef(context, view->origin));
    JS_SetPropertyStr(context, o, "origintype", str_or_undef(context, view->origintype));
    JS_SetPropertyStr(context, o, "invokeid", str_or_undef(context, view->invokeid));
    JS_SetPropertyStr(context, o, "data",
                      JS_DupValue(context, payload_get(ecmascript, view->data)));
    if (view->size >= sizeof *view && view->raw.length)
        JS_SetPropertyStr(context, o, "raw",
                          JS_NewStringLen(context, view->raw.pointer, view->raw.length));
    JS_DefinePropertyValueStr(context, instance->global, "_event", o,
                              JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
    return TA_OK;
}

static ta_status ecmascript_condition_(void *datamodel, uint64_t handle,
                                       ta_datamodel_environment *environment,
                                       ta_expression expression, int *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue v;
    ta_status status = value_of(ecmascript, instance, expression, &v);
    if (status == TA_OK) {
        int b = JS_ToBool(instance->context, v);
        JS_FreeValue(instance->context, v);
        if (b < 0) {
            clear_exception(instance->context);
            status = TA_ERROR_EXECUTION;
        } else {
            *out = b;
        }
    }
    instance->environment = NULL;
    return status;
}

static ta_status ecmascript_string_(void *datamodel, uint64_t handle,
                                    ta_datamodel_environment *environment, ta_expression expression,
                                    ta_string_view *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue v;
    ta_status status = value_of(ecmascript, instance, expression, &v);
    if (status == TA_OK) status = to_string_out(instance, v, 0, out);
    instance->environment = NULL;
    return status;
}

static ta_status ecmascript_assign_(void *datamodel, uint64_t handle,
                                    ta_datamodel_environment *environment, ta_expression location,
                                    ta_expression value) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue v;
    ta_status status = value_of(ecmascript, instance, value, &v);
    if (status == TA_OK) status = assign_to(ecmascript, instance, location, v);
    instance->environment = NULL;
    return status;
}

static ta_status ecmascript_assign_string(const ta_datamodel_call *call, ta_expression location,
                                          ta_string_view v) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, NULL);
    ecmascript_entry entry;
    session_enter(ecmascript, instance, &entry);
    ta_status status = assign_to(ecmascript, instance, location,
                                 JS_NewStringLen(instance->context, v.pointer, v.length));
    session_leave(ecmascript, &entry);
    return status;
}

static ta_status ecmascript_script_(void *datamodel, uint64_t handle,
                                    ta_datamodel_environment *environment,
                                    ta_expression expression) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue v;
    ta_status status = value_of(ecmascript, instance, expression, &v);
    if (status == TA_OK) JS_FreeValue(instance->context, v);
    instance->environment = NULL;
    return status;
}

static ta_status ecmascript_log_(void *datamodel, uint64_t handle,
                                 ta_datamodel_environment *environment, ta_expression expression,
                                 ta_string_view *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue v;
    ta_status status = value_of(ecmascript, instance, expression, &v);
    if (status == TA_OK) status = to_string_out(instance, v, 1, out);
    instance->environment = NULL;
    return status;
}

/* The <foreach> item copy is host memory outside the engine's heap, so it is
 * checked against the same memory limit the engine enforces. */
static ta_status foreach_memory_failure(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                                        JSValue array) {
    JS_FreeValue(context, array);
    ecmascript->failure = TA_DATAMODEL_FAILURE_MEMORY;
    ecmascript->failure_length = 0;
    return TA_ERROR_NO_MEMORY;
}

static ta_status ecmascript_foreach_begin_(void *datamodel, uint64_t handle,
                                           ta_datamodel_environment *environment, ta_expression arr,
                                           uint64_t *iter, uint32_t *n) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    JSValue a;
    ta_status status = value_of(ecmascript, instance, arr, &a);
    instance->environment = NULL;
    if (status != TA_OK) return status;
    int64_t length = 0;
    if (!JS_IsArray(a) || JS_GetLength(instance->context, a, &length) < 0 || length < 0 ||
        length > 0x7FFFFFFF) {
        clear_exception(instance->context);
        if (ecmascript->failure == TA_DATAMODEL_FAILURE_NONE) { /* nothing threw: say why */
            static const char why[] = "TypeError: <foreach> array is not an array";
            ecmascript->failure = TA_DATAMODEL_FAILURE_EXCEPTION;
            memcpy(ecmascript->failure_message, why, sizeof why - 1);
            ecmascript->failure_length = sizeof why - 1;
        }
        JS_FreeValue(instance->context, a);
        return TA_ERROR_EXECUTION;
    }
    size_t item_count = (size_t)length + 1;
    size_t memory_limit = ecmascript->memory_limit ? ecmascript->memory_limit
                                                   : TA_DATAMODEL_ECMASCRIPT_MEMORY_LIMIT_DEFAULT;
    if (item_count > SIZE_MAX / sizeof(JSValue) ||
        item_count * sizeof(JSValue) > memory_limit)
        return foreach_memory_failure(ecmascript, instance->context, a);
    JSValue *items = (JSValue *)malloc(item_count * sizeof(JSValue));
    if (!items) return foreach_memory_failure(ecmascript, instance->context, a);
    uint32_t slot;
    if (ecmascript->iteration_free != NONE) {
        slot = ecmascript->iteration_free;
        ecmascript->iteration_free =
            ecmascript->iterations[slot].count; /* free list threaded through n */
    } else {
        ecmascript_iterator *iterator = (ecmascript_iterator *)grow(
            ecmascript->iterations, &ecmascript->iteration_capacity,
            ecmascript->iteration_count + 1, sizeof(ecmascript_iterator));
        if (!iterator) {
            free(items);
            return foreach_memory_failure(ecmascript, instance->context, a);
        }
        ecmascript->iterations = iterator;
        slot = ecmascript->iteration_count++;
    }
    ecmascript_iterator *iterator = &ecmascript->iterations[slot];
    iterator->context = instance->context;
    iterator->count = (uint32_t)length;
    iterator->items = items;
    for (uint32_t i = 0; i < iterator->count; i++) /* shallow copy */
        iterator->items[i] = JS_GetPropertyUint32(instance->context, a, i);
    JS_FreeValue(instance->context, a);
    ecmascript->iteration_live++;
    *iter = (uint64_t)slot + 1;
    *n = iterator->count;
    return TA_OK;
}

static ta_status ecmascript_foreach_item(const ta_datamodel_call *call,
                                         const ta_datamodel_loop *loop) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    uint64_t iter = loop->iter;
    uint32_t i = loop->i;
    ta_expression item = loop->item;
    ta_expression index = loop->index;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, NULL);
    ecmascript_iterator *iterator = &ecmascript->iterations[iter - 1];
    ecmascript_entry entry;
    session_enter(ecmascript, instance, &entry);
    declare_if_missing(instance, item);
    ta_status status =
        assign_to(ecmascript, instance, item, JS_DupValue(instance->context, iterator->items[i]));
    if (status == TA_OK && index != TA_NIL) {
        declare_if_missing(instance, index);
        status = assign_to(ecmascript, instance, index, JS_NewInt32(instance->context, (int32_t)i));
    }
    session_leave(ecmascript, &entry);
    return status;
}

static void ecmascript_foreach_end(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    void *datamodel = call->datamodel;
    uint64_t iter = loop->iter;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    if (!iter || iter > ecmascript->iteration_count) return;
    ecmascript_iterator *iterator = &ecmascript->iterations[iter - 1];
    if (!iterator->context) return;
    for (uint32_t i = 0; i < iterator->count; i++)
        JS_FreeValue(iterator->context, iterator->items[i]);
    free(iterator->items);
    iterator->items = NULL;
    iterator->context = NULL;
    iterator->count = ecmascript->iteration_free;
    ecmascript->iteration_free = (uint32_t)(iter - 1);
    ecmascript->iteration_live--;
}

static ta_status ecmascript_capture_(void *datamodel, uint64_t handle,
                                     ta_datamodel_environment *environment,
                                     const ta_datamodel_capture *capture, ta_payload *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    ta_status status = TA_OK;
    JSValue v;
    if (capture->content != TA_NIL) {
        status = value_of(ecmascript, instance, capture->content, &v);
    } else {
        v = JS_NewObject(instance->context);
        for (uint32_t i = 0; i < capture->namelist_count && status == TA_OK; i++) {
            JSValue x;
            status = value_of(ecmascript, instance, capture->namelist[i], &x);
            if (status != TA_OK) break;
            ta_string_view name = expression_source(instance, capture->namelist[i], NULL);
            char key[256];
            uint32_t kl = name.length < 255 ? name.length : 255;
            memcpy(key, name.pointer, kl);
            key[kl] = 0;
            JS_DefinePropertyValueStr(instance->context, v, key, x, JS_PROP_C_W_E);
        }
        for (uint32_t i = 0; i < capture->param_count && status == TA_OK; i++) {
            JSValue x;
            status = value_of(ecmascript, instance, capture->params[2 * i + 1], &x);
            if (status != TA_OK) break;
            ta_string_view name =
                ta_image_string(instance->chart_context->image, capture->params[2 * i]);
            JS_DefinePropertyValueStr(instance->context, v, name.pointer, x,
                                      JS_PROP_C_W_E); /* image strings are NUL-terminated */
        }
        if (status != TA_OK) JS_FreeValue(instance->context, v);
    }
    instance->environment = NULL;
    if (status != TA_OK) return status;
    *out = payload_new(ecmascript, v);
    if (!*out) {
        JS_FreeValue(instance->context, v);
        return TA_ERROR_NO_MEMORY;
    }
    return TA_OK;
}

/* ---- storing sessions: hibernation, export, snapshots ------------------------------------
 * A session is stored as [3, chart hash, state] with state = { g: [[name,
 * value, flags]] the own properties of its global (<data>, var, implicit
 * globals, _event), l: [[name, kind, value]] its global let/const bindings
 * (kind 0: uninitialized, 1: let, 2: const), s: system variables
 * (snapshots), i: invoke params }. The chart's object is not stored: its
 * functions come back with the chart. JS_WriteObject keeps the object graph
 * (shared references, cycles, Date/Map/Set/typed arrays); what it cannot
 * write (a function, an Error, a Promise...) is TA_ERROR_UNSUPPORTED, and
 * ta_datamodel_ecmascript_last_error names the variable (and the line).
 * Changes to builtins are not stored. */

enum { SESSION_FORMAT = 3, SNAPSHOT_FORMAT = 3 };

static int is_sysvar(const char *n) {
    return !strcmp(n, "_sessionid") || !strcmp(n, "_name") || !strcmp(n, "_ioprocessors");
}

static void set_error(ta_datamodel_ecmascript *ecmascript, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(ecmascript->error, sizeof ecmascript->error, format, ap);
    va_end(ap);
}

static void hex_hash(uint64_t handle, char out[24]) {
    snprintf(out, 24, "%016llx", (unsigned long long)handle);
}

static uint32_t u32_at(JSContext *context, JSValueConst arr, uint32_t i) {
    uint32_t v = 0;
    JSValue x = JS_GetPropertyUint32(context, arr, i);
    if (JS_ToUint32(context, &v, x) < 0) clear_exception(context);
    JS_FreeValue(context, x);
    return v;
}

static JSValue tuple(JSContext *context, int n, JSValue *v) { /* consumes v */
    JSValue a = JS_NewArray(context);
    for (int i = 0; i < n; i++)
        JS_SetPropertyUint32(context, a, (uint32_t)i, v[i]);
    return a;
}

static void free_descriptor(JSContext *context, JSPropertyDescriptor *d) {
    JS_FreeValue(context, d->value);
    JS_FreeValue(context, d->getter);
    JS_FreeValue(context, d->setter);
}

static int is_data_id(const ecmascript_chart *chart, const char *name) {
    uint32_t nd = ta_image_data_count(chart->image, chart->chart);
    size_t l = strlen(name);
    for (uint32_t d = 0; d < nd; d++) {
        ta_data_info data_info;
        if (ta_image_data(chart->image, (ta_chart_item){chart->chart, d}, &data_info) == TA_OK &&
            data_info.id.length == l && !memcmp(data_info.id.pointer, name, l))
            return 1;
    }
    return 0;
}

/* Write with a quarter of the stack: reading back needs more stack per
 * nesting level than writing, so whatever is written can be read again (a
 * value too deep fails here, cleanly — not at the next load, which would brick
 * the session). NULL with the exception pending on failure. */
static uint8_t *write_obj(ta_datamodel_ecmascript *ecmascript, JSContext *context, JSValueConst v,
                          size_t *sz) {
    *sz = 0;
    JS_UpdateStackTop(ecmascript->runtime);
    JS_SetMaxStackSize(ecmascript->runtime, ecmascript->stack_size / 4);
    uint8_t *b = JS_WriteObject(context, sz, v, JS_WRITE_OBJ_REFERENCE);
    JS_SetMaxStackSize(ecmascript->runtime, ecmascript->stack_size);
    return b;
}

/* Finds what in a value JS_WriteObject cannot write: [path, kind, detail]
 * with kind 0 a function (detail: it), 1 a class (detail: it), 2 an object of
 * another class (detail: its name); null if nothing is found. */
static const char EXPLAIN_JS[] =
    "(function(ts,fts,keys,isA,S,J){"
    "var ok=/^\\[object (Object|Array|Date|RegExp|Map|Set|ArrayBuffer|Number|String|Boolean|"
    "BigInt|(Big)?(Int|Uint|Float)(8|16|32|64)(Clamped)?Array)\\]$/,id=/^[A-Za-z_$][\\w$]*$/;"
    "return function(v,p){var seen=new S(),hit=null;"
    "function walk(v,p,d){if(hit||d>1000)return;"
    "if(typeof v==='function'){var c=false;try{c=/^class\\b/.test(fts.call(v))}catch(e){}"
    "hit=[p,c?1:0,v];return}"
    "if(v===null||typeof v!=='object'||seen.has(v))return;seen.add(v);"
    "var t=ts.call(v);if(!ok.test(t)){hit=[p,2,t.slice(8,-1)];return}"
    "if(t==='[object Map]'){var i=0;v.forEach(function(x,k){walk(k,p+' (key '+i+')',d+1);"
    "walk(x,p+' (value '+(i++)+')',d+1)});return}"
    "if(t==='[object Set]'){var j=0;v.forEach(function(x){walk(x,p+' (item '+(j++)+')',d+1)});"
    "return}"
    "var ks=keys(v),a=isA(v);for(var i=0;i<ks.length&&!hit;i++){var k=ks[i];"
    "walk(v[k],a?p+'['+k+']':id.test(k)?p+'.'+k:p+'['+J(k)+']',d+1)}}"
    "try{walk(v,p,0)}catch(e){}return hit}})"
    "(Object.prototype.toString,Function.prototype.toString,Object.keys,Array.isArray,Set,"
    "JSON.stringify)";

/* Can variable `name` holding v be stored? If not: 1, and ecmascript->error says why. */
static int explain_var(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                       const ecmascript_chart *chart, const char *name, JSValueConst v) {
    size_t sz;
    uint8_t *b = write_obj(ecmascript, context, v, &sz);
    if (b) {
        js_free(context, b);
        return 0;
    }
    char why[160] = "";
    JSValue ex = JS_GetException(context);
    const char *m = JS_ToCString(context, ex);
    if (m) {
        snprintf(why, sizeof why, "%s", m);
        JS_FreeCString(context, m);
    }
    JS_FreeValue(context, ex);
    clear_exception(context);
    if (JS_IsUndefined(ecmascript->explain)) {
        ecmascript->operations = 0;
        ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
        ecmascript->explain = JS_Eval(ecmascript->auxiliary, EXPLAIN_JS, sizeof EXPLAIN_JS - 1,
                                      "<explain>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(ecmascript->explain)) {
            clear_exception(ecmascript->auxiliary);
            ecmascript->explain = JS_UNDEFINED;
        }
    }
    JSValue hit = JS_UNDEFINED;
    if (!JS_IsUndefined(ecmascript->explain)) {
        ecmascript->operations = 0;
        ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
        JSValue args[2] = {JS_DupValue(ecmascript->auxiliary, v),
                           JS_NewString(ecmascript->auxiliary, name)};
        hit = JS_Call(ecmascript->auxiliary, ecmascript->explain, JS_UNDEFINED, 2, args);
        JS_FreeValue(ecmascript->auxiliary, args[0]);
        JS_FreeValue(ecmascript->auxiliary, args[1]);
        if (JS_IsException(hit)) {
            clear_exception(ecmascript->auxiliary);
            hit = JS_UNDEFINED;
        }
    }
    if (!JS_IsArray(hit)) {
        set_error(ecmascript, "variable '%s' cannot be stored: %s", name,
                  why[0] ? why : "unsupported value");
        JS_FreeValue(ecmascript->auxiliary, hit);
        return 1;
    }
    JSValue pv = JS_GetPropertyUint32(ecmascript->auxiliary, hit, 0),
            dv = JS_GetPropertyUint32(ecmascript->auxiliary, hit, 2);
    uint32_t kind = u32_at(ecmascript->auxiliary, hit, 1);
    const char *path = JS_ToCString(ecmascript->auxiliary, pv);
    char at[48] = "";
    uint32_t line = kind < 2 ? function_line(ecmascript->auxiliary, chart, dv) : 0;
    if (line) snprintf(at, sizeof at, " (line %u)", (unsigned)line);
    int self = path && !strcmp(path, name);
    if (kind == 1) {
        set_error(
            ecmascript,
            "variable '%s' cannot be stored: %s%s is a class%s; classes are not stored — keep "
            "the data in plain objects and the code in top-level function declarations",
            name,
            self   ? ""
            : path ? path
                   : "?",
            self ? "it" : "", at);
    } else if (kind == 0 && self) {
        set_error(ecmascript,
                  "variable '%s' cannot be stored: it holds a function%s; a session stores no "
                  "functions: declare `function %s(...) {...}` at the top level of a chart-level "
                  "<script>, where it is the chart's",
                  name, at, name);
    } else if (kind == 0) {
        set_error(ecmascript,
                  "variable '%s' cannot be stored: %s is a function%s; functions in data are not "
                  "stored",
                  name, path ? path : "?", at);
    } else {
        const char *class_name = JS_ToCString(ecmascript->auxiliary, dv);
        set_error(ecmascript, "variable '%s' cannot be stored: %s is %s %s object", name,
                  path ? path : "?", class_name && strchr("AEIOU", class_name[0]) ? "an" : "a",
                  class_name ? class_name : "unsupported");
        if (class_name) JS_FreeCString(ecmascript->auxiliary, class_name);
    }
    if (path) JS_FreeCString(ecmascript->auxiliary, path);
    JS_FreeValue(ecmascript->auxiliary, pv);
    JS_FreeValue(ecmascript->auxiliary, dv);
    JS_FreeValue(ecmascript->auxiliary, hit);
    clear_exception(ecmascript->auxiliary);
    return 1;
}

/* ecmascript->error for a state that failed to write as a whole: the first [name, value]
 * entry of the arrays (or, for an object, property) that cannot be stored */
static void explain_entries(ta_datamodel_ecmascript *ecmascript, JSContext *context,
                            const ecmascript_chart *chart, JSValueConst arr, uint32_t vi) {
    int64_t n = 0;
    if (ecmascript->error[0] || JS_GetLength(context, arr, &n) < 0) {
        clear_exception(context);
        return;
    }
    for (uint32_t i = 0; i < (uint32_t)n && !ecmascript->error[0]; i++) {
        JSValue e = JS_GetPropertyUint32(context, arr, i), nv = JS_GetPropertyUint32(context, e, 0),
                v = JS_GetPropertyUint32(context, e, vi);
        const char *name = JS_ToCString(context, nv);
        if (name) {
            explain_var(ecmascript, context, chart, name, v);
            JS_FreeCString(context, name);
        }
        JS_FreeValue(context, v);
        JS_FreeValue(context, nv);
        JS_FreeValue(context, e);
    }
    clear_exception(context);
}

/* Room for `length` bytes of output (datamodel.h: the view a call gives);
 * NULL if malloc refused. */
static unsigned char *output_room(ta_datamodel_ecmascript *ecmascript, size_t length) {
    if (length <= ecmascript->output_capacity) return ecmascript->output;
    size_t grown = ecmascript->output_capacity ? ecmascript->output_capacity : 256;
    while (grown < length)
        grown *= 2;
    unsigned char *room = (unsigned char *)malloc(grown);
    if (!room) return NULL;
    free(ecmascript->output);
    ecmascript->output = room;
    ecmascript->output_capacity = grown;
    return room;
}

/* `bytes` as the datamodel's output, in `out`. */
static ta_status output_keep(ta_datamodel_ecmascript *ecmascript, ta_bytes bytes, ta_bytes *out) {
    unsigned char *room = output_room(ecmascript, bytes.length);
    if (!room) return TA_ERROR_NO_MEMORY;
    if (bytes.length) memcpy(room, bytes.pointer, bytes.length);
    *out = (ta_bytes){room, bytes.length};
    return TA_OK;
}

/* The session's state (above) as an object in its context. */
static ta_status session_state(ecmascript_instance *instance, int with_system, JSValue *out) {
    JSContext *context = instance->context;
    JSValue state = JS_NewObject(context), g = JS_NewArray(context), l = JS_NewArray(context);
    ta_status status = TA_OK;
    JSPropertyEnum *props;
    uint32_t n, k = 0;
    if (JS_GetOwnPropertyNames(context, &props, &n, instance->global, JS_GPN_STRING_MASK) < 0) {
        status = TA_ERROR_NO_MEMORY;
        n = 0;
        props = NULL;
    }
    for (uint32_t i = 0; i < n; i++) {
        const char *name = JS_AtomToCString(context, props[i].atom);
        int system = name && is_sysvar(name);
        if (name) JS_FreeCString(context, name);
        JSPropertyDescriptor d;
        if (system || JS_GetOwnProperty(context, &d, instance->global, props[i].atom) != 1)
            continue;
        JSValue value = d.flags & JS_PROP_GETSET ? JS_DupValue(context, d.getter)
                                                 : JS_DupValue(context, d.value);
        JSValue t[3] = {JS_AtomToString(context, props[i].atom), value,
                        JS_NewInt32(context, d.flags & JS_PROP_C_W_E)};
        free_descriptor(context, &d);
        JS_SetPropertyUint32(context, g, k++, tuple(context, 3, t));
    }
    if (props) JS_FreePropertyEnum(context, props, n);
    k = 0;
    if (status == TA_OK &&
        JS_GetOwnPropertyNames(context, &props, &n, instance->global_var, JS_GPN_STRING_MASK) == 0) {
        for (uint32_t i = 0; i < n; i++) {
            JSPropertyDescriptor d;
            if (JS_GetOwnProperty(context, &d, instance->global_var, props[i].atom) != 1) continue;
            int uninitialized = JS_IsUninitialized(d.value);
            int kind = uninitialized ? 0 : d.flags & JS_PROP_WRITABLE ? 1 : 2;
            JSValue t[3] = {JS_AtomToString(context, props[i].atom), JS_NewInt32(context, kind),
                            uninitialized ? JS_UNDEFINED : JS_DupValue(context, d.value)};
            free_descriptor(context, &d);
            JS_SetPropertyUint32(context, l, k++, tuple(context, 3, t));
        }
        JS_FreePropertyEnum(context, props, n);
    } else if (status == TA_OK) {
        status = TA_ERROR_NO_MEMORY;
    }
    clear_exception(context);
    JS_SetPropertyStr(context, state, "g", g);
    JS_SetPropertyStr(context, state, "l", l);
    JS_SetPropertyStr(context, state, "i", JS_DupValue(context, instance->init));
    if (with_system) {
        static const char *const names[] = {"_sessionid", "_name", "_ioprocessors"};
        JSValue s = JS_NewObject(context);
        for (uint32_t i = 0; i < 3; i++)
            JS_SetPropertyStr(context, s, names[i],
                              JS_GetPropertyStr(context, instance->global, names[i]));
        JS_SetPropertyStr(context, state, "s", s);
    }
    if (status != TA_OK) {
        JS_FreeValue(context, state);
        return status;
    }
    *out = state;
    return TA_OK;
}

/* [3, chart hash, state] in the session's context. */
static ta_status session_value(ecmascript_instance *instance, int with_system, JSValue *out) {
    JSContext *context = instance->context;
    JSValue state;
    ta_status status = session_state(instance, with_system, &state);
    if (status != TA_OK) return status;
    char hex[24];
    hex_hash(instance->chart_context->hash, hex);
    JSValue t[3] = {JS_NewInt32(context, SESSION_FORMAT), JS_NewString(context, hex), state};
    *out = tuple(context, 3, t);
    return TA_OK;
}

/* ecmascript->error after a session's state failed to write */
static void explain_session(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                            JSValueConst state) {
    JSContext *context = instance->context;
    JSValue gv = JS_GetPropertyStr(context, state, "g"), lv = JS_GetPropertyStr(context, state, "l");
    explain_entries(ecmascript, context, instance->chart_context, gv, 1);
    explain_entries(ecmascript, context, instance->chart_context, lv, 2);
    JS_FreeValue(context, lv);
    JS_FreeValue(context, gv);
}

/* The session's state written out: a blob in its context's terms, or
 * TA_ERROR_UNSUPPORTED with ecmascript->error saying why. *bytes is
 * js_free'd by the caller. */
static ta_status session_write(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                               int with_system, ta_bytes *bytes) {
    JSContext *context = instance->context;
    JSValue o;
    ta_status status = session_value(instance, with_system, &o);
    if (status != TA_OK) return status;
    size_t sz = 0;
    uint8_t *written = write_obj(ecmascript, context, o, &sz);
    if (!written) {
        clear_exception(context);
        JSValue state = JS_GetPropertyUint32(context, o, 2);
        explain_session(ecmascript, instance, state);
        JS_FreeValue(context, state);
        if (!ecmascript->error[0])
            set_error(ecmascript, "the session's variables cannot be stored together");
        status = TA_ERROR_UNSUPPORTED;
    }
    JS_FreeValue(context, o);
    *bytes = (ta_bytes){written, sz};
    return status;
}

static ta_status ecmascript_serialize(const ta_datamodel_call *call, ta_bytes *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)call->datamodel;
    ecmascript_instance *instance = I(ecmascript, call->instance);
    *out = (ta_bytes){0, 0};
    ecmascript->error[0] = 0;
    if (!instance || !instance->live) return TA_ERROR_INVALID;
    ta_bytes bytes;
    ta_status status = session_write(ecmascript, instance, 0, &bytes);
    if (status != TA_OK) return status;
    status = output_keep(ecmascript, bytes, out);
    js_free(instance->context, (void *)bytes.pointer);
    return status;
}

/* Whether the session's chart declares `name`: a <data> id, or a name its
 * chart-level scripts made on the chart's object or in its record. */
static int chart_declares(ecmascript_instance *instance, JSAtom name) {
    JSContext *context = instance->context;
    const char *text = JS_AtomToCString(context, name);
    int declared = text && is_data_id(instance->chart_context, text);
    if (text) JS_FreeCString(context, text);
    if (!declared) declared = JS_GetOwnProperty(context, NULL, instance->code->global, name) == 1;
    if (!declared)
        declared = JS_GetOwnProperty(context, NULL, instance->code->global_var, name) == 1;
    clear_exception(context);
    return declared;
}

/* A session's state read back into it. `migrating`: the state is another
 * chart's, so its names are all variables (writable) and a binding the new
 * chart does not declare lexically is a property of the global. */
static ta_status apply_state(ecmascript_instance *instance, JSValueConst state, int migrating,
                             int system) {
    JSContext *context = instance->context;
    JSValue gv = JS_GetPropertyStr(context, state, "g"), lv = JS_GetPropertyStr(context, state, "l");
    ta_status status = JS_IsArray(gv) && JS_IsArray(lv) ? TA_OK : TA_ERROR_INVALID;
    int64_t n = 0;
    if (status == TA_OK) JS_GetLength(context, gv, &n);
    JSAtom event = JS_NewAtom(context, "_event");
    for (uint32_t i = 0; i < (uint32_t)n && status == TA_OK; i++) {
        JSValue e = JS_GetPropertyUint32(context, gv, i), nv = JS_GetPropertyUint32(context, e, 0);
        JSAtom a = JS_IsString(nv) ? JS_ValueToAtom(context, nv) : JS_ATOM_NULL;
        int flags = (int)u32_at(context, e, 2) & JS_PROP_C_W_E;
        if (a == event)
            flags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE; /* read-only */
        else if (migrating)
            flags = JS_PROP_C_W_E;
        if (a == JS_ATOM_NULL ||
            JS_DefinePropertyValue(context, instance->global, a,
                                   JS_GetPropertyUint32(context, e, 1), flags) < 0)
            status = TA_ERROR_INVALID;
        JS_FreeAtom(context, a);
        JS_FreeValue(context, nv);
        JS_FreeValue(context, e);
    }
    JS_FreeAtom(context, event);
    n = 0;
    if (status == TA_OK) JS_GetLength(context, lv, &n);
    for (uint32_t i = 0; i < (uint32_t)n && status == TA_OK; i++) {
        JSValue e = JS_GetPropertyUint32(context, lv, i), nv = JS_GetPropertyUint32(context, e, 0);
        JSAtom a = JS_IsString(nv) ? JS_ValueToAtom(context, nv) : JS_ATOM_NULL;
        uint32_t kind = u32_at(context, e, 1);
        JSValue value = kind ? JS_GetPropertyUint32(context, e, 2) : JS_UNINITIALIZED;
        int lexical = !migrating ||
                      JS_GetOwnProperty(context, NULL, instance->code->global_var, a) == 1;
        int defined;
        if (a == JS_ATOM_NULL || kind > 2)
            defined = (JS_FreeValue(context, value), -1);
        else if (lexical)
            defined = JS_DefinePropertyValue(
                context, instance->global_var, a, value,
                JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE | (kind == 1 ? JS_PROP_WRITABLE : 0));
        else if (kind)
            defined = JS_DefinePropertyValue(context, instance->global, a, value, JS_PROP_C_W_E);
        else
            defined = 0; /* never initialized, and not the new chart's */
        if (defined < 0) status = TA_ERROR_INVALID;
        JS_FreeAtom(context, a);
        JS_FreeValue(context, nv);
        JS_FreeValue(context, e);
    }
    JSValue s = JS_GetPropertyStr(context, state, "s");
    if (status == TA_OK && system && JS_IsObject(s)) {
        static const char *const names[] = {"_sessionid", "_name", "_ioprocessors"};
        for (uint32_t k = 0; k < 3; k++)
            def_ro(context, instance->global, names[k], JS_GetPropertyStr(context, s, names[k]));
    }
    JS_FreeValue(context, s);
    JSValue init = JS_GetPropertyStr(context, state, "i");
    JS_FreeValue(context, instance->init);
    instance->init = init;
    clear_exception(context);
    JS_FreeValue(context, gv);
    JS_FreeValue(context, lv);
    return status;
}

/* A session value, [3, chart hash, state], read back into the session. */
static ta_status apply_value(ecmascript_instance *instance, JSValueConst o, int system) {
    JSContext *context = instance->context;
    if (!JS_IsArray(o) || u32_at(context, o, 0) != SESSION_FORMAT) return TA_ERROR_INVALID;
    JSValue hv = JS_GetPropertyUint32(context, o, 1), state = JS_GetPropertyUint32(context, o, 2);
    const char *hex = JS_ToCString(context, hv);
    char mine[24];
    hex_hash(instance->chart_context->hash, mine);
    ta_status status = TA_ERROR_INVALID;
    if (hex && JS_IsObject(state))
        status = apply_state(instance, state, strcmp(hex, mine) != 0, system);
    if (hex) JS_FreeCString(context, hex);
    JS_FreeValue(context, hv);
    JS_FreeValue(context, state);
    clear_exception(context);
    return status;
}

/* A session's blob, read in its own context and applied. */
static ta_status apply_blob(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                            ta_bytes blob, int system) {
    JS_UpdateStackTop(ecmascript->runtime);
    JSValue o = JS_ReadObject(instance->context, blob.pointer, blob.length, JS_READ_OBJ_REFERENCE);
    ta_status status = JS_IsException(o) ? TA_ERROR_INVALID : apply_value(instance, o, system);
    clear_exception(instance->context);
    JS_FreeValue(instance->context, o);
    return status;
}

static ta_status ecmascript_deserialize(void *datamodel, const ta_datamodel_start *start,
                                        uint64_t *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ta_datamodel_start fresh = {start->chart_context, start->system_variables, 0, {0, 0}};
    ta_status status = ecmascript_create(datamodel, &fresh, out);
    if (status != TA_OK) return status;
    status = apply_blob(ecmascript, I(ecmascript, *out), start->state, 0);
    if (status != TA_OK) ecmascript_destroy(&(ta_datamodel_call){datamodel, *out, 0});
    return status;
}

/* Payloads in export blobs: the value itself, so another datamodel host
 * (another process, after a restart) can adopt the blob. */
static ta_status ecmascript_payload_serialize(void *datamodel, ta_payload payload, ta_bytes *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    *out = (ta_bytes){0, 0};
    if (!payload || payload > ecmascript->payload_count || !ecmascript->payload_refs[payload - 1])
        return TA_ERROR_INVALID;
    JSContext *context = shared_realm(ecmascript);
    if (!context) return TA_ERROR_NO_MEMORY;
    size_t sz = 0;
    uint8_t *bytes = write_obj(ecmascript, context, ecmascript->payloads[payload - 1], &sz);
    if (!bytes) {
        clear_exception(context);
        return TA_ERROR_UNSUPPORTED;
    }
    ta_status status = output_keep(ecmascript, (ta_bytes){bytes, sz}, out);
    js_free(context, bytes);
    return status;
}

static ta_status ecmascript_payload_deserialize(void *datamodel, ta_bytes blob, ta_payload *out) {
    const void *buffer = blob.pointer;
    size_t length = blob.length;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    *out = 0;
    JSContext *context = shared_realm(ecmascript);
    if (!context) return TA_ERROR_NO_MEMORY;
    JS_UpdateStackTop(ecmascript->runtime);
    JSValue v = JS_ReadObject(context, (const uint8_t *)buffer, length, JS_READ_OBJ_REFERENCE);
    if (JS_IsException(v)) {
        clear_exception(context);
        return TA_ERROR_INVALID;
    }
    *out = payload_new(ecmascript, v);
    if (*out) return TA_OK;
    JS_FreeValue(context, v);
    return TA_ERROR_NO_MEMORY;
}

/* Live migration: the restored variables are the previous bindings (returned
 * as one object, the data of error.platform.upgrade); variables the new
 * chart does not declare are removed from the session. */
static ta_status ecmascript_migrate_(void *datamodel, uint64_t handle,
                                     ta_datamodel_environment *environment, ta_payload *bindings) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    ENTER(ecmascript, handle, environment);
    instance->environment = NULL;
    *bindings = 0;
    JSContext *context = instance->context;
    JSValue o = JS_NewObject(context);
    JSValue holders[2] = {instance->global_var, instance->global};
    for (uint32_t h = 0; h < 2; h++) {
        JSPropertyEnum *props;
        uint32_t n;
        if (JS_GetOwnPropertyNames(context, &props, &n, holders[h], JS_GPN_STRING_MASK) < 0) {
            clear_exception(context);
            JS_FreeValue(context, o);
            return TA_ERROR_EXECUTION;
        }
        for (uint32_t i = 0; i < n; i++) {
            JSAtom a = props[i].atom;
            const char *name = JS_AtomToCString(context, a);
            if (!name) continue;
            int mine = !is_sysvar(name) && strcmp(name, "_event") != 0;
            JS_FreeCString(context, name);
            if (!mine) continue;
            JSPropertyDescriptor d;
            if (JS_GetOwnProperty(context, &d, holders[h], a) != 1) continue;
            /* functions are code, not bindings, and a payload holding one
             * could not be stored */
            if (!(d.flags & JS_PROP_GETSET) && !JS_IsUninitialized(d.value) &&
                !JS_IsFunction(context, d.value))
                JS_DefinePropertyValue(context, o, a, JS_DupValue(context, d.value), JS_PROP_C_W_E);
            free_descriptor(context, &d);
            if (!chart_declares(instance, a)) JS_DeleteProperty(context, holders[h], a, 0);
        }
        JS_FreePropertyEnum(context, props, n);
    }
    clear_exception(context);
    *bindings = payload_new(ecmascript, o);
    if (*bindings) return TA_OK;
    JS_FreeValue(context, o);
    return TA_ERROR_NO_MEMORY;
}

/* ---- neutral values (docs/protocol.md, "Values") ----------------------------------------
 * CBOR, written from a value's tokens and read back from them. A value is
 * what JSON.stringify keeps (undefined, functions and symbols are dropped from
 * objects and are null in arrays and at the top; toJSON is called), with
 * numbers, bytes and BigInts exact: an integer within ±(2^53-1) is a CBOR
 * integer, any other number (-0, NaN, ±Infinity, fractions, larger
 * integers) a float; a BigInt within -2^64 … 2^64-1 an integer; an
 * ArrayBuffer, a typed array or a DataView its bytes. Keys starting with "$"
 * are not special. ECMAScript has no reference type: a reference (tag 32)
 * arrives as its address, a string. Read back, an integer within ±(2^53-1)
 * is a number and any other a BigInt; bytes are a Uint8Array. */

/* A value being written: the streaming writer (cbor.h) into the
 * datamodel's output, and the first failure of the JavaScript side. */
typedef struct wire_builder {
    ta_cbor_writer writer;
    ta_status status;
} wire_builder;

static void wire_fail(wire_builder *b, ta_status status) {
    if (b->status == TA_OK) b->status = status;
}

static int wire_failed(const wire_builder *b) {
    return b->status != TA_OK || b->writer.status != TA_OK;
}

/* The writer grows the datamodel's output through the C library's heap. */
static void *wire_alloc(void *context, size_t size, size_t align) {
    (void)context;
    (void)align; /* malloc's alignment is enough for bytes */
    return malloc(size);
}

static void wire_free(void *context, void *pointer, size_t size) {
    (void)context;
    (void)size;
    free(pointer);
}

static const ta_allocator WIRE_ALLOCATOR = {NULL, wire_alloc, wire_free};

/* A BigInt as a CBOR integer, if it is one (-2^64 … 2^64-1). */
static void wire_bigint(wire_builder *b, JSContext *context, JSValueConst v) {
    size_t length = 0;
    const char *text = JS_ToCStringLen(context, &length, v); /* decimal */
    if (!text) {
        clear_exception(context);
        wire_fail(b, TA_ERROR_NO_MEMORY);
        return;
    }
    int negative = text[0] == '-';
    const char *digits = text + negative;
    size_t count = length - (size_t)negative;
    uint64_t magnitude = 0;
    int fits = 1;
    for (size_t k = 0; k < count && fits; k++) {
        uint64_t digit = (uint64_t)(digits[k] - '0');
        if (magnitude > (UINT64_MAX - digit) / 10) fits = 0;
        else magnitude = magnitude * 10 + digit;
    }
    int lowest = negative && count == 20 && !memcmp(digits, "18446744073709551616", 20);
    JS_FreeCString(context, text);
    if (lowest) ta_cbor_write_negative(&b->writer, UINT64_MAX);
    else if (!fits) wire_fail(b, TA_ERROR_INVALID); /* not a neutral value */
    else if (!negative) ta_cbor_write_uint(&b->writer, magnitude);
    else ta_cbor_write_negative(&b->writer, magnitude - 1);
}

static void wire_number(wire_builder *b, double d) {
    uint64_t bits;
    memcpy(&bits, &d, sizeof bits);
    const double safe = 9007199254740991.0; /* 2^53 - 1 */
    if (d >= -safe && d <= safe && d == (double)(int64_t)d && bits != UINT64_C(1) << 63)
        ta_cbor_write_int(&b->writer, (int64_t)d);
    else
        ta_cbor_write_float(&b->writer, d);
}

/* Bytes of an ArrayBuffer: `length` of them from `offset`. */
typedef struct wire_range {
    size_t offset, length;
} wire_range;

static void wire_buffer_bytes(wire_builder *b, JSContext *context, JSValueConst buffer,
                              wire_range range) {
    size_t size = 0, offset = range.offset, length = range.length;
    uint8_t *bytes = JS_GetArrayBuffer(context, &size, buffer);
    if (!bytes || offset > size || length > size - offset) { /* detached */
        clear_exception(context);
        wire_fail(b, TA_ERROR_INVALID);
        return;
    }
    ta_cbor_write_bytes(&b->writer, (ta_bytes){bytes + offset, length});
}

/* v with its toJSON applied, as JSON.stringify applies it (again on what it
 * returns); a new reference, or JS_EXCEPTION with b's status set. Each call
 * counts as a level of nesting. */
static JSValue wire_resolve(wire_builder *b, JSContext *context, JSValueConst v, uint32_t *depth) {
    JSValue current = JS_DupValue(context, v);
    for (;;) {
        if (*depth > TA_CBOR_DEPTH_MAX) { /* a cycle, or too deep for a neutral value */
            JS_FreeValue(context, current);
            wire_fail(b, TA_ERROR_INVALID);
            return JS_EXCEPTION;
        }
        if (!JS_IsObject(current) || JS_IsFunction(context, current) || JS_IsArrayBuffer(current) ||
            JS_GetTypedArrayType(current) >= 0 || JS_IsDataView(current))
            return current;
        JSValue to_json = JS_GetPropertyStr(context, current, "toJSON");
        if (JS_IsException(to_json)) {
            clear_exception(context);
            JS_FreeValue(context, current);
            wire_fail(b, TA_ERROR_INVALID);
            return JS_EXCEPTION;
        }
        if (!JS_IsFunction(context, to_json)) {
            JS_FreeValue(context, to_json);
            return current;
        }
        JSValue r = JS_Call(context, to_json, current, 0, NULL);
        JS_FreeValue(context, to_json);
        JS_FreeValue(context, current);
        if (JS_IsException(r)) {
            clear_exception(context);
            wire_fail(b, TA_ERROR_INVALID);
            return JS_EXCEPTION;
        }
        current = r;
        (*depth)++;
    }
}

/* What JSON.stringify leaves out: undefined, a function, a symbol. */
static int wire_dropped(JSContext *context, JSValueConst v) {
    return JS_IsUndefined(v) || JS_IsSymbol(v) || JS_IsFunction(context, v);
}

static int wire_write(wire_builder *b, JSContext *context, JSValueConst v, uint32_t depth);
static void wire_value(wire_builder *b, JSContext *context, JSValueConst v, uint32_t depth);

/* An object's own enumerable members, a key only for a value that is kept:
 * the map's count is fixed when it closes. */
static void wire_members(wire_builder *b, JSContext *context, JSValueConst v, uint32_t depth) {
    JSPropertyEnum *properties;
    uint32_t count;
    if (JS_GetOwnPropertyNames(context, &properties, &count, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) <
        0) {
        clear_exception(context);
        wire_fail(b, TA_ERROR_INVALID);
        return;
    }
    ta_cbor_write_map(&b->writer, TA_CBOR_COUNT_LATER);
    for (uint32_t i = 0; i < count && !wire_failed(b); i++) {
        JSValue item = JS_GetProperty(context, v, properties[i].atom);
        if (JS_IsException(item)) {
            clear_exception(context);
            wire_fail(b, TA_ERROR_INVALID);
            break;
        }
        uint32_t item_depth = depth + 1;
        JSValue value = wire_resolve(b, context, item, &item_depth);
        JS_FreeValue(context, item);
        if (JS_IsException(value)) break;
        if (!wire_dropped(context, value)) { /* dropped: so is its key */
            size_t length = 0;
            const char *key = JS_AtomToCStringLen(context, &length, properties[i].atom);
            if (!key) {
                wire_fail(b, TA_ERROR_NO_MEMORY);
            } else {
                ta_cbor_write_text(&b->writer, (ta_string_view){key, (uint32_t)length});
                JS_FreeCString(context, key);
                wire_value(b, context, value, item_depth); /* resolved already */
            }
        }
        JS_FreeValue(context, value);
    }
    JS_FreePropertyEnum(context, properties, count);
    ta_cbor_write_end(&b->writer);
}

/* Write v; 1 when written, 0 when it is dropped (undefined, a function, a
 * symbol), -1 on failure (b's status). */
static int wire_write(wire_builder *b, JSContext *context, JSValueConst given, uint32_t depth) {
    if (wire_failed(b)) return -1;
    JSValue v = wire_resolve(b, context, given, &depth);
    if (JS_IsException(v)) return -1;
    int dropped = wire_dropped(context, v);
    if (!dropped) wire_value(b, context, v, depth);
    JS_FreeValue(context, v);
    return dropped ? 0 : wire_failed(b) ? -1 : 1;
}

/* Write v, whose toJSON was applied (wire_resolve) and which is kept. */
static void wire_value(wire_builder *b, JSContext *context, JSValueConst v, uint32_t depth) {
    if (JS_IsNull(v)) {
        ta_cbor_write_simple(&b->writer, TA_CBOR_NULL);
    } else if (JS_IsBool(v)) {
        ta_cbor_write_simple(&b->writer, JS_ToBool(context, v) ? TA_CBOR_TRUE : TA_CBOR_FALSE);
    } else if (JS_IsNumber(v)) {
        double d = 0;
        JS_ToFloat64(context, &d, v);
        wire_number(b, d);
    } else if (JS_IsBigInt(v)) {
        wire_bigint(b, context, v);
    } else if (JS_IsString(v)) {
        size_t length = 0;
        const char *text = JS_ToCStringLen(context, &length, v);
        if (!text) {
            clear_exception(context);
            wire_fail(b, TA_ERROR_NO_MEMORY);
        } else if (length > UINT32_MAX) {
            JS_FreeCString(context, text);
            wire_fail(b, TA_ERROR_INVALID);
        } else {
            ta_cbor_write_text(&b->writer, (ta_string_view){text, (uint32_t)length});
            JS_FreeCString(context, text);
        }
    } else if (JS_IsArrayBuffer(v)) {
        size_t size = 0;
        JS_GetArrayBuffer(context, &size, v);
        wire_buffer_bytes(b, context, v, (wire_range){0, size});
    } else if (JS_GetTypedArrayType(v) >= 0) {
        size_t offset = 0, length = 0, element = 0;
        JSValue buffer = JS_GetTypedArrayBuffer(context, v, &offset, &length, &element);
        if (JS_IsException(buffer)) {
            clear_exception(context);
            wire_fail(b, TA_ERROR_INVALID);
        } else {
            wire_buffer_bytes(b, context, buffer, (wire_range){offset, length});
            JS_FreeValue(context, buffer);
        }
    } else if (JS_IsDataView(v)) {
        JSValue buffer = JS_GetPropertyStr(context, v, "buffer");
        JSValue offset = JS_GetPropertyStr(context, v, "byteOffset");
        JSValue length = JS_GetPropertyStr(context, v, "byteLength");
        int64_t o = 0, l = 0;
        JS_ToInt64(context, &o, offset);
        JS_ToInt64(context, &l, length);
        wire_buffer_bytes(b, context, buffer, (wire_range){(size_t)o, (size_t)l});
        JS_FreeValue(context, buffer);
        JS_FreeValue(context, offset);
        JS_FreeValue(context, length);
    } else if (JS_IsArray(v)) {
        int64_t length = 0;
        if (JS_GetLength(context, v, &length) < 0 || length > UINT32_MAX) {
            clear_exception(context);
            wire_fail(b, TA_ERROR_INVALID);
        } else {
            ta_cbor_write_array(&b->writer, (uint32_t)length);
            for (int64_t i = 0; i < length && !wire_failed(b); i++) {
                JSValue item = JS_GetPropertyUint32(context, v, (uint32_t)i);
                if (JS_IsException(item)) {
                    clear_exception(context);
                    wire_fail(b, TA_ERROR_INVALID);
                    break;
                }
                if (!wire_write(b, context, item, depth + 1)) /* dropped: null in an array */
                    ta_cbor_write_simple(&b->writer, TA_CBOR_NULL);
                JS_FreeValue(context, item);
            }
        }
    } else {
        wire_members(b, context, v, depth);
    }
}

ta_status ta_datamodel_ecmascript_payload_to_cbor(ta_datamodel_ecmascript *ecmascript,
                                                  ta_payload payload, ta_bytes *out) {
    *out = (ta_bytes){0, 0};
    if (!payload || payload > ecmascript->payload_count || !ecmascript->payload_refs[payload - 1])
        return TA_ERROR_INVALID;
    ecmascript->operations = 0;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    JS_UpdateStackTop(ecmascript->runtime);
    wire_builder b;
    b.status = TA_OK;
    /* into the datamodel's output, kept until its next call (datamodel.h) */
    ta_cbor_writer_init(&b.writer, (ta_buffer){ecmascript->output, ecmascript->output_capacity, 0},
                        &WIRE_ALLOCATOR);
    if (!wire_write(&b, ecmascript->auxiliary, ecmascript->payloads[payload - 1], 0))
        ta_cbor_write_simple(&b.writer, TA_CBOR_NULL);
    if (b.writer.bytes != ecmascript->output) { /* it grew: the new block is the output now */
        free(ecmascript->output);
        ecmascript->output = b.writer.bytes;
        ecmascript->output_capacity = b.writer.capacity;
    }
    if (b.status != TA_OK) return b.status;
    return ta_cbor_writer_bytes(&b.writer, out);
}

/* The integer -1 - n, past what a number holds exactly: a BigInt. */
static JSValue wire_negative_bigint(JSContext *context, uint64_t n) {
    if (n <= (uint64_t)INT64_MAX) return JS_NewBigInt64(context, -1 - (int64_t)n);
    char text[24];
    int length = snprintf(text, sizeof text, "-%llu", (unsigned long long)n);
    for (int k = length - 1; k > 0; k--) { /* n + 1, in decimal */
        if (text[k] != '9') {
            text[k]++;
            break;
        }
        text[k] = '0';
        if (k == 1) { /* all nines: one digit more */
            memmove(text + 2, text + 1, (size_t)length);
            text[1] = '1';
        }
    }
    JSValue global = JS_GetGlobalObject(context);
    JSValue constructor = JS_GetPropertyStr(context, global, "BigInt");
    JSValue argument = JS_NewString(context, text);
    JSValue r = JS_Call(context, constructor, JS_UNDEFINED, 1, &argument);
    JS_FreeValue(context, argument);
    JS_FreeValue(context, constructor);
    JS_FreeValue(context, global);
    return r;
}

/* The value at tokens[*at], moving *at past it; JS_EXCEPTION when it is not
 * a neutral value. */
static JSValue wire_read(JSContext *context, const ta_cbor_document *document, uint32_t *at) {
    const ta_cbor_token *token = &document->tokens[(*at)++];
    const uint64_t safe = UINT64_C(9007199254740991); /* 2^53 - 1 */
    switch (token->kind) {
    case TA_CBOR_UINT:
        return token->value <= safe ? JS_NewInt64(context, (int64_t)token->value)
                                    : JS_NewBigUint64(context, token->value);
    case TA_CBOR_NEGINT:
        return token->value < safe ? JS_NewInt64(context, -1 - (int64_t)token->value)
                                   : wire_negative_bigint(context, token->value);
    case TA_CBOR_BYTES: {
        ta_string_view bytes = ta_cbor_string(document, *at - 1);
        return JS_NewUint8ArrayCopy(context, (const uint8_t *)bytes.pointer, bytes.length);
    }
    case TA_CBOR_TEXT: {
        ta_string_view text = ta_cbor_string(document, *at - 1);
        return JS_NewStringLen(context, text.pointer, text.length);
    }
    case TA_CBOR_ARRAY: {
        JSValue array = JS_NewArray(context);
        for (uint32_t i = 0; i < token->count && !JS_IsException(array); i++) {
            JSValue item = wire_read(context, document, at);
            if (JS_IsException(item) ||
                JS_DefinePropertyValueUint32(context, array, i, item, JS_PROP_C_W_E) < 0) {
                JS_FreeValue(context, array);
                array = JS_EXCEPTION;
            }
        }
        return array;
    }
    case TA_CBOR_MAP: {
        JSValue object = JS_NewObject(context);
        for (uint32_t i = 0; i < token->count && !JS_IsException(object); i++) {
            if (document->tokens[*at].kind != TA_CBOR_TEXT) { /* keys are text */
                JS_FreeValue(context, object);
                return JS_EXCEPTION;
            }
            ta_string_view key = ta_cbor_string(document, (*at)++);
            JSValue item = wire_read(context, document, at);
            JSAtom atom = JS_IsException(item) ? JS_ATOM_NULL
                                               : JS_NewAtomLen(context, key.pointer, key.length);
            if (atom == JS_ATOM_NULL ||
                JS_DefinePropertyValue(context, object, atom, item, JS_PROP_C_W_E) < 0) {
                if (atom == JS_ATOM_NULL) JS_FreeValue(context, item);
                JS_FreeValue(context, object);
                object = JS_EXCEPTION;
            }
            if (atom != JS_ATOM_NULL) JS_FreeAtom(context, atom);
        }
        return object;
    }
    case TA_CBOR_TAG: /* an actor reference: its address */
        if (token->value != TA_CBOR_TAG_URI || document->tokens[*at].kind != TA_CBOR_TEXT)
            return JS_EXCEPTION;
        return wire_read(context, document, at);
    case TA_CBOR_SIMPLE:
        switch (token->value) {
        case TA_CBOR_FALSE: return JS_FALSE;
        case TA_CBOR_TRUE: return JS_TRUE;
        case TA_CBOR_NULL: return JS_NULL;
        case TA_CBOR_UNDEFINED: return JS_UNDEFINED;
        default: return JS_EXCEPTION;
        }
    case TA_CBOR_FLOAT: {
        double d;
        memcpy(&d, &token->value, sizeof d);
        return JS_NewFloat64(context, d);
    }
    default: return JS_EXCEPTION;
    }
}

ta_status ta_datamodel_ecmascript_payload_from_cbor(ta_datamodel_ecmascript *ecmascript,
                                                    ta_bytes cbor, ta_payload *out) {
    *out = 0;
    if (!engine_open(ecmascript)) return TA_ERROR_NO_MEMORY;
    ta_cbor_token small[64];
    ta_cbor_document document = {cbor, small, sizeof small / sizeof small[0], 0};
    ta_status status = ta_cbor_decode(&document);
    if (status == TA_ERROR_NO_MEMORY) {
        document.tokens = (ta_cbor_token *)malloc(document.count * sizeof(ta_cbor_token));
        if (!document.tokens) return TA_ERROR_NO_MEMORY;
        document.capacity = document.count;
        status = ta_cbor_decode(&document);
    }
    if (status != TA_OK) {
        if (document.tokens != small) free(document.tokens);
        return status == TA_ERROR_NO_MEMORY ? status : TA_ERROR_INVALID;
    }
    ecmascript->operations = 0;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    JS_UpdateStackTop(ecmascript->runtime);
    uint32_t at = 0;
    JSValue v = wire_read(ecmascript->auxiliary, &document, &at);
    if (document.tokens != small) free(document.tokens);
    if (JS_IsException(v)) {
        clear_exception(ecmascript->auxiliary);
        return TA_ERROR_INVALID;
    }
    *out = payload_new(ecmascript, v);
    if (*out) return TA_OK;
    JS_FreeValue(ecmascript->auxiliary, v);
    return TA_ERROR_NO_MEMORY;
}

static ta_status ecmascript_to_wire(void *datamodel, ta_payload payload, ta_bytes *out) {
    return ta_datamodel_ecmascript_payload_to_cbor((ta_datamodel_ecmascript *)datamodel, payload,
                                                   out);
}

static ta_status ecmascript_from_wire(void *datamodel, ta_bytes cbor, ta_payload *out) {
    return ta_datamodel_ecmascript_payload_from_cbor((ta_datamodel_ecmascript *)datamodel, cbor,
                                                     out);
}

/* An expression evaluated in a session, its global swapped in: an own
 * variable is read directly (a host storing <data> after every event: no
 * compiling), anything else is compiled and run. */
static JSValue eval_in_session(ta_datamodel_ecmascript *ecmascript, ecmascript_instance *instance,
                               ta_string_view expression) {
    if (is_identifier(expression)) {
        JSAtom a = JS_NewAtomLen(instance->context, expression.pointer, expression.length);
        if (a != JS_ATOM_NULL &&
            JS_GetOwnProperty(instance->context, NULL, instance->global, a) == 1) {
            JSValue v = JS_GetProperty(instance->context, instance->global, a);
            JS_FreeAtom(instance->context, a);
            return v;
        }
        JS_FreeAtom(instance->context, a);
        clear_exception(instance->context);
    }
    ecmascript_entry entry;
    session_enter(ecmascript, instance, &entry);
    JSValue v = eval_wrapped(instance->context, "(\n", expression, "\n)", JS_EVAL_TYPE_GLOBAL);
    session_leave(ecmascript, &entry);
    return v;
}

ta_payload ta_datamodel_ecmascript_payload_eval(ta_datamodel_ecmascript *ecmascript,
                                                uint64_t instance_handle,
                                                ta_string_view expression) {
    ecmascript_instance *instance = NULL;
    if (instance_handle) {
        instance = I(ecmascript, instance_handle);
        if (!instance || !instance->live) return 0;
    }
    if (!engine_open(ecmascript)) return 0;
    ecmascript->operations = 0;
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    JSContext *context = instance ? instance->context : ecmascript->auxiliary;
    JSValue v = instance ? eval_in_session(ecmascript, instance, expression)
                         : eval_wrapped(context, "(\n", expression, "\n)", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        clear_exception(context);
        return 0;
    }
    ta_payload payload = payload_new(ecmascript, v);
    if (!payload) JS_FreeValue(context, v);
    return payload;
}

/* Vtable entries that evaluate JavaScript run with ecmascript->environment
 * set, so the interrupt handler charges their work to the actor's fuel, and
 * with the session's global swapped in. */
#define WITH_ENVIRONMENT(call)                                                                     \
    ta_datamodel_ecmascript *es_ = (ta_datamodel_ecmascript *)datamodel;                           \
    ta_datamodel_environment *prev_ = es_->environment;                                            \
    es_->environment = environment;                                                                \
    ecmascript_entry entry_;                                                                       \
    int entered_ = session_open(es_, handle, &entry_);                                             \
    ta_status st_ = call;                                                                          \
    if (entered_) session_leave(es_, &entry_);                                                     \
    es_->environment = prev_;                                                                      \
    return st_
static ta_status ecmascript_init_data(const ta_datamodel_call *call, uint32_t declaration) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_init_data_(datamodel, handle, environment, declaration));
}
static ta_status ecmascript_bind_event(const ta_datamodel_call *call, const ta_event_view *view) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_bind_event_(datamodel, handle, environment, view));
}
static ta_status ecmascript_condition(const ta_datamodel_call *call, ta_expression expression,
                                      int *out) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_condition_(datamodel, handle, environment, expression, out));
}
static ta_status ecmascript_string(const ta_datamodel_call *call, ta_expression expression,
                                   ta_string_view *out) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_string_(datamodel, handle, environment, expression, out));
}
static ta_status ecmascript_assign(const ta_datamodel_call *call, ta_expression location,
                                   ta_expression value) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_assign_(datamodel, handle, environment, location, value));
}
static ta_status ecmascript_script(const ta_datamodel_call *call, ta_expression expression) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_script_(datamodel, handle, environment, expression));
}
static ta_status ecmascript_log(const ta_datamodel_call *call, ta_expression expression,
                                ta_string_view *out) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_log_(datamodel, handle, environment, expression, out));
}
static ta_status ecmascript_foreach_begin(const ta_datamodel_call *call, ta_expression arr,
                                          ta_datamodel_loop *loop) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    uint64_t *iter = &loop->iter;
    uint32_t *n = &loop->n;
    WITH_ENVIRONMENT(ecmascript_foreach_begin_(datamodel, handle, environment, arr, iter, n));
}
static ta_status ecmascript_capture(const ta_datamodel_call *call,
                                    const ta_datamodel_capture *capture, ta_payload *out) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_capture_(datamodel, handle, environment, capture, out));
}
static ta_status ecmascript_migrate(const ta_datamodel_call *call, ta_payload *bindings) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_environment *environment = call->environment;
    WITH_ENVIRONMENT(ecmascript_migrate_(datamodel, handle, environment, bindings));
}

static ta_status ecmascript_variable(const ta_datamodel_call *call, ta_string_view name,
                                     ta_payload *out) {
    void *datamodel = call->datamodel;
    uint64_t handle = call->instance;
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)datamodel;
    *out = ta_datamodel_ecmascript_payload_eval(ecmascript, handle, name);
    if (!*out) return TA_ERROR_INVALID;
    if (JS_IsUndefined(payload_get(ecmascript, *out))) { /* undefined: no payload (datamodel.h) */
        ecmascript_release(ecmascript, *out);
        *out = 0;
    }
    return TA_OK;
}

/* Why the last evaluation failed, once (datamodel.h). */
static ta_status ecmascript_failure(const ta_datamodel_call *call, ta_datamodel_failure *out) {
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)call->datamodel;
    out->reason = ecmascript->failure;
    out->message = (ta_string_view){ecmascript->failure_message, ecmascript->failure_length};
    ecmascript->failure = TA_DATAMODEL_FAILURE_NONE;
    return TA_OK;
}

static const ta_datamodel_vtable ecmascript_vtable = {sizeof(ta_datamodel_vtable),
                                                      0,
                                                      "ecmascript",
                                                      ecmascript_attach,
                                                      ecmascript_detach,
                                                      ecmascript_create,
                                                      ecmascript_destroy,
                                                      ecmascript_init_data,
                                                      ecmascript_bind_event,
                                                      NULL,
                                                      ecmascript_condition,
                                                      ecmascript_string,
                                                      ecmascript_assign,
                                                      ecmascript_assign_string,
                                                      ecmascript_script,
                                                      ecmascript_log,
                                                      ecmascript_foreach_begin,
                                                      ecmascript_foreach_item,
                                                      ecmascript_foreach_end,
                                                      ecmascript_capture,
                                                      ecmascript_retain,
                                                      ecmascript_release,
                                                      NULL,
                                                      ecmascript_serialize,
                                                      ecmascript_deserialize,
                                                      ecmascript_migrate,
                                                      ecmascript_to_wire,
                                                      ecmascript_from_wire,
                                                      ecmascript_payload_serialize,
                                                      ecmascript_payload_deserialize,
                                                      ecmascript_variable,
                                                      ecmascript_failure};

/* ---- counting allocator: O(1) heap size (JS_ComputeMemoryUsage walks every object) -- */

typedef struct ecmascript_header {
    size_t size;
    size_t pad; /* keeps the 16-byte alignment of malloc */
} ecmascript_header;

static void *ecmascript_alloc_malloc(void *opaque, size_t n) {
    ecmascript_header *header = (ecmascript_header *)malloc(sizeof *header + n);
    if (!header) return NULL;
    header->size = n;
    ((ta_datamodel_ecmascript *)opaque)->heap += n;
    ((ta_datamodel_ecmascript *)opaque)->blocks++;
    return header + 1;
}

static void *ecmascript_alloc_calloc(void *opaque, size_t count, size_t size) {
    if (size && count > ((size_t)-1 - sizeof(ecmascript_header)) / size) return NULL;
    void *p = ecmascript_alloc_malloc(opaque, count * size);
    if (p) memset(p, 0, count * size);
    return p;
}

static void ecmascript_alloc_free(void *opaque, void *ptr) {
    if (!ptr) return;
    ecmascript_header *header = (ecmascript_header *)ptr - 1;
    ((ta_datamodel_ecmascript *)opaque)->heap -= header->size;
    ((ta_datamodel_ecmascript *)opaque)->blocks--;
    free(header);
}

static void *ecmascript_alloc_realloc(void *opaque, void *ptr, size_t n) {
    if (!ptr) return ecmascript_alloc_malloc(opaque, n);
    if (!n) {
        ecmascript_alloc_free(opaque, ptr);
        return NULL;
    }
    ecmascript_header *header = (ecmascript_header *)ptr - 1;
    size_t old = header->size;
    ecmascript_header *nh = (ecmascript_header *)realloc(header, sizeof *nh + n);
    if (!nh) return NULL;
    nh->size = n;
    ((ta_datamodel_ecmascript *)opaque)->heap += n - old;
    return nh + 1;
}

static size_t ecmascript_alloc_usable(const void *ptr) {
    return ptr ? ((const ecmascript_header *)ptr - 1)->size : 0;
}

size_t ta_datamodel_ecmascript_heap_bytes(const ta_datamodel_ecmascript *ecmascript) {
    return ecmascript ? ecmascript->heap : 0;
}

size_t ta_datamodel_ecmascript_heap_blocks(const ta_datamodel_ecmascript *ecmascript) {
    return ecmascript ? ecmascript->blocks : 0;
}

/* ---- public API --------------------------------------------------------------------------- */

const ta_datamodel_vtable *ta_datamodel_ecmascript_vtable(void) {
    return &ecmascript_vtable;
}

/* The fields the caller's struct holds (by its size, the fields up to realm
 * in any), copied; then every default, here and nowhere else: a field 0
 * keeps the engine's behaviour or the documented default. */
static ta_datamodel_ecmascript_config config_normalize(const ta_datamodel_ecmascript_config *config) {
    ta_datamodel_ecmascript_config effective;
    memset(&effective, 0, sizeof effective);
    if (config) {
        size_t size = config->size;
        if (size < offsetof(ta_datamodel_ecmascript_config, realm)) /* before realm: always read */
            size = offsetof(ta_datamodel_ecmascript_config, realm);
        memcpy(&effective, config, size < sizeof effective ? size : sizeof effective);
    }
    effective.size = (uint32_t)sizeof effective;
    if (!effective.max_ops) effective.max_ops = TA_DATAMODEL_ECMASCRIPT_MAX_OPS_DEFAULT;
    if (!effective.stack_limit) effective.stack_limit = JS_DEFAULT_STACK_SIZE;
    return effective;
}

/* The engine, made at the first chart attached (or the first payload a
 * host helper makes): a host that registers the datamodel and attaches
 * none of its charts has no QuickJS heap. 0 if out of memory. */
static int engine_open(ta_datamodel_ecmascript *ecmascript) {
    if (ecmascript->runtime) return 1;
    static const JSMallocFunctions mf = {ecmascript_alloc_calloc, ecmascript_alloc_malloc,
                                         ecmascript_alloc_free, ecmascript_alloc_realloc,
                                         ecmascript_alloc_usable};
    JSRuntime *runtime = JS_NewRuntime2(&mf, ecmascript);
    if (!runtime) return 0;
    ecmascript->runtime = runtime;
    ta_datamodel_ecmascript_set_memory_limit(ecmascript, ecmascript->memory_limit);
    JS_SetMaxStackSize(runtime, ecmascript->stack_size);
    JS_SetInterruptHandler(runtime, interrupt, ecmascript);
    JS_SetRuntimeOpaque(runtime, ecmascript);
    JS_SetModuleLoaderFunc2(runtime, module_normalize, module_loader, NULL, ecmascript);
    ecmascript->auxiliary = JS_NewContext(runtime);
    if (!ecmascript->auxiliary || !clocks_install(ecmascript, ecmascript->auxiliary)) {
        if (ecmascript->auxiliary) JS_FreeContext(ecmascript->auxiliary);
        ecmascript->auxiliary = NULL;
        JS_FreeRuntime(runtime);
        ecmascript->runtime = NULL;
        return 0;
    }
    return 1;
}

ta_datamodel_ecmascript *ta_datamodel_ecmascript_new(const ta_datamodel_ecmascript_config *config) {
    ta_datamodel_ecmascript_config effective = config_normalize(config);
    ta_datamodel_ecmascript *ecmascript = (ta_datamodel_ecmascript *)calloc(1, sizeof *ecmascript);
    if (!ecmascript) return NULL;
    ecmascript->max_ops = effective.max_ops;
    ecmascript->memory_limit = effective.memory_limit;
    ecmascript->stack_size = effective.stack_limit;
    ecmascript->realm = effective.realm;
    ecmascript->abort_flag = effective.abort_flag;
    ecmascript->random_state = effective.random_seed ? random_state_of(effective.random_seed) : 0;
    ecmascript->time_source = effective.clock;
    ecmascript->explain = JS_UNDEFINED;
    ecmascript->payload_free = ecmascript->iteration_free = ecmascript->free_slot = NONE;
    return ecmascript;
}

void ta_datamodel_ecmascript_free(ta_datamodel_ecmascript *ecmascript) {
    if (!ecmascript) return;
    for (uint32_t i = 0; i < ecmascript->iteration_count; i++)
        if (ecmascript->iterations[i].items)
            ecmascript_foreach_end(&(ta_datamodel_call){ecmascript, 0, 0},
                                   &(ta_datamodel_loop){(uint64_t)i + 1, 0, 0, 0, 0});
    for (uint32_t i = 0; i < ecmascript->payload_count; i++)
        if (ecmascript->payload_refs[i])
            JS_FreeValueRT(ecmascript->runtime, ecmascript->payloads[i]);
    for (uint32_t i = 0; i < ecmascript->instance_count; i++)
        if (ecmascript->instances[i]) {
            instance_free(ecmascript, ecmascript->instances[i]);
            free(ecmascript->instances[i]);
        }
    for (uint32_t i = 0; i < ecmascript->chart_count; i++)
        chart_free(ecmascript, ecmascript->charts[i]);
    if (ecmascript->shared) JS_FreeContext(ecmascript->shared);
    if (ecmascript->runtime) {
        JS_FreeValue(ecmascript->auxiliary, ecmascript->explain);
        JS_FreeContext(ecmascript->auxiliary);
        JS_FreeRuntime(ecmascript->runtime);
    }
    free(ecmascript->instances);
    free(ecmascript->payloads);
    free(ecmascript->payload_refs);
    free(ecmascript->payload_next);
    free(ecmascript->iterations);
    free(ecmascript->charts);
    free(ecmascript->output);
    modules_forget(ecmascript, NULL, 0);
    free(ecmascript->modules);
    free(ecmascript);
}

ta_datamodel_binding ta_datamodel_ecmascript_binding(ta_datamodel_ecmascript *ecmascript) {
    ta_datamodel_binding binding = {&ecmascript_vtable, ecmascript};
    return binding;
}

void ta_datamodel_ecmascript_set_memory_limit(ta_datamodel_ecmascript *ecmascript, size_t bytes) {
    /* quickjs reads SIZE_MAX as no limit, as it does 0 */
    ecmascript->memory_limit = bytes;
    if (ecmascript->runtime)
        JS_SetMemoryLimit(ecmascript->runtime, bytes ? bytes : TA_DATAMODEL_ECMASCRIPT_MEMORY_LIMIT_DEFAULT);
}

void *ta_datamodel_ecmascript_js_runtime(ta_datamodel_ecmascript *ecmascript) {
    return ecmascript->runtime;
}

const char *ta_datamodel_ecmascript_last_error(const ta_datamodel_ecmascript *ecmascript) {
    return ecmascript ? ecmascript->error : "";
}

void ta_datamodel_ecmascript_stats_get(const ta_datamodel_ecmascript *ecmascript,
                                       ta_datamodel_ecmascript_stats *out) {
    ta_datamodel_ecmascript_stats z;
    memset(&z, 0, sizeof z);
    z.size = sizeof z;
    if (ecmascript) {
        z.instances = ecmascript->instance_live;
        z.instances_capacity = ecmascript->instance_capacity;
        z.payloads = ecmascript->payload_live;
        z.payloads_capacity = ecmascript->payload_capacity;
        z.iterations = ecmascript->iteration_live;
        z.iterations_capacity = ecmascript->iteration_capacity;
        z.charts = ecmascript->chart_count;
        z.idle_charts = ecmascript->idle_count;
        z.modules = ecmascript->module_count;
        z.heap_bytes = (uint64_t)ecmascript->heap;
        z.heap_blocks = (uint64_t)ecmascript->blocks;
        z.output_bytes = (uint64_t)ecmascript->output_capacity;
        z.table_bytes =
            (uint64_t)ecmascript->instance_capacity * sizeof(ecmascript_instance *) +
            (uint64_t)ecmascript->instance_count * sizeof(ecmascript_instance) +
            (uint64_t)ecmascript->payload_capacity * (sizeof(JSValue) + 2u * sizeof(uint32_t)) +
            (uint64_t)ecmascript->iteration_capacity * sizeof(ecmascript_iterator) +
            (uint64_t)ecmascript->chart_capacity * sizeof(ecmascript_chart *) +
            (uint64_t)ecmascript->chart_count * sizeof(ecmascript_chart) +
            (uint64_t)ecmascript->module_capacity * sizeof(ecmascript_module) +
            (uint64_t)ecmascript->output_capacity;
    }
    uint32_t n = out->size && out->size < sizeof z ? out->size : (uint32_t)sizeof z;
    memcpy(out, &z, n);
    out->size = n;
}

/* ---- snapshot / restore of the whole datamodel ------------------------------------------ */

/* { v: 3, i: [[handle, hash, chart, state, segment]], p: [[handle, refs, value]],
 *   t: [[handle, items]], r: random state }. A session's state is its state
 * object (above) in the shared realm; an isolated session's is an
 * ArrayBuffer: its own blob, written in its own context (its values belong
 * to its realm). */
ta_status ta_datamodel_ecmascript_snapshot(ta_datamodel_ecmascript *ecmascript, ta_buffer *out) {
    out->length = 0;
    ecmascript->error[0] = 0;
    if (!ecmascript->runtime) return TA_OK; /* never attached a chart: the empty state */
    JSContext *context = shared_realm(ecmascript);
    if (!context) return TA_ERROR_NO_MEMORY;
    JSValue o = JS_NewObject(context), instances = JS_NewArray(context),
            pays = JS_NewArray(context), iters = JS_NewArray(context);
    uint32_t k = 0;
    ta_status status = TA_OK;
    for (uint32_t i = 0; i < ecmascript->instance_count && status == TA_OK; i++) {
        ecmascript_instance *instance = ecmascript->instances[i];
        if (!instance || !instance->live) continue;
        JSValue state = JS_UNDEFINED;
        if (instance->code->owns_context) {
            ta_bytes bytes;
            status = session_write(ecmascript, instance, 1, &bytes);
            if (status != TA_OK) break;
            state = JS_NewArrayBufferCopy(context, bytes.pointer, bytes.length);
            js_free(instance->context, (void *)bytes.pointer);
        } else {
            status = session_state(instance, 1, &state);
            if (status != TA_OK) break;
        }
        char hex[24];
        hex_hash(instance->chart_context->hash, hex);
        JSValue t[5] = {JS_NewUint32(context, i + 1), JS_NewString(context, hex),
                        JS_NewUint32(context, instance->chart_context->chart), state,
                        JS_NewUint32(context, instance->chart_context->segment)};
        JS_SetPropertyUint32(context, instances, k++, tuple(context, 5, t));
    }
    k = 0;
    for (uint32_t i = 0; i < ecmascript->payload_count; i++) {
        if (!ecmascript->payload_refs[i]) continue;
        JSValue t[3] = {JS_NewUint32(context, i + 1),
                        JS_NewUint32(context, ecmascript->payload_refs[i]),
                        JS_DupValue(context, ecmascript->payloads[i])};
        JS_SetPropertyUint32(context, pays, k++, tuple(context, 3, t));
    }
    k = 0;
    for (uint32_t i = 0; i < ecmascript->iteration_count; i++) {
        ecmascript_iterator *iterator = &ecmascript->iterations[i];
        if (!iterator->items) continue;
        JSValue items = JS_NewArray(context);
        for (uint32_t j = 0; j < iterator->count; j++)
            JS_SetPropertyUint32(context, items, j, JS_DupValue(context, iterator->items[j]));
        JSValue t[2] = {JS_NewUint32(context, i + 1), items};
        JS_SetPropertyUint32(context, iters, k++, tuple(context, 2, t));
    }
    JS_SetPropertyStr(context, o, "v", JS_NewInt32(context, SNAPSHOT_FORMAT));
    JS_SetPropertyStr(context, o, "i", instances);
    JS_SetPropertyStr(context, o, "p", pays);
    JS_SetPropertyStr(context, o, "t", iters);
    if (ecmascript->random_state) /* the seeded generator goes on after a restore */
        JS_SetPropertyStr(context, o, "r", JS_NewBigUint64(context, ecmascript->random_state));
    if (status == TA_OK) {
        size_t sz = 0;
        uint8_t *bytes = write_obj(ecmascript, context, o, &sz); /* what is written can be read */
        if (!bytes) {
            clear_exception(context);
            for (uint32_t i = 0; i < ecmascript->instance_count && !ecmascript->error[0]; i++) {
                ecmascript_instance *instance = ecmascript->instances[i];
                JSValue state;
                if (!instance || !instance->live || instance->code->owns_context ||
                    session_state(instance, 0, &state) != TA_OK)
                    continue;
                explain_session(ecmascript, instance, state);
                JS_FreeValue(context, state);
            }
            if (!ecmascript->error[0])
                set_error(ecmascript, "the datamodel's payloads cannot be stored");
            status = TA_ERROR_UNSUPPORTED; /* e.g. functions in the data */
        } else {
            out->length = sz;
            if (sz <= out->capacity)
                memcpy(out->pointer, bytes, sz);
            else
                status = TA_ERROR_NO_MEMORY;
            js_free(context, bytes);
        }
    }
    JS_FreeValue(context, o);
    return status;
}

/* The attached chart `chart` of the image whose content hash is `hex`. It
 * compares the hash stored at attach: a chart nobody has attached may keep
 * the image of a segment the host has freed since, so it is never read
 * here, and sessions are restored only onto attached charts. */
/* The attachment a snapshot's session names: its image's hash, the chart,
 * and the segment (two segments may run the same image; a restore keeps the
 * segments' indices). */
typedef struct chart_name {
    const char *hex;
    uint32_t chart, segment;
} chart_name;

static ecmascript_chart *chart_by_hash(ta_datamodel_ecmascript *ecmascript, chart_name name) {
    const char *hex = name.hex;
    for (uint32_t c = 0; c < ecmascript->chart_count; c++) {
        ecmascript_chart *chart_state = ecmascript->charts[c];
        if (chart_state->chart != name.chart || chart_state->segment != name.segment || !chart_state->refs) continue;
        char h[24];
        snprintf(h, sizeof h, "%016llx", (unsigned long long)chart_state->hash);
        if (!strcmp(h, hex)) return chart_state;
    }
    return NULL;
}

ta_status ta_datamodel_ecmascript_restore(ta_datamodel_ecmascript *ecmascript, ta_bytes snapshot) {
    const void *buffer = snapshot.pointer;
    size_t length = snapshot.length;
    for (uint32_t i = 0; i < ecmascript->instance_count; i++)
        if (ecmascript->instances[i] && ecmascript->instances[i]->live) return TA_ERROR_STATE;
    for (uint32_t i = 0; i < ecmascript->payload_count; i++)
        if (ecmascript->payload_refs[i]) return TA_ERROR_STATE;
    if (length == 0) return TA_OK; /* the empty state: nothing was ever attached */
    JSContext *context = shared_realm(ecmascript);
    if (!context) return TA_ERROR_NO_MEMORY;
    JS_UpdateStackTop(ecmascript->runtime);
    JSValue o = JS_ReadObject(context, (const uint8_t *)buffer, length, JS_READ_OBJ_REFERENCE);
    if (JS_IsException(o) || !JS_IsObject(o)) {
        clear_exception(context);
        JS_FreeValue(context, o);
        return TA_ERROR_INVALID;
    }
    JSValue format = JS_GetPropertyStr(context, o, "v");
    int32_t version = 0;
    if (JS_ToInt32(context, &version, format) < 0) clear_exception(context);
    JS_FreeValue(context, format);
    if (version != SNAPSHOT_FORMAT) { /* another release's: refused, never misread */
        JS_FreeValue(context, o);
        return TA_ERROR_INVALID;
    }
    ta_status status = TA_OK;
    JSValue instances = JS_GetPropertyStr(context, o, "i"),
            pays = JS_GetPropertyStr(context, o, "p"), iters = JS_GetPropertyStr(context, o, "t");
    int64_t n = 0;
    /* sessions, at their handles (gaps become free slots) */
    JS_GetLength(context, instances, &n);
    for (uint32_t k = 0; k < (uint32_t)n && status == TA_OK; k++) {
        JSValue e = JS_GetPropertyUint32(context, instances, k),
                hv = JS_GetPropertyUint32(context, e, 1);
        uint32_t handle = u32_at(context, e, 0), chart = u32_at(context, e, 2),
                 segment = u32_at(context, e, 4);
        const char *hex = JS_ToCString(context, hv);
        ecmascript_chart *chart_state = hex ? chart_by_hash(ecmascript, (chart_name){hex, chart, segment}) : NULL;
        if (hex) JS_FreeCString(context, hex);
        JS_FreeValue(context, hv);
        if (!chart_state || !handle ||
            (handle <= ecmascript->instance_count && ecmascript->instances[handle - 1]->live)) {
            JS_FreeValue(context, e);
            status = TA_ERROR_INVALID;
            break;
        }
        while (ecmascript->instance_count < handle) { /* new slots: free tombstones */
            ecmascript_instance **list = (ecmascript_instance **)grow(
                ecmascript->instances, &ecmascript->instance_capacity,
                ecmascript->instance_count + 1, sizeof(ecmascript_instance *));
            ecmascript_instance *t = list ? (ecmascript_instance *)calloc(1, sizeof *t) : NULL;
            if (!t) {
                status = TA_ERROR_NO_MEMORY;
                break;
            }
            ecmascript->instances = list;
            ecmascript->instances[ecmascript->instance_count++] = t;
        }
        if (status != TA_OK) {
            JS_FreeValue(context, e);
            break;
        }
        ecmascript_instance *instance = ecmascript->instances[handle - 1];
        memset(instance, 0, sizeof *instance);
        chart_use(ecmascript, chart_state, 1);
        if (!instance_realm(ecmascript, instance, chart_state)) {
            chart_state->instance_count--;
            chart_unused(ecmascript, chart_state);
            memset(instance, 0, sizeof *instance);
            JS_FreeValue(context, e);
            status = TA_ERROR_NO_MEMORY;
            break;
        }
        instance->live = 1;
        JSValue state = JS_GetPropertyUint32(context, e, 3);
        size_t blen = 0;
        uint8_t *blob = JS_GetArrayBuffer(context, &blen, state);
        if (blob) { /* an isolated session's own blob, read in its own realm */
            status = apply_blob(ecmascript, instance, (ta_bytes){blob, blen}, 1);
        } else {
            clear_exception(context);
            status = JS_IsObject(state) ? apply_state(instance, state, 0, 1) : TA_ERROR_INVALID;
        }
        JS_FreeValue(context, state);
        JS_FreeValue(context, e);
    }
    ecmascript->free_slot = NONE; /* rebuild the free list from the tombstones */
    ecmascript->instance_live = 0;
    for (uint32_t i = ecmascript->instance_count; i-- > 0;)
        if (!ecmascript->instances[i]->live) {
            ecmascript->instances[i]->next_free = ecmascript->free_slot;
            ecmascript->free_slot = i;
        } else {
            ecmascript->instance_live++;
        }
    /* payloads, at their handles */
    JS_GetLength(context, pays, &n);
    for (uint32_t k = 0; k < (uint32_t)n && status == TA_OK; k++) {
        JSValue e = JS_GetPropertyUint32(context, pays, k);
        uint32_t handle = u32_at(context, e, 0), refs = u32_at(context, e, 1);
        while (status == TA_OK && ecmascript->payload_count < handle) {
            uint32_t c1 = ecmascript->payload_capacity, c2 = ecmascript->payload_capacity,
                     c3 = ecmascript->payload_capacity;
            JSValue *pv = (JSValue *)grow(ecmascript->payloads, &c1, ecmascript->payload_count + 1,
                                          sizeof(JSValue));
            if (pv) ecmascript->payloads = pv;
            uint32_t *pr = pv ? (uint32_t *)grow(ecmascript->payload_refs, &c2,
                                                 ecmascript->payload_count + 1, 4)
                              : NULL;
            if (pr) ecmascript->payload_refs = pr;
            uint32_t *pn = pr ? (uint32_t *)grow(ecmascript->payload_next, &c3,
                                                 ecmascript->payload_count + 1, 4)
                              : NULL;
            if (!pn) {
                status = TA_ERROR_NO_MEMORY;
                break;
            }
            ecmascript->payload_next = pn;
            ecmascript->payload_capacity = c1;
            ecmascript->payloads[ecmascript->payload_count] = JS_UNDEFINED;
            ecmascript->payload_refs[ecmascript->payload_count] = 0;
            ecmascript->payload_count++;
        }
        if (status == TA_OK && handle && refs) {
            ecmascript->payloads[handle - 1] = JS_GetPropertyUint32(context, e, 2);
            ecmascript->payload_refs[handle - 1] = refs;
        }
        JS_FreeValue(context, e);
    }
    ecmascript->payload_free = NONE;
    ecmascript->payload_live = 0;
    for (uint32_t i = ecmascript->payload_count; i-- > 0;)
        if (!ecmascript->payload_refs[i]) {
            ecmascript->payload_next[i] = ecmascript->payload_free;
            ecmascript->payload_free = i;
        } else {
            ecmascript->payload_live++;
        }
    /* <foreach> items in progress */
    JS_GetLength(context, iters, &n);
    for (uint32_t k = 0; k < (uint32_t)n && status == TA_OK; k++) {
        JSValue e = JS_GetPropertyUint32(context, iters, k),
                items = JS_GetPropertyUint32(context, e, 1);
        uint32_t handle = u32_at(context, e, 0);
        int64_t m = 0;
        JS_GetLength(context, items, &m);
        while (status == TA_OK && ecmascript->iteration_count < handle) {
            ecmascript_iterator *iterator = (ecmascript_iterator *)grow(
                ecmascript->iterations, &ecmascript->iteration_capacity,
                ecmascript->iteration_count + 1, sizeof(ecmascript_iterator));
            if (!iterator) {
                status = TA_ERROR_NO_MEMORY;
                break;
            }
            ecmascript->iterations = iterator;
            memset(&ecmascript->iterations[ecmascript->iteration_count++], 0,
                   sizeof(ecmascript_iterator));
        }
        if (status == TA_OK && handle) {
            ecmascript_iterator *iterator = &ecmascript->iterations[handle - 1];
            iterator->context = context;
            iterator->count = (uint32_t)m;
            iterator->items = (JSValue *)malloc(sizeof(JSValue) * (iterator->count + 1));
            for (uint32_t j = 0; iterator->items && j < iterator->count; j++)
                iterator->items[j] = JS_GetPropertyUint32(context, items, j);
        }
        JS_FreeValue(context, items);
        JS_FreeValue(context, e);
    }
    ecmascript->iteration_free = NONE;
    ecmascript->iteration_live = 0;
    for (uint32_t i = ecmascript->iteration_count; i-- > 0;)
        if (!ecmascript->iterations[i].items) {
            ecmascript->iterations[i].count = ecmascript->iteration_free;
            ecmascript->iteration_free = i;
        } else {
            ecmascript->iteration_live++;
        }
    /* the seeded generator's state: a datamodel seeded too goes on from it */
    JSValue random = JS_GetPropertyStr(context, o, "r");
    uint64_t random_state = 0;
    if (status == TA_OK && ecmascript->random_state && JS_IsBigInt(random) &&
        JS_ToBigUint64(context, &random_state, random) == 0 && random_state)
        ecmascript->random_state = random_state;
    clear_exception(context);
    JS_FreeValue(context, random);
    JS_FreeValue(context, instances);
    JS_FreeValue(context, pays);
    JS_FreeValue(context, iters);
    JS_FreeValue(context, o);
    return status;
}
