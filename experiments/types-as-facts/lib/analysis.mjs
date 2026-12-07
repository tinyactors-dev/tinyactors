// A: the abstract interpreter P_t's function bodies call. A function of P
// becomes a function of (instantiation, environment) in P_t; running it with
// the types of its arguments interprets its body over types, which is
// checking it. What it proves is recorded as facts: claims about one site
// of P that the compiler may rely on.
//
// The relation is not TypeScript's. It is unification over a few types
// (numbers, strings, booleans, literal unions, options, records with rows,
// tagged sums, arrays), with everything else dynamic, and annotations are
// constraints: an annotation that disagrees with what flows in is not a
// fact. Values that come from outside P (a library, JSON, a cast) are
// dynamic until a shallow check where an annotation meets them.

import { T } from "./t.mjs";

// ---------------------------------------------------------------- values

const num = { k: "num" };
const str = { k: "str" };
const bool = { k: "bool" };
const big = { k: "big" };
const undef = { k: "undef" };
const nul = { k: "null" };
const outside = { k: "outside" };
const dyn = (why, pure = false) => ({ k: "dyn", why, pure });
const enumOf = (prim, values) => ({ k: "enum", prim, values: [...new Set(values)].sort() });

const strip = (value) => {
  if (value && value.path) {
    const { path, then, else: otherwise, typeofPath, ...rest } = value;
    return rest;
  }
  if (value && (value.then || value.typeofPath)) {
    const { then, else: otherwise, typeofPath, ...rest } = value;
    return rest;
  }
  return value;
};
const withPath = (value, path) => (path ? { ...value, path } : value);

const primOfEnum = { string: str, number: num, boolean: bool };

function base(value) {
  return value.k === "opt" ? value.of : value;
}

function opt(of, flags) {
  if (of.k === "undef") return flags.null ? opt(nul, { undefined: true }) : undef;
  if (of.k === "opt") return { k: "opt", of: of.of, null: of.null || !!flags.null, undefined: of.undefined || !!flags.undefined };
  return { k: "opt", of, null: !!flags.null, undefined: !!flags.undefined };
}

export function join(left, right) {
  if (left === undefined) return right;
  if (right === undefined) return left;
  left = strip(left);
  right = strip(right);
  if (left.k === "dyn" || right.k === "dyn") return dyn(left.why ?? right.why, left.pure && right.pure);
  if (left.k === right.k) {
    switch (left.k) {
      case "num": case "str": case "bool": case "big": case "undef": case "null": case "outside":
        return left;
      case "enum":
        if (left.prim !== right.prim) return dyn("mixed literals");
        return enumOf(left.prim, [...left.values, ...right.values]);
      case "opt":
        return opt(join(left.of, right.of), { null: left.null || right.null, undefined: left.undefined || right.undefined });
      case "ref":
        return { k: "ref", cells: [...new Set([...left.cells, ...right.cells])] };
      case "arr":
        return { k: "arr", cells: [...new Set([...left.cells, ...right.cells])] };
      case "lambda": case "pfn": case "foreign": case "global":
        return left.id === right.id && left.name === right.name ? left : dyn("different functions");
      case "var":
        return left.v === right.v ? left : dyn("inferred");
    }
  }
  if (left.k === "enum" && primOfEnum[left.prim] === right) return right;
  if (right.k === "enum" && primOfEnum[right.prim] === left) return left;
  if (left.k === "undef" || left.k === "null") return opt(right, { [left.k === "null" ? "null" : "undefined"]: true });
  if (right.k === "undef" || right.k === "null") return opt(left, { [right.k === "null" ? "null" : "undefined"]: true });
  if (left.k === "opt") return opt(join(left.of, right), left);
  if (right.k === "opt") return opt(join(left, right.of), right);
  return dyn("join");
}

export function keyOf(value) {
  if (value === undefined) return "-";
  switch (value.k) {
    case "enum": return `enum(${value.values.join("|")})`;
    case "opt": return `opt(${keyOf(value.of)},${value.null},${value.undefined})`;
    case "ref": case "arr": return `${value.k}(${value.cells.map((cell) => cell.id).sort((a, b) => a - b).join(",")})`;
    case "lambda": return `lambda${value.id}`;
    case "pfn": case "foreign": case "global": return `${value.k}:${value.name}`;
    case "var": return `var${value.v.id}`;
    case "dyn": return value.pure ? "dyn(pure)" : "dyn";
    default: return value.k;
  }
}

// ---------------------------------------------------------------- cells: records and arrays on the abstract heap

// A cell stands for every object made at one site of one copy of a function
// (an allocation site), or for what an annotation describes. Its fields and
// whether its layout is fixed are flow-insensitive and only ever weaken;
// whether it is proved, checked or stale is the environment's (`proof`).

let cellIDs = 0;

function makeCell(R, key, init) {
  let cell = R.cells.get(key);
  if (cell === undefined) {
    cell = {
      id: ++cellIDs, key, kind: init.kind, fields: new Map(), fixed: init.fixed, escaped: !!init.escaped,
      origin: init.origin, initial: init.initial, elem: undefined,
    };
    R.cells.set(key, cell);
    R.changed = true;
    if (init.kind === "rec") for (const [name, value] of init.fields) cell.fields.set(name, strip(value));
    else cell.elem = strip(init.elem);
    if (cell.escaped) escape(R, { k: cell.kind === "rec" ? "ref" : "arr", cells: [cell] });
    return cell;
  }
  // a site visited again (a loop, a second pass): weaken, never strengthen
  if (init.kind === "rec") {
    const names = init.fields.map(([name]) => name);
    if (names.join(",") !== [...cell.fields.keys()].join(",") && cell.fixed) {
      cell.fixed = false;
      R.changed = true;
    }
    for (const [name, value] of init.fields) widenField(R, cell, name, value);
  } else widenElem(R, cell, init.elem);
  if (init.escaped && !cell.escaped) escape(R, { k: cell.kind === "rec" ? "ref" : "arr", cells: [cell] });
  return cell;
}

function widenField(R, cell, name, value) {
  const old = cell.fields.get(name);
  const next = join(old, strip(value));
  if (keyOf(old) !== keyOf(next)) {
    cell.fields.set(name, next);
    R.changed = true;
  }
  if (cell.escaped) escape(R, value);
}

function widenElem(R, cell, value) {
  const next = join(cell.elem, strip(value));
  if (keyOf(cell.elem) !== keyOf(next)) {
    cell.elem = next;
    R.changed = true;
  }
  if (cell.escaped) escape(R, value);
}

// Foreign code may hold what escapes, and change it whenever it runs.
function escape(R, value) {
  if (!value || (value.k !== "ref" && value.k !== "arr")) return;
  const work = [...value.cells];
  while (work.length > 0) {
    const cell = work.pop();
    if (!cell.escaped) {
      cell.escaped = true;
      R.changed = true;
    }
    const inner = cell.kind === "rec" ? [...cell.fields.values()] : [cell.elem];
    for (const child of inner) {
      if (child && (child.k === "ref" || child.k === "arr")) for (const next of child.cells) if (!next.escaped) work.push(next);
    }
  }
}

const proofOf = (E, cell) => E.proof.get(cell.id) ?? cell.initial;
const PROOF_ORDER = ["constructed", "checked", "stale"];
const weaker = (left, right) => (PROOF_ORDER.indexOf(left) >= PROOF_ORDER.indexOf(right) ? left : right);

// The aliasing rule: a layout is a fact from its check until the next call
// into foreign code; then every escaped cell is stale.
function foreignEffect($, E, why) {
  $.effects.foreign = true;
  $.R.counts.foreignCalls += 1;
  if ($.R.options.noAliasRule) return;
  for (const cell of $.R.cells.values()) if (cell.escaped) E.proof.set(cell.id, "stale");
}

// ---------------------------------------------------------------- environments

function env(vars = [], proof = []) {
  return { vars: new Map(vars), proof: new Map(proof), dead: false };
}
const clone = (E) => ({ vars: new Map(E.vars), proof: new Map(E.proof), dead: E.dead });

function joinEnvs(R, envs) {
  const live = envs.filter((candidate) => !candidate.dead);
  if (live.length === 0) return { ...env(), dead: true };
  const out = env();
  const names = new Set(live.flatMap((candidate) => [...candidate.vars.keys()]));
  for (const name of names) {
    let value;
    for (const candidate of live) value = join(value, candidate.vars.has(name) ? candidate.vars.get(name) : undef);
    out.vars.set(name, value);
  }
  const ids = new Set(live.flatMap((candidate) => [...candidate.proof.keys()]));
  for (const id of ids) {
    let proof;
    for (const candidate of live) {
      const own = candidate.proof.get(id);
      if (own !== undefined) proof = proof === undefined ? own : weaker(proof, own);
    }
    out.proof.set(id, proof);
  }
  return out;
}

function assignEnv(target, source) {
  target.vars = source.vars;
  target.proof = source.proof;
  target.dead = source.dead;
}

function sameEnv(left, right) {
  if (left.dead !== right.dead || left.vars.size !== right.vars.size) return false;
  for (const [name, value] of left.vars) if (keyOf(value) !== keyOf(right.vars.get(name))) return false;
  for (const [id, proof] of left.proof) if (right.proof.get(id) !== proof) return false;
  return left.proof.size === right.proof.size;
}

// ---------------------------------------------------------------- from TypeScript's types to facts

let varIDs = 0;
const freshVar = () => ({ k: "var", v: { id: ++varIDs, ref: null } });
const resolve = (value) => {
  while (value && value.k === "var" && value.v.ref) value = value.v.ref;
  return value;
};

// A type, as T computed it, becomes a template: the facts it would give if
// a value were checked against it. Type parameters become unification
// variables. What is not in the small set is dynamic.
export function toFact(type, tvars = {}) {
  switch (type.kind) {
    case "primitive":
      return { number: num, string: str, boolean: bool, bigint: big, undefined: undef, void: undef, null: nul }[type.name] ?? dyn(type.name);
    case "literal":
      return enumOf(typeof type.value, [type.value]);
    case "template":
      return str;
    case "param":
      return (tvars[type.name] ??= freshVar());
    case "array":
      return { k: "tarr", of: toFact(type.element, tvars) };
    case "object": {
      const fields = type.fields.map((field) => [field.name, toFact(field.type, tvars), field.optional]);
      return { k: "trec", fields };
    }
    case "union": {
      const flags = { null: false, undefined: false };
      const rest = type.members.filter((member) => {
        if (member === T.null) return !(flags.null = true);
        if (member === T.undefined || member === T.void) return !(flags.undefined = true);
        return true;
      });
      let inner;
      if (rest.every((member) => member.kind === "literal") && new Set(rest.map((member) => typeof member.value)).size === 1) {
        inner = enumOf(typeof rest[0].value, rest.map((member) => member.value));
      } else if (rest.length === 1) inner = toFact(rest[0], tvars);
      else if (rest.every((member) => member.kind === "object")) {
        const tag = discriminant(rest);
        inner = tag ? { k: "tsum", tag, cases: rest.map((member) => toFact(member, tvars)) } : dyn("union of records without a tag");
      } else if (rest.length === 2 && rest.includes(T.boolean)) inner = dyn("union");
      else inner = dyn("union");
      return flags.null || flags.undefined ? opt(inner, flags) : inner;
    }
    case "fn":
      return dyn("function type");
    default:
      return dyn(type.kind);
  }
}

function discriminant(records) {
  for (const field of records[0].fields) {
    const seen = new Set();
    const ok = records.every((record) => {
      const own = record.fields.find((candidate) => candidate.name === field.name);
      if (!own || own.optional || own.type.kind !== "literal" || seen.has(own.type.value)) return false;
      seen.add(own.type.value);
      return true;
    });
    if (ok) return field.name;
  }
  return null;
}

// Unification with rows: a record template names the fields it needs; a
// value with more fields unifies (its other fields are the row).
function unify(template, value) {
  template = resolve(template);
  value = resolve(strip(value));
  if (template === value) return true;
  if (template.k === "var") {
    template.v.ref = value.k === "outside" ? dyn("outside") : value;
    return true;
  }
  if (value.k === "var") {
    value.v.ref = template;
    return true;
  }
  if (template.k === "dyn") return true;
  if (value.k === "dyn" || value.k === "outside") return false;
  switch (template.k) {
    case "num": case "str": case "bool": case "big": case "undef": case "null":
      return value.k === template.k || (value.k === "enum" && primOfEnum[value.prim] === template);
    case "enum":
      return value.k === "enum" && value.prim === template.prim && value.values.every((item) => template.values.includes(item));
    case "opt":
      if (value.k === "undef") return template.undefined;
      if (value.k === "null") return template.null;
      if (value.k === "opt") return (!value.null || template.null) && (!value.undefined || template.undefined) && unify(template.of, value.of);
      return unify(template.of, value);
    case "trec":
      if (value.k === "ref") return value.cells.every((cell) => cell.kind === "rec" && unifyRecord(template, cell));
      if (value.k === "trec") return template.fields.every(([name, type]) => { const own = value.fields.find(([other]) => other === name); return own && unify(type, own[1]); });
      return false;
    case "tsum":
      if (value.k !== "ref") return false;
      return value.cells.every((cell) => template.cases.some((option) => unifyRecord(option, cell)));
    case "tarr":
      if (value.k !== "arr") return false;
      return value.cells.every((cell) => cell.elem === undefined || unify(template.of, cell.elem));
    default:
      return false;
  }
}

function unifyRecord(template, cell) {
  for (const [name, type, optional] of template.fields) {
    if (!cell.fields.has(name)) {
      if (optional) continue;
      return false;
    }
    if (!unify(type, cell.fields.get(name))) return false;
  }
  return true;
}

// A value checked against a template: what a shallow check at runtime
// establishes. The outer record's layout is checked; records inside it and
// array elements are checked when first read (their cells start stale).
function fromTemplate($, E, template, key, proof) {
  template = resolve(template);
  switch (template.k) {
    case "trec": {
      if (template.fields.some(([, , optional]) => optional)) return dyn("optional fields: no fixed layout");
      const fields = template.fields.map(([name, type]) => [name, fromTemplate($, E, type, `${key}.${name}`, "stale")]);
      const cell = makeCell($.R, `${key}`, { kind: "rec", fields, fixed: true, escaped: true, origin: "annotation", initial: "stale" });
      E.proof.set(cell.id, proof);
      return { k: "ref", cells: [cell] };
    }
    case "tsum": {
      const cells = template.cases.map((option, index) => fromTemplate($, E, option, `${key}|${index}`, proof).cells?.[0]);
      if (cells.some((cell) => cell === undefined)) return dyn("sum case without a fixed layout");
      return { k: "ref", cells };
    }
    case "tarr": {
      const elem = fromTemplate($, E, template.of, `${key}[]`, "stale");
      const cell = makeCell($.R, `${key}[]array`, { kind: "arr", elem, escaped: true, origin: "annotation", initial: "stale" });
      E.proof.set(cell.id, "stale");
      return { k: "arr", cells: [cell] };
    }
    case "opt": {
      const inner = fromTemplate($, E, template.of, key, proof);
      return inner.k === "dyn" ? inner : opt(inner, template);
    }
    case "var":
      return dyn("unbound type parameter");
    default:
      return template;
  }
}

// What a runtime check of a value tests: the layout (own data properties,
// in order) and each field's kind.
function kindOf(value) {
  value = resolve(strip(value));
  if (value === undefined) return "any";
  switch (value.k) {
    case "num": return "number";
    case "str": return "string";
    case "bool": return "boolean";
    case "big": return "bigint";
    case "undef": return "undefined";
    case "null": return "null";
    case "enum": return { in: value.values };
    case "ref": return "object";
    case "arr": return "array";
    default: return "any";
  }
}

function specOf(cells) {
  const records = cells.filter((cell) => cell.kind === "rec" && cell.fixed);
  if (records.length !== cells.length) return null;
  return {
    any: records.map((cell) => ({
      keys: [...cell.fields.keys()],
      kinds: Object.fromEntries([...cell.fields].map(([name, value]) => [name, kindOf(value)])),
    })),
  };
}

function describe(value) {
  value = resolve(strip(value));
  if (value === undefined) return "undefined";
  switch (value.k) {
    case "num": return "number";
    case "str": return "string";
    case "bool": return "boolean";
    case "big": return "bigint";
    case "undef": return "undefined";
    case "null": return "null";
    case "enum": return value.values.map((item) => JSON.stringify(item)).join(" | ");
    case "opt": return `${describe(value.of)}${value.null ? " | null" : ""}${value.undefined ? " | undefined" : ""}`;
    case "ref": return value.cells.map((cell) => (cell.kind === "rec" ? `{ ${[...cell.fields].map(([name, field]) => `${name}: ${describe(field)}`).join("; ")} }` : "?")).join(" | ");
    case "arr": return `(${value.cells.map((cell) => describe(cell.elem)).join(" | ")})[]`;
    case "trec": return `{ ${value.fields.map(([name, field, optional]) => `${name}${optional ? "?" : ""}: ${describe(field)}`).join("; ")} }`;
    case "tarr": return `${describe(value.of)}[]`;
    case "var": return value.v.ref ? describe(value.v.ref) : "unknown";
    case "dyn": return "dynamic";
    default: return value.k;
  }
}

// How a compiler would represent a value with these facts.
export function representation(value) {
  value = resolve(strip(value));
  switch (value?.k) {
    case "num": return "f64, unboxed";
    case "bool": return "i32";
    case "enum": return value.prim === "string" ? "tag (i32)" : value.prim === "number" ? "f64, unboxed" : "i32";
    case "str": return "string";
    case "ref": {
      const cells = value.cells.filter((cell) => cell.fixed);
      if (cells.length !== value.cells.length) return "record, no fixed layout";
      const layouts = new Set(cells.map((cell) => [...cell.fields.keys()].join(", ")));
      if (layouts.size === 1) return `layout {${[...layouts][0]}}`;
      return `tagged sum of ${layouts.size} layouts`;
    }
    case "arr": return "array";
    case "var": return `tagged value (inferred: ${describe(value)})`;
    default: return "tagged value";
  }
}

// ---------------------------------------------------------------- claims

const MODES = ["proved", "checked", "recheck", "typed", "builtin", "dynamic"];

function claim($, site, entry) {
  const key = `${site}|${entry.what}|${entry.key ?? ""}`;
  const known = $.claims.get(key);
  if (known === undefined) {
    $.claims.set(key, { site, ...entry });
    return;
  }
  if (entry.mode !== undefined) {
    known.mode = MODES[Math.max(MODES.indexOf(known.mode), MODES.indexOf(entry.mode))];
    const layouts = new Map([...(known.layouts ?? []), ...(entry.layouts ?? [])].map((layout) => [layout.join(","), layout]));
    known.layouts = [...layouts.values()];
    if (JSON.stringify(known.value) !== JSON.stringify(entry.value)) known.value = "any";
    known.spec = known.spec ?? entry.spec;
  }
  if (entry.values) known.values = [...new Set([...(known.values ?? []), ...entry.values])].sort();
}

function hint(R, site, text) {
  R.hints.set(`${site}|${text}`, { site, text });
}

// ---------------------------------------------------------------- refinement (narrowing)

function refine(E, refinements) {
  for (const refinement of refinements ?? []) {
    const [name, field] = refinement.path;
    const current = E.vars.get(name);
    if (current === undefined) continue;
    if (field === undefined) {
      const own = strip(current);
      if (own.k === "enum" && refinement.op === "eq" && !own.values.includes(refinement.value)) E.dead = true;
      if (own.k === "enum" && refinement.op === "neq" && own.values.length === 1 && own.values[0] === refinement.value) E.dead = true;
      E.vars.set(name, narrowValue(current, refinement));
    }
    else if (current.k === "ref" && (refinement.op === "eq" || refinement.op === "neq")) {
      const cells = current.cells.filter((cell) => {
        const own = cell.fields.get(field);
        const singleton = own?.k === "enum" && own.values.length === 1 && own.values[0] === refinement.value;
        const admits = own === undefined || own.k !== "enum" || own.values.includes(refinement.value);
        return refinement.op === "eq" ? admits : !singleton;
      });
      if (cells.length > 0) E.vars.set(name, { ...current, cells });
      else E.dead = true; // no layout admits it: the branch is unreachable
    }
  }
}

function narrowValue(value, refinement) {
  const { op, value: literal } = refinement;
  if (op === "eq") {
    if (literal === undefined) return undef;
    if (literal === null) return nul;
    return enumOf(typeof literal, [literal]);
  }
  if (op === "neq") {
    if (value.k === "opt") {
      if (refinement.loose && (literal === undefined || literal === null)) return value.of;
      if (literal === undefined) return value.null ? opt(value.of, { null: true }) : value.of;
      if (literal === null) return value.undefined ? opt(value.of, { undefined: true }) : value.of;
    }
    if (value.k === "enum" && value.values.length > 1) return enumOf(value.prim, value.values.filter((item) => item !== literal));
    return value;
  }
  if (op === "typeof") return { string: str, number: num, boolean: bool, bigint: big, undefined: undef }[literal] ?? value;
  if (op === "truthy") return value.k === "opt" ? value.of : value;
  return value;
}

const negate = (refinement) => ({ ...refinement, op: { eq: "neq", neq: "eq", typeof: "ntypeof", ntypeof: "typeof", truthy: "falsy", falsy: "truthy" }[refinement.op] });

// ---------------------------------------------------------------- instantiation (monomorphization)

function argumentKey(E, value) {
  value = strip(value);
  if (value.k === "ref" || value.k === "arr") {
    return `${keyOf(value)}[${value.cells.map((cell) => proofOf(E, cell)).join(",")}]`;
  }
  return keyOf(value);
}

function instantiate(R, definition, args, callerE, site) {
  const key = `${definition.name}(${args.map((arg) => argumentKey(callerE, arg)).join(", ")})`;
  let inst = R.insts.get(key);
  if (inst !== undefined) {
    if (inst.running) {
      inst.recursive = true;
      return { inst, result: inst.assumed, foreign: true };
    }
    return { inst, result: inst.result, foreign: inst.effects.foreign };
  }
  const $ = {
    R, definition, key, label: `#${(R.copies.get(definition.name) ?? 0) + 1}`, claims: new Map(), returns: [], loops: [],
    effects: { foreign: false }, tvars: {}, running: true, entry: args.some((arg) => arg === outside), notes: [], params: [],
  };
  R.copies.set(definition.name, (R.copies.get(definition.name) ?? 0) + 1);
  R.insts.set(key, $);
  inst = $;
  const E = env([], callerE.proof);
  definition.params.forEach((param, index) => {
    let arg = param.rest ? { k: "arr", cells: [makeCell(R, `${site}:rest@${key}`, { kind: "arr", elem: args.slice(index).reduce((acc, item) => join(acc, item), undefined) ?? undef, origin: "literal", initial: "constructed" })] } : args[index] ?? undef;
    arg = strip(arg);
    let value = arg;
    let annotationType = null;
    if (param.type) {
      const tp = Object.fromEntries(definition.typeParameters.map((name) => [name, T.param(name)]));
      const evaluated = runType(R, () => param.type(tp));
      annotationType = evaluated;
      const template = toFact(evaluated, $.tvars);
      if (template.k === "dyn") {
        // `any`, or what the facts do not cover: the annotation constrains nothing
        if (arg === outside) value = dyn("annotation is not a fact: " + template.why);
      } else if (arg === outside || arg.k === "dyn") {
        value = fromTemplate($, E, template, `${definition.name}.${param.name}@${key}`, "checked");
        if (value.k === "ref" || value.k === "arr") {
          claim($, param.site, { what: "entry", key: param.name, spec: value.k === "ref" ? specOf(value.cells) : { array: true }, text: param.text });
        } else if (value.k !== "dyn") claim($, param.site, { what: "entry", key: param.name, spec: { value: kindOf(value) }, text: param.text });
      } else if (!unify(template, arg)) {
        $.notes.push(`${param.name}: the argument (${describe(arg)}) does not unify with \`${param.text}\`; the parameter is dynamic in this copy`);
        value = dyn("annotation contradicted");
      }
    } else if (arg === outside) {
      value = freshVar();
    }
    $.params.push({ name: param.name, value, annotated: !!param.type, site: param.site, text: param.text });
    E.vars.set(param.name, value);
  });
  if (definition.returns) {
    const tp = Object.fromEntries(definition.typeParameters.map((name) => [name, T.param(name)]));
    const template = toFact(runType(R, () => definition.returns(tp)), $.tvars);
    $.assumed = template.k === "trec" || template.k === "tsum" || template.k === "tarr" ? dyn("recursive") : resolve(template);
  } else $.assumed = dyn("recursive call");
  definition.body($, E);
  $.result = $.returns.reduce((acc, value) => join(acc, value), undefined) ?? undef;
  if ($.recursive && $.assumed.k !== "dyn" && !unify($.assumed, $.result)) $.result = dyn("recursive");
  $.running = false;
  if ($.entry) escape(R, $.result);
  return { inst, result: $.result, foreign: $.effects.foreign };
}

const typeParametersOf = ($) => Object.fromEntries($.definition.typeParameters.map((name) => [name, T.param(name)]));

function runType(R, compute) {
  const result = T.run(R.options.fuel, compute);
  R.counts.typeLevel += 1;
  R.counts.fuel += result.spent;
  if (result.exhausted) R.counts.fuelExhausted += 1;
  return result.type;
}

// ---------------------------------------------------------------- the operations P_t calls

function cellsOf(value) {
  return value.k === "ref" || value.k === "arr" ? value.cells : [];
}

// An element taken out of an array is a new object for every iteration: a
// record cell from outside P starts stale, so its first read checks it.
function fetchElement($, E, array, site) {
  let value;
  let checked = true;
  for (const cell of array.cells) {
    value = join(value, cell.elem ?? undef);
    if (proofOf(E, cell) !== "constructed") checked = false;
  }
  value = value ?? undef;
  for (const cell of cellsOf(value)) if (cell.initial !== "constructed" || !checked) E.proof.set(cell.id, "stale");
  if (!checked && ["num", "str", "bool", "enum"].includes(value.k)) {
    claim($, site, { what: "element-check", kind: kindOf(value) });
  }
  return value;
}

function runLambda($, E, lambda, args) {
  const frame = { ...$, returns: [], loops: [] };
  let state = E;
  for (let round = 0; round < 6; round++) {
    const inner = clone(state);
    lambda.names.forEach((name, index) => inner.vars.set(name, strip(args[index] ?? undef)));
    lambda.body(frame, inner);
    for (const name of lambda.names) inner.vars.delete(name);
    const next = joinEnvs($.R, [state, inner]);
    for (const name of state.vars.keys()) if (!next.vars.has(name)) next.vars.set(name, state.vars.get(name));
    if (sameEnv(next, state)) break;
    state = next;
  }
  assignEnv(E, state);
  E.dead = false;
  $.effects.foreign ||= frame.effects.foreign;
  return frame.returns.reduce((acc, value) => join(acc, value), undefined) ?? undef;
}

function callValue($, E, callee, args, site) {
  callee = strip(callee);
  if (callee.k === "pfn") {
    const definition = $.R.definitions.get(callee.name);
    const { inst, result, foreign } = instantiate($.R, definition, args, E, site);
    claim($, site, { what: "call", key: callee.name, copies: [inst.label] });
    if (foreign) foreignEffect($, E, callee.name);
    return result;
  }
  if (callee.k === "lambda") return runLambda($, E, callee, args);
  return foreignCall($, E, callee, args, site);
}

function foreignCall($, E, callee, args, site) {
  claim($, site, { what: "foreign", key: callee.name ?? callee.why ?? "?" });
  for (const arg of args) {
    escape($.R, strip(arg));
    // a function given to foreign code may be called with anything, at any time
    if (arg.k === "lambda") runLambda($, E, arg, arg.names.map(() => dyn("from foreign code")));
  }
  foreignEffect($, E, callee.name);
  return dyn(`result of ${callee.name ?? "a foreign call"}`);
}

const MATH = new Set(["max", "min", "round", "floor", "ceil", "abs", "sqrt", "pow", "trunc", "sign", "random"]);
const STRING_METHODS = {
  toUpperCase: str, toLowerCase: str, trim: str, slice: str, substring: str, padStart: str, padEnd: str, repeat: str,
  replace: str, replaceAll: str, at: str, charAt: str, concat: str, includes: bool, startsWith: bool, endsWith: bool,
  indexOf: num, charCodeAt: num, localeCompare: num,
};

export const A = {
  num: () => num,
  strLit: (text) => enumOf("string", [text]),
  boolLit: (value) => enumOf("boolean", [value]),
  nullValue: () => nul,
  undef: () => undef,
  dyn: (why) => dyn(why),
  pfn: (name) => ({ k: "pfn", name }),
  foreignRef: (name, from) => ({ k: "foreign", name, from }),
  globalRef: (name) => ({ k: "global", name }),
  spread: (value) => ({ k: "spread", value }),

  get(E, name) {
    const value = E.vars.get(name);
    if (value === undefined) return dyn(`unbound ${name}`);
    return withPath(value, [name]);
  },

  let($, E, name, value, annotation, site, isConst) {
    value = strip(value);
    if (annotation) {
      const template = toFact(runType($.R, () => annotation(typeParametersOf($))), $.tvars);
      if (template.k !== "dyn") {
        if (value.k === "dyn") {
          // where a value from outside P meets a local annotation: one
          // shallow check, a fact after it
          const checked = fromTemplate($, E, template, `${site}@${$.key}`, "checked");
          if (checked.k !== "dyn") {
            claim($, site, { what: "boundary", key: name, spec: checked.k === "ref" ? specOf(checked.cells) : { value: kindOf(checked) } });
            value = checked;
          }
        } else if (value.k === "var") unify(template, value);
        else if (!unify(template, value)) {
          $.notes.push(`${site}: ${name}'s value (${describe(value)}) does not unify with its annotation; it is dynamic`);
          value = dyn("annotation contradicted");
        }
      }
    } else if (value.k === "dyn" && !value.pure) {
      value = { ...value, origin: { site, name } };
    }
    E.vars.set(name, value);
  },

  assign($, E, name, value) {
    E.vars.set(name, strip(value));
    return value;
  },

  read($, E, object, key, site, optional) {
    const path = object.path && object.path.length === 1 ? [object.path[0], key] : null;
    let value = resolve(strip(object));
    if (value.k === "opt" && optional) {
      const inner = A.read($, E, value.of, key, site, false);
      return withPath(opt(strip(inner), { undefined: true }), null);
    }
    if (key === "length" && (value.k === "arr" || value.k === "str" || (value.k === "enum" && value.prim === "string"))) {
      claim($, site, { what: "read", key, mode: "builtin", value: "number" });
      return num;
    }
    if (value.k === "ref") {
      const cells = value.cells;
      if (cells.every((cell) => cell.kind === "rec" && cell.fields.has(key))) {
        let mode = "proved";
        for (const cell of cells) {
          let own;
          if (!cell.fixed) own = "typed";
          else {
            const proof = proofOf(E, cell);
            own = proof === "constructed" ? "proved" : proof === "checked" ? "checked" : "recheck";
          }
          mode = MODES[Math.max(MODES.indexOf(mode), MODES.indexOf(own))];
        }
        let result;
        for (const cell of cells) result = join(result, cell.fields.get(key));
        const layouts = [...new Map(cells.filter((cell) => cell.fixed).map((cell) => [[...cell.fields.keys()].join(","), [...cell.fields.keys()]])).values()];
        claim($, site, {
          what: "read", key, mode, layouts, value: kindOf(result),
          spec: mode === "recheck" ? specOf(cells) : undefined,
        });
        if (mode === "recheck") for (const cell of cells) E.proof.set(cell.id, "checked");
        $.R.readsByLayout.set(site, value);
        return withPath(result, path);
      }
      claim($, site, { what: "read", key, mode: "dynamic", why: "not a field of every layout" });
      return dyn(`${key}?`);
    }
    if (value.k === "var" || (value.k === "trec" && value.open)) {
      // an unannotated parameter of an entry: its use is a constraint, for a hint
      let target = value;
      if (target.k === "var") {
        target.v.ref = { k: "trec", fields: [], open: true };
        target = target.v.ref;
      }
      if (target.k === "trec") {
        let field = target.fields.find(([name]) => name === key);
        if (!field) target.fields.push((field = [key, freshVar(), false]));
        claim($, site, { what: "read", key, mode: "dynamic", why: "unannotated parameter" });
        return field[1];
      }
    }
    claim($, site, { what: "read", key, mode: "dynamic", why: value.why ?? value.k });
    if (value.k === "dyn") {
      if (value.origin) $.R.dynReads.set(value.origin.site, { ...value.origin, count: ($.R.dynReads.get(value.origin.site)?.count ?? 0) + 1 });
      // a property of an object P did not make may be a getter: foreign code
      if (!value.pure && !$.R.options.noGetters) foreignEffect($, E, "getter");
      return dyn(`${key} of ${value.why}`, value.pure);
    }
    return dyn(`${key} of ${value.k}`);
  },

  elem($, E, object, index, site) {
    const value = strip(object);
    if (value.k === "arr") return fetchElement($, E, value, site);
    const keyValue = strip(index);
    if (keyValue.k === "enum" && keyValue.prim === "string" && keyValue.values.length === 1) {
      return A.read($, E, object, keyValue.values[0], site, false);
    }
    if (value.k === "dyn" && !value.pure) foreignEffect($, E, "getter");
    return dyn("element");
  },

  write($, E, object, key, value, site) {
    const target = resolve(strip(object));
    value = strip(value);
    if (target.k === "ref") {
      for (const cell of target.cells) {
        if (!cell.fields.has(key) && cell.fixed) {
          cell.fixed = false;
          $.R.changed = true;
        }
        widenField($.R, cell, key, value);
      }
      claim($, site, { what: "write", key, mode: target.cells.every((cell) => cell.fixed) ? "proved" : "typed" });
      return value;
    }
    // writing through a value P cannot see may change anything that escaped
    escape($.R, value);
    claim($, site, { what: "write", key, mode: "dynamic" });
    foreignEffect($, E, "write");
    return value;
  },

  writeAny($, E, object, value) {
    escape($.R, strip(value));
    foreignEffect($, E, "write");
    return value;
  },

  obj($, E, entries, site) {
    const fields = [];
    let fixed = true;
    for (const [name, value] of entries) {
      if (name === "...") {
        const spread = strip(value);
        if (spread.k === "ref" && spread.cells.length === 1 && spread.cells[0].fixed) {
          for (const [inner, field] of spread.cells[0].fields) {
            const at = fields.findIndex(([own]) => own === inner);
            if (at === -1) fields.push([inner, field]);
            else fields[at] = [inner, field];
          }
        } else fixed = false;
        continue;
      }
      const at = fields.findIndex(([own]) => own === name);
      if (at === -1) fields.push([name, strip(value)]);
      else fields[at] = [name, strip(value)];
    }
    const cell = makeCell($.R, `${site}@${$.key}`, { kind: "rec", fields, fixed, origin: "literal", initial: "constructed" });
    E.proof.set(cell.id, "constructed");
    return { k: "ref", cells: [cell] };
  },

  arr($, E, elements, site) {
    let elem;
    for (const element of elements) {
      if (element.k === "spread") {
        const inner = strip(element.value);
        elem = join(elem, inner.k === "arr" ? fetchElement($, E, inner, site) : dyn("spread"));
      } else elem = join(elem, element);
    }
    const cell = makeCell($.R, `${site}@${$.key}`, { kind: "arr", elem: elem ?? undefined, origin: "literal", initial: "constructed" });
    E.proof.set(cell.id, "constructed");
    return { k: "arr", cells: [cell] };
  },

  template: () => str,

  op(operator, left, right) {
    const a = resolve(strip(left));
    const b = resolve(strip(right));
    const isNum = (value) => value.k === "num" || (value.k === "enum" && value.prim === "number");
    const isStr = (value) => value.k === "str" || (value.k === "enum" && value.prim === "string");
    if (operator === "+" && (isStr(a) || isStr(b))) return str;
    for (const side of [a, b]) if (side.k === "var" && operator !== "+") side.v.ref = num;
    if (isNum(a) && isNum(b)) return num;
    if (operator === "neg" && isNum(a)) return num;
    if (a.k === "big" && b.k === "big") return big;
    return dyn("arithmetic on dynamic values");
  },

  compare(left, right) {
    for (const side of [left, right]) {
      const value = resolve(strip(side));
      if (value.k === "var") value.v.ref = num;
    }
    return bool;
  },

  not(value) {
    return { k: "bool", then: value.else ?? [], else: value.then ?? (value.path ? [{ path: value.path, op: "truthy" }] : []) };
  },

  typeOf(value) {
    return { k: "str", typeofPath: value.path };
  },

  eq($, left, right, negated, site, loose) {
    const result = { k: "bool", then: [], else: [] };
    for (const [subject, other] of [[left, right], [right, left]]) {
      const literal = strip(other);
      let literalValue;
      if (literal.k === "enum" && literal.values.length === 1) literalValue = literal.values[0];
      else if (literal.k === "undef") literalValue = undefined;
      else if (literal.k === "null") literalValue = null;
      else continue;
      if (subject.typeofPath && typeof literalValue === "string") {
        result.then.push({ path: subject.typeofPath, op: "typeof", value: literalValue });
        break;
      }
      if (subject.path) {
        const refinement = { path: subject.path, op: "eq", value: literalValue, loose };
        result.then.push(refinement);
        result.else.push(negate(refinement));
        const own = strip(subject);
        if (own.k === "enum" && subject.path.length === 2) claim($, site, { what: "tag", values: own.values });
        break;
      }
    }
    if (negated) return { k: "bool", then: result.else, else: result.then };
    return result;
  },

  and($, E, leftFn, rightFn) {
    const left = leftFn(E);
    const inner = clone(E);
    refine(inner, refinementsOf(left, "then"));
    const right = rightFn(inner);
    if (strip(left).k === "bool" || strip(left).k === "enum") {
      return { k: "bool", then: [...refinementsOf(left, "then"), ...refinementsOf(right, "then")], else: [] };
    }
    return join(left, right);
  },

  or($, E, leftFn, rightFn) {
    const left = leftFn(E);
    const inner = clone(E);
    refine(inner, refinementsOf(left, "else"));
    const right = rightFn(inner);
    if (strip(left).k === "bool" || strip(left).k === "enum") {
      return { k: "bool", then: [], else: [...refinementsOf(left, "else"), ...refinementsOf(right, "else")] };
    }
    return join(base(strip(left)), right);
  },

  nullish($, E, leftFn, rightFn) {
    const left = strip(leftFn(E));
    const right = rightFn(E);
    if (left.k === "undef" || left.k === "null") return right;
    return left.k === "opt" ? join(left.of, right) : left;
  },

  nonNull(value) {
    const own = strip(value);
    return own.k === "opt" ? own.of : value;
  },

  cond($, E, condition, whenTrue, whenFalse) {
    const test = condition(E);
    const left = clone(E);
    const right = clone(E);
    refine(left, refinementsOf(test, "then"));
    refine(right, refinementsOf(test, "else"));
    const value = join(left.dead ? undefined : whenTrue(left), right.dead ? undefined : whenFalse(right)) ?? dyn("unreachable");
    assignEnv(E, joinEnvs($.R, [left, right]));
    return value;
  },

  cast($, E, value, site, text, annotation) {
    if ($.R.options.trustCasts) {
      // the unsound choice, for the harness to catch: believe the cast
      const template = toFact(runType($.R, () => annotation(typeParametersOf($))), $.tvars);
      const trusted = fromTemplate($, E, template, `${site}@${$.key}`, "constructed");
      for (const cell of cellsOf(trusted)) E.proof.set(cell.id, "constructed");
      return trusted;
    }
    escape($.R, strip(value));
    claim($, site, { what: "cast", key: text });
    const template = toFact(runType($.R, () => annotation(typeParametersOf($))), $.tvars);
    if (template.k === "trec" || template.k === "tsum" || template.k === "tarr") {
      hint($.R, site, `\`as ${text}\` is not a fact. Annotate the variable instead (\`const x: ${text} = ...\`): one shallow check here, slots after it.`);
    } else {
      hint($.R, site, `\`as ${text}\` lets what it casts escape: its layout is checked again before its next read.`);
    }
    return dyn(`as ${text}`);
  },

  construct($, E, callee, args, site) {
    const target = strip(callee);
    if (target.k === "global") return dyn(`new ${target.name}`, true);
    return foreignCall($, E, target, args, site);
  },

  lambda(E, names, body) {
    return { k: "lambda", id: ++varIDs, names, body };
  },

  call($, E, callee, args, site) {
    const target = strip(callee);
    if (target.k === "global") {
      claim($, site, { what: "builtin", key: target.name });
      if (target.name === "Number") return num;
      if (target.name === "String") return str;
      if (target.name === "Boolean") return bool;
      return dyn(target.name, true);
    }
    return callValue($, E, target, args, site);
  },

  method($, E, receiver, name, args, site) {
    const target = resolve(strip(receiver));
    if (target.k === "global") {
      claim($, site, { what: "builtin", key: `${target.name}.${name}` });
      if (target.name === "Math" && MATH.has(name)) return num;
      if (target.name === "JSON" && name === "parse") return dyn("JSON.parse", true);
      if (target.name === "JSON" && name === "stringify") {
        if (args.some((arg) => strip(arg).k === "dyn" && !strip(arg).pure)) foreignEffect($, E, "toJSON");
        return str;
      }
      if (target.name === "Object" && name === "keys") {
        const cell = makeCell($.R, `${site}@${$.key}`, { kind: "arr", elem: str, origin: "literal", initial: "constructed" });
        E.proof.set(cell.id, "constructed");
        return { k: "arr", cells: [cell] };
      }
      if (target.name === "Array" && name === "isArray") return bool;
      if (target.name === "Date" && name === "now") return num;
      if (target.name === "console") return undef;
      return dyn(`${target.name}.${name}`, true);
    }
    if (target.k === "arr") {
      claim($, site, { what: "builtin", key: `Array.prototype.${name}` });
      const element = () => fetchElement($, E, target, site);
      const callback = (index = 0) => strip(args[index] ?? dyn("no callback"));
      const apply = (fn, values) => (fn.k === "lambda" || fn.k === "pfn" ? callValue($, E, fn, values, site) : foreignCall($, E, fn, values, site));
      const fresh = (elem) => {
        const cell = makeCell($.R, `${site}@${$.key}`, { kind: "arr", elem, origin: "literal", initial: "constructed" });
        E.proof.set(cell.id, "constructed");
        return { k: "arr", cells: [cell] };
      };
      switch (name) {
        case "map": return fresh(apply(callback(), [element(), num]));
        case "filter": apply(callback(), [element(), num]); return fresh(element());
        case "find": apply(callback(), [element(), num]); return opt(element(), { undefined: true });
        case "some": case "every": apply(callback(), [element(), num]); return bool;
        case "forEach": apply(callback(), [element(), num]); return undef;
        case "reduce": {
          let accumulator = args.length > 1 ? strip(args[1]) : element();
          for (let round = 0; round < 6; round++) {
            const next = join(accumulator, apply(callback(), [accumulator, element(), num]));
            if (keyOf(next) === keyOf(accumulator)) break;
            accumulator = next;
          }
          return accumulator;
        }
        case "sort": if (args[0]) apply(callback(), [element(), element()]); return target;
        case "push":
          for (const cell of target.cells) for (const arg of args) widenElem($.R, cell, arg);
          return num;
        case "includes": return bool;
        case "indexOf": return num;
        case "join": return str;
        case "slice": case "concat": return fresh(element());
        default: return dyn(`Array.prototype.${name}`);
      }
    }
    if (target.k === "str" || (target.k === "enum" && target.prim === "string")) {
      claim($, site, { what: "builtin", key: `String.prototype.${name}` });
      if (name === "split") {
        const cell = makeCell($.R, `${site}@${$.key}`, { kind: "arr", elem: str, origin: "literal", initial: "constructed" });
        E.proof.set(cell.id, "constructed");
        return { k: "arr", cells: [cell] };
      }
      return STRING_METHODS[name] ?? dyn(`String.prototype.${name}`);
    }
    if (target.k === "num" || (target.k === "enum" && target.prim === "number")) {
      claim($, site, { what: "builtin", key: `Number.prototype.${name}` });
      return name === "toFixed" || name === "toString" ? str : dyn(`Number.prototype.${name}`);
    }
    if (target.k === "ref") {
      let field;
      for (const cell of target.cells) field = join(field, cell.fields.get(name) ?? dyn("missing method"));
      if (field && field.k === "lambda") return callValue($, E, field, args, site);
    }
    // a method of a value P cannot see: foreign code
    return foreignCall($, E, { name: `.${name}()` }, [receiver, ...args], site);
  },

  ret($, E, value, site) {
    $.returns.push(strip(value));
    E.dead = true;
  },

  kill(E) {
    E.dead = true;
  },

  unsupported($, E, kind, site) {
    $.notes.push(`${site}: ${kind} is not interpreted; treated as foreign code`);
    foreignEffect($, E, kind);
  },

  if($, E, condition, whenTrue, whenFalse) {
    const test = condition(E);
    const left = clone(E);
    const right = clone(E);
    refine(left, refinementsOf(test, "then"));
    refine(right, refinementsOf(test, "else"));
    if (!left.dead) whenTrue(left);
    if (!right.dead) whenFalse(right);
    assignEnv(E, joinEnvs($.R, [left, right]));
  },

  switch($, E, discriminant, groups, site) {
    const value = discriminant(E);
    const own = strip(value);
    const caseValues = [];
    const frame = { breaks: [], continues: null };
    $.loops.push(frame);
    let fallthrough = null;
    const ends = [];
    const matched = [];
    for (const [tests, isDefault, body] of groups) {
      const literals = tests.map((test) => strip(test(clone(E))));
      const values = literals.flatMap((literal) => (literal.k === "enum" ? literal.values : []));
      caseValues.push(...values);
      let start = clone(E);
      if (value.path && !isDefault && values.length === literals.length) {
        const merged = values.map((literal) => {
          const branch = clone(E);
          refine(branch, [{ path: value.path, op: "eq", value: literal }]);
          return branch;
        });
        start = joinEnvs($.R, merged);
      }
      matched.push(...values);
      if (isDefault && value.path) {
        for (const literal of caseValues) refine(start, [{ path: value.path, op: "neq", value: literal }]);
      }
      if (fallthrough) start = joinEnvs($.R, [start, fallthrough]);
      if (!start.dead) body(start);
      fallthrough = start.dead ? null : start;
    }
    if (fallthrough) ends.push(fallthrough);
    if (!groups.some(([, isDefault]) => isDefault)) {
      const none = clone(E);
      if (value.path) for (const literal of caseValues) refine(none, [{ path: value.path, op: "neq", value: literal }]);
      ends.push(none);
    }
    $.loops.pop();
    assignEnv(E, joinEnvs($.R, [...ends, ...frame.breaks]));
    if (own.k === "enum" && value.path && value.path.length === 2) {
      claim($, site, { what: "dispatch", values: caseValues });
    }
  },

  brk($, E) {
    $.loops.at(-1).breaks.push(clone(E));
    E.dead = true;
  },

  cont($, E) {
    const frame = [...$.loops].reverse().find((candidate) => candidate.continues);
    frame.continues.push(clone(E));
    E.dead = true;
  },

  forOf($, E, iterable, name, body, site) {
    const source = strip(iterable(E));
    let element;
    if (source.k !== "arr") {
      if (source.k !== "str" && !(source.k === "dyn" && source.pure)) foreignEffect($, E, "iterator");
    }
    loop($, E, (state) => {
      const element = source.k === "arr" ? fetchElement($, state, source, site) : source.k === "str" ? str : dyn("element of a dynamic value");
      state.vars.set(name, element);
      return { then: [], else: [] };
    }, body, () => {});
  },

  loop($, E, condition, body, increment) {
    loop($, E, (state) => {
      const test = condition(state);
      return { then: refinementsOf(test, "then"), else: refinementsOf(test, "else") };
    }, body, increment);
  },
};

function refinementsOf(value, side) {
  return (value && value[side]) || (side === "then" && value?.path ? [{ path: value.path, op: "truthy" }] : []);
}

// A loop runs its body until the environment at its head stops changing;
// facts from every round are joined, so they hold for the last.
function loop($, E, head, body, increment) {
  const frame = { breaks: [], continues: [] };
  $.loops.push(frame);
  let entry = clone(E);
  let exits = [];
  for (let round = 0; round < 8; round++) {
    const state = clone(entry);
    const test = head(state);
    const exit = clone(state);
    refine(exit, test.else);
    exits = [exit];
    refine(state, test.then);
    frame.breaks = [];
    frame.continues = [];
    if (!state.dead) body(state);
    const back = joinEnvs($.R, [state, ...frame.continues]);
    if (!back.dead) increment(back);
    const next = joinEnvs($.R, [entry, back]);
    for (const name of entry.vars.keys()) if (!next.vars.has(name)) next.vars.set(name, entry.vars.get(name));
    if (sameEnv(next, entry)) break;
    entry = next;
    if (round === 6) {
      for (const [variable, value] of entry.vars) if (keyOf(value) !== keyOf(E.vars.get(variable))) entry.vars.set(variable, dyn("widened"));
    }
  }
  $.loops.pop();
  const out = joinEnvs($.R, [...exits, ...frame.breaks]);
  assignEnv(E, out.dead ? { ...entry, dead: false } : out);
}

// ---------------------------------------------------------------- the program and its analysis

export function program() {
  const definitions = new Map();
  return { ...A, definitions, define(name, meta, body) { definitions.set(name, { name, ...meta, body }); } };
}

// Runs P_t: every exported function once as an entry (its arguments from
// outside P), the rest as their callers instantiate them. Cells only weaken,
// so passes repeat until none changes: the facts of the last pass hold for
// every pass's flows.
export function analyze(P, options = {}) {
  const R = {
    definitions: P.definitions, cells: new Map(), options: { fuel: 20000, ...options }, changed: true,
  };
  let passes = 0;
  while (R.changed && passes < 10) {
    R.changed = false;
    R.insts = new Map();
    R.copies = new Map();
    R.hints = new Map();
    R.dynReads = new Map();
    R.readsByLayout = new Map();
    R.counts = { typeLevel: 0, fuel: 0, fuelExhausted: 0, foreignCalls: 0 };
    for (const definition of R.definitions.values()) {
      if (!definition.exported) continue;
      instantiate(R, definition, definition.params.map(() => outside), env(), definition.site);
    }
    passes += 1;
  }
  R.passes = passes;
  for (const $ of R.insts.values()) {
    for (const param of $.params) {
      const value = resolve(param.value);
      if (!param.annotated && $.entry && param.value.k === "var" && value && value.k !== "var") {
        hint(R, param.site, `\`${param.name}\` of \`${$.definition.name}\` is used as ${describe(value)}: annotate it, and its reads become slots after one check at entry.`);
      }
    }
  }
  for (const read of R.dynReads.values()) {
    hint(R, read.site, `\`${read.name}\` comes from outside P and is read ${read.count} time(s): annotate it where it enters, for one shallow check and slots after it.`);
  }
  return R;
}
