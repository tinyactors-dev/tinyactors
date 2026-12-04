// P → P_t: a TypeScript program's types and functions written out as
// JavaScript. Type-level code becomes calls of T (t.mjs); each function's
// body becomes a function that interprets it over types (analysis.mjs's A),
// so that running P_t is checking P. TypeScript's package is used as a
// parser only: no checker is created here.

import ts from "typescript";

const K = ts.SyntaxKind;

export function parse(fileName, text) {
  return ts.createSourceFile(fileName, text, ts.ScriptTarget.Latest, true, ts.ScriptKind.TS);
}

export function siteOf(node) {
  const file = node.getSourceFile();
  const { line, character } = file.getLineAndCharacterOfPosition(node.getStart(file));
  return `${line + 1}:${character + 1}`;
}

const js = (value) => JSON.stringify(value);

// Generates P_t for one source file. `aliases` names the type aliases
// already generated elsewhere (the prelude), which P_t imports.
export function generate(file, { preludeAliases = [], isPrelude = false } = {}) {
  const out = [];
  const aliasNames = new Set(preludeAliases);
  const functions = new Map(); // name -> declaration
  const imports = new Map(); // local name -> module
  const probes = [];
  let fresh = 0;
  const unique = (base) => `${base}${++fresh}`;

  for (const statement of file.statements) {
    if (ts.isTypeAliasDeclaration(statement) || ts.isInterfaceDeclaration(statement)) {
      aliasNames.add(statement.name.text);
    } else if (ts.isFunctionDeclaration(statement) && statement.name && statement.body) {
      functions.set(statement.name.text, statement);
    } else if (ts.isImportDeclaration(statement) && !statement.importClause?.isTypeOnly) {
      const bindings = statement.importClause?.namedBindings;
      if (bindings && ts.isNamedImports(bindings)) {
        for (const element of bindings.elements) {
          if (!element.isTypeOnly) imports.set(element.name.text, statement.moduleSpecifier.text);
        }
      }
    }
  }

  // ------------------------------------------------------------ type-level code

  // scope: name -> { expr, kind: "param" | "infer", constraint? }
  function type(node, scope) {
    if (!node) return "T.unknown";
    switch (node.kind) {
      case K.NumberKeyword: return "T.number";
      case K.StringKeyword: return "T.string";
      case K.BooleanKeyword: return "T.boolean";
      case K.BigIntKeyword: return "T.bigint";
      case K.UndefinedKeyword: return "T.undefined";
      case K.VoidKeyword: return "T.void";
      case K.NeverKeyword: return "T.never";
      case K.UnknownKeyword: return "T.unknown";
      case K.AnyKeyword: return "T.any";
      case K.SymbolKeyword: return "T.symbol";
      case K.NullKeyword: return "T.null";
      case K.ObjectKeyword: return "T.dyn";
      case K.LiteralType: {
        const literal = node.literal;
        if (literal.kind === K.NullKeyword) return "T.null";
        if (literal.kind === K.TrueKeyword) return "T.lit(true)";
        if (literal.kind === K.FalseKeyword) return "T.lit(false)";
        if (ts.isStringLiteral(literal) || ts.isNoSubstitutionTemplateLiteral(literal)) return `T.lit(${js(literal.text)})`;
        if (ts.isNumericLiteral(literal)) return `T.lit(${Number(literal.text)})`;
        if (ts.isPrefixUnaryExpression(literal) && ts.isNumericLiteral(literal.operand)) {
          return `T.lit(${-Number(literal.operand.text)})`;
        }
        return "T.dyn";
      }
      case K.ParenthesizedType: return type(node.type, scope);
      case K.UnionType: return `T.union(${node.types.map((member) => type(member, scope)).join(", ")})`;
      case K.IntersectionType:
        return node.types.map((member) => type(member, scope)).reduce((left, right) => `T.intersect(${left}, ${right})`);
      case K.ArrayType: return `T.array(${type(node.elementType, scope)})`;
      case K.TypeOperator:
        if (node.operator === K.KeyOfKeyword) return `T.keyof(${type(node.type, scope)})`;
        return type(node.type, scope); // readonly
      case K.IndexedAccessType: return `T.index(${type(node.objectType, scope)}, ${type(node.indexType, scope)})`;
      case K.TupleType:
        return `T.tuple([${node.elements
          .map((element) => {
            if (element.kind === K.RestType) return `{ type: ${type(element.type, scope)}, spread: true }`;
            if (element.kind === K.NamedTupleMember) {
              return `{ type: ${type(element.type, scope)}, spread: ${!!element.dotDotDotToken} }`;
            }
            return `{ type: ${type(element, scope)}, spread: false }`;
          })
          .join(", ")}])`;
      case K.TypeLiteral: return `T.object([${members(node.members, scope).join(", ")}])`;
      case K.FunctionType: {
        const params = [];
        let rest = "null";
        for (const parameter of node.parameters) {
          if (parameter.dotDotDotToken) rest = type(parameter.type, scope);
          else params.push(type(parameter.type, scope));
        }
        return `T.fn([${params.join(", ")}], ${type(node.type, scope)}, ${rest})`;
      }
      case K.TemplateLiteralType: {
        const parts = [js(node.head.text)];
        for (const span of node.templateSpans) parts.push(type(span.type, scope), js(span.literal.text));
        return `T.template([${parts.join(", ")}])`;
      }
      case K.InferType: return `T.infer(${js(node.typeParameter.name.text)})`;
      case K.ConditionalType: return conditional(node, scope);
      case K.MappedType: return mapped(node, scope);
      case K.TypeReference: return reference(node, scope);
      case K.TypeQuery: return "T.dyn /* typeof */";
      default:
        return `T.dyn /* ${K[node.kind]} */`;
    }
  }

  function members(list, scope) {
    const fields = [];
    for (const member of list) {
      if (ts.isPropertySignature(member) && member.name && (ts.isIdentifier(member.name) || ts.isStringLiteral(member.name))) {
        fields.push(`{ name: ${js(member.name.text)}, type: ${type(member.type, scope)}, optional: ${!!member.questionToken} }`);
      } else if (ts.isMethodSignature(member) && ts.isIdentifier(member.name)) {
        const params = member.parameters.map((parameter) => type(parameter.type, scope));
        fields.push(`{ name: ${js(member.name.text)}, type: T.fn([${params.join(", ")}], ${type(member.type, scope)}), optional: false }`);
      }
    }
    return fields;
  }

  function reference(node, scope) {
    const name = ts.isIdentifier(node.typeName) ? node.typeName.text : node.typeName.getText();
    const args = (node.typeArguments ?? []).map((argument) => type(argument, scope));
    if (scope.has(name)) return scope.get(name).expr;
    if (name === "Array" || name === "ReadonlyArray") return `T.array(${args[0] ?? "T.unknown"})`;
    if (aliasNames.has(name)) return `$t_${name}(${args.join(", ")})`;
    return `T.dyn /* ${name} */`;
  }

  function conditional(node, scope) {
    const check = node.checkType;
    const checkName = ts.isTypeReferenceNode(check) && ts.isIdentifier(check.typeName) ? check.typeName.text : null;
    const distributive = checkName !== null && scope.get(checkName)?.kind === "param" && !check.typeArguments;
    const member = unique("$c");
    const bindings = unique("$m");
    const inner = new Map(scope);
    if (distributive) inner.set(checkName, { expr: member, kind: "member" });
    const inferred = [];
    collectInfers(node.extendsType, inferred);
    const trueScope = new Map(inner);
    for (const name of inferred) trueScope.set(name, { expr: `${bindings}[${js(name)}]`, kind: "infer" });
    const body = `T.cond(${distributive ? member : type(check, scope)}, ${type(node.extendsType, inner)}, (${bindings}) => ${type(node.trueType, trueScope)}, () => ${type(node.falseType, inner)})`;
    return distributive ? `T.distribute(${scope.get(checkName).expr}, (${member}) => ${body})` : body;
  }

  function collectInfers(node, names) {
    if (node.kind === K.InferType) names.push(node.typeParameter.name.text);
    ts.forEachChild(node, (child) => collectInfers(child, names));
  }

  function mapped(node, scope) {
    const parameter = node.typeParameter;
    const key = unique("$k");
    const keys = type(parameter.constraint, scope);
    // homomorphic: `K in keyof O`, or `K in P` where P extends keyof O
    let source = "null";
    const constraint = parameter.constraint;
    if (constraint && ts.isTypeOperatorNode(constraint) && constraint.operator === K.KeyOfKeyword) {
      source = type(constraint.type, scope);
    } else if (constraint && ts.isTypeReferenceNode(constraint) && ts.isIdentifier(constraint.typeName)) {
      const bound = scope.get(constraint.typeName.text)?.constraint;
      if (bound && ts.isTypeOperatorNode(bound) && bound.operator === K.KeyOfKeyword) source = type(bound.type, scope);
    }
    const inner = new Map(scope);
    inner.set(parameter.name.text, { expr: key, kind: "key" });
    let optional = "undefined";
    if (node.questionToken) optional = node.questionToken.kind === K.MinusToken ? "false" : "true";
    const as = node.nameType ? `, as: ${type(node.nameType, inner)}` : "";
    return `T.mapped(${source}, ${keys}, (${key}) => ({ type: ${type(node.type, inner)}, optional: ${optional}${as} }))`;
  }

  function typeParameterScope(parameters, base = new Map()) {
    const scope = new Map(base);
    for (const parameter of parameters ?? []) {
      scope.set(parameter.name.text, {
        expr: `$p_${parameter.name.text}`,
        kind: "param",
        constraint: parameter.constraint,
      });
    }
    return scope;
  }

  for (const statement of file.statements) {
    if (ts.isTypeAliasDeclaration(statement) || ts.isInterfaceDeclaration(statement)) {
      const name = statement.name.text;
      const parameters = statement.typeParameters ?? [];
      const scope = typeParameterScope(parameters);
      let body;
      if (ts.isTypeAliasDeclaration(statement)) body = type(statement.type, scope);
      else {
        const bases = (statement.heritageClauses ?? []).flatMap((clause) =>
          clause.types.map((base) => `...(${reference({ typeName: base.expression, typeArguments: base.typeArguments }, scope)}).fields`),
        );
        body = `T.object([${[...bases, ...members(statement.members, scope)].join(", ")}])`;
      }
      const defaults = parameters.map((parameter) =>
        parameter.default ? `() => ${type(parameter.default, new Map())}` : "null",
      );
      out.push(`// ${statement.getText().split("\n")[0]}${statement.getText().includes("\n") ? " ..." : ""}`);
      out.push(
        `export const $t_${name} = T.alias(${js(name)}, ${js(parameters.map((parameter) => parameter.name.text))}, (${parameters
          .map((parameter) => `$p_${parameter.name.text}`)
          .join(", ")}) => ${body}, [${defaults.join(", ")}]);`,
      );
      if (name.startsWith("Probe")) probes.push(name);
    }
  }

  if (isPrelude) {
    return { code: `import { T } from "../lib/t.mjs";\n\n${out.join("\n")}\n`, aliases: [...aliasNames] };
  }

  // ------------------------------------------------------------ functions: abstract interpretation over types

  // Annotation thunks take the type parameters as T.param values: `tp.V`.
  function annotation(node, typeParameters) {
    if (!node) return "null";
    const scope = new Map();
    for (const name of typeParameters) scope.set(name, { expr: `tp.${name}`, kind: "fnparam" });
    return `(tp) => ${type(node, scope)}`;
  }

  const builtinGlobals = new Set(["Math", "JSON", "Number", "String", "Object", "Array", "Date", "console", "Boolean"]);

  function expr(node, context) {
    const site = js(siteOf(node));
    switch (node.kind) {
      case K.NumericLiteral: return `A.num(${Number(node.text)})`;
      case K.StringLiteral:
      case K.NoSubstitutionTemplateLiteral: return `A.strLit(${js(node.text)})`;
      case K.TrueKeyword: return "A.boolLit(true)";
      case K.FalseKeyword: return "A.boolLit(false)";
      case K.NullKeyword: return "A.nullValue()";
      case K.ParenthesizedExpression: return expr(node.expression, context);
      case K.Identifier: {
        const name = node.text;
        if (name === "undefined") return "A.undef()";
        if (context.locals.has(name)) return `A.get(E, ${js(name)})`;
        if (functions.has(name)) return `A.pfn(${js(name)})`;
        if (imports.has(name)) return `A.foreignRef(${js(name)}, ${js(imports.get(name))})`;
        if (builtinGlobals.has(name)) return `A.globalRef(${js(name)})`;
        return `A.get(E, ${js(name)})`;
      }
      case K.PropertyAccessExpression:
        return `A.read($, E, ${expr(node.expression, context)}, ${js(node.name.text)}, ${site}, ${!!node.questionDotToken})`;
      case K.ElementAccessExpression:
        return `A.elem($, E, ${expr(node.expression, context)}, ${expr(node.argumentExpression, context)}, ${site})`;
      case K.CallExpression: {
        const args = `[${node.arguments.map((argument) => expr(argument, context)).join(", ")}]`;
        if (ts.isPropertyAccessExpression(node.expression)) {
          return `A.method($, E, ${expr(node.expression.expression, context)}, ${js(node.expression.name.text)}, ${args}, ${site})`;
        }
        return `A.call($, E, ${expr(node.expression, context)}, ${args}, ${site})`;
      }
      case K.ArrowFunction:
      case K.FunctionExpression: {
        const inner = { locals: new Set(context.locals), typeParameters: context.typeParameters };
        const names = node.parameters.map((parameter) => (ts.isIdentifier(parameter.name) ? parameter.name.text : "_"));
        for (const name of names) inner.locals.add(name);
        const body = ts.isBlock(node.body)
          ? block(node.body.statements, inner)
          : `return A.ret($, E, ${expr(node.body, inner)}, ${js(siteOf(node.body))});`;
        return `A.lambda(E, ${js(names)}, ($, E) => {\n${body}\n})`;
      }
      case K.ObjectLiteralExpression: {
        const entries = node.properties.map((property) => {
          if (ts.isPropertyAssignment(property)) return `[${js(property.name.getText().replace(/^["']|["']$/g, ""))}, ${expr(property.initializer, context)}]`;
          if (ts.isShorthandPropertyAssignment(property)) return `[${js(property.name.text)}, A.get(E, ${js(property.name.text)})]`;
          if (ts.isSpreadAssignment(property)) return `["...", ${expr(property.expression, context)}]`;
          return `["?", A.dyn("method")]`;
        });
        return `A.obj($, E, [${entries.join(", ")}], ${site})`;
      }
      case K.ArrayLiteralExpression:
        return `A.arr($, E, [${node.elements
          .map((element) => (ts.isSpreadElement(element) ? `A.spread(${expr(element.expression, context)})` : expr(element, context)))
          .join(", ")}], ${site})`;
      case K.TemplateExpression:
        return `A.template([${node.templateSpans.map((span) => expr(span.expression, context)).join(", ")}])`;
      case K.ConditionalExpression:
        return `A.cond($, E, (E) => ${expr(node.condition, context)}, (E) => ${expr(node.whenTrue, context)}, (E) => ${expr(node.whenFalse, context)})`;
      case K.AsExpression:
      case K.TypeAssertionExpression: {
        if (ts.isTypeReferenceNode(node.type) && node.type.typeName.getText() === "const") return expr(node.expression, context);
        return `A.cast($, E, ${expr(node.expression, context)}, ${site}, ${js(node.type.getText())}, ${annotation(node.type, context.typeParameters ?? [])})`;
      }
      case K.SatisfiesExpression: return expr(node.expression, context);
      case K.NonNullExpression: return `A.nonNull(${expr(node.expression, context)})`;
      case K.TypeOfExpression: return `A.typeOf(${expr(node.expression, context)})`;
      case K.PrefixUnaryExpression: {
        const operand = expr(node.operand, context);
        if (node.operator === K.ExclamationToken) return `A.not(${operand})`;
        if (node.operator === K.MinusToken || node.operator === K.PlusToken) return `A.op("neg", ${operand}, A.num(0))`;
        if (node.operator === K.PlusPlusToken || node.operator === K.MinusMinusToken) return update(node.operand, context);
        return `A.dyn("unary")`;
      }
      case K.PostfixUnaryExpression: return update(node.operand, context);
      case K.BinaryExpression: return binary(node, context, site);
      case K.NewExpression: return `A.construct($, E, ${expr(node.expression, context)}, [${(node.arguments ?? []).map((argument) => expr(argument, context)).join(", ")}], ${site})`;
      case K.AwaitExpression: return `A.dyn("await")`;
      default:
        return `A.dyn(${js(K[node.kind])})`;
    }
  }

  function update(target, context) {
    if (ts.isIdentifier(target)) return `A.assign($, E, ${js(target.text)}, A.op("+", A.get(E, ${js(target.text)}), A.num(1)))`;
    return `A.dyn("update")`;
  }

  const arithmetic = new Map([
    [K.PlusToken, "+"], [K.MinusToken, "-"], [K.AsteriskToken, "*"], [K.SlashToken, "/"], [K.PercentToken, "%"],
    [K.AsteriskAsteriskToken, "**"],
  ]);
  const compound = new Map([
    [K.PlusEqualsToken, "+"], [K.MinusEqualsToken, "-"], [K.AsteriskEqualsToken, "*"], [K.SlashEqualsToken, "/"],
  ]);

  function binary(node, context, site) {
    const operator = node.operatorToken.kind;
    const left = () => expr(node.left, context);
    const right = () => expr(node.right, context);
    if (operator === K.EqualsToken || compound.has(operator)) {
      const value = compound.has(operator) ? `A.op(${js(compound.get(operator))}, ${left()}, ${right()})` : right();
      if (ts.isIdentifier(node.left)) return `A.assign($, E, ${js(node.left.text)}, ${value})`;
      if (ts.isPropertyAccessExpression(node.left)) {
        return `A.write($, E, ${expr(node.left.expression, context)}, ${js(node.left.name.text)}, ${value}, ${js(siteOf(node.left))})`;
      }
      return `A.writeAny($, E, ${expr(node.left.expression ?? node.left, context)}, ${value})`;
    }
    if (operator === K.AmpersandAmpersandToken) return `A.and($, E, (E) => ${left()}, (E) => ${right()})`;
    if (operator === K.BarBarToken) return `A.or($, E, (E) => ${left()}, (E) => ${right()})`;
    if (operator === K.QuestionQuestionToken) return `A.nullish($, E, (E) => ${left()}, (E) => ${right()})`;
    if ([K.EqualsEqualsEqualsToken, K.EqualsEqualsToken].includes(operator)) return `A.eq($, ${left()}, ${right()}, false, ${site}, ${operator === K.EqualsEqualsToken})`;
    if ([K.ExclamationEqualsEqualsToken, K.ExclamationEqualsToken].includes(operator)) return `A.eq($, ${left()}, ${right()}, true, ${site}, ${operator === K.ExclamationEqualsToken})`;
    if ([K.LessThanToken, K.GreaterThanToken, K.LessThanEqualsToken, K.GreaterThanEqualsToken].includes(operator)) {
      return `A.compare(${left()}, ${right()})`;
    }
    if (arithmetic.has(operator)) return `A.op(${js(arithmetic.get(operator))}, ${left()}, ${right()})`;
    return `A.dyn(${js(K[operator])})`;
  }

  function block(statements, context) {
    return statements.map((statement) => stmt(statement, context)).join("\n");
  }

  function stmt(node, context) {
    switch (node.kind) {
      case K.VariableStatement:
        return node.declarationList.declarations
          .map((declaration) => {
            const isConst = (node.declarationList.flags & ts.NodeFlags.Const) !== 0;
            const init = declaration.initializer ? expr(declaration.initializer, context) : "A.undef()";
            const site = js(siteOf(declaration));
            if (ts.isIdentifier(declaration.name)) {
              context.locals.add(declaration.name.text);
              return `A.let($, E, ${js(declaration.name.text)}, ${init}, ${annotation(declaration.type, context.typeParameters ?? [])}, ${site}, ${isConst});`;
            }
            if (ts.isObjectBindingPattern(declaration.name)) {
              const holder = unique("$d");
              const lines = [`const ${holder} = ${init};`];
              for (const element of declaration.name.elements) {
                const local = element.name.getText();
                const key = element.propertyName ? element.propertyName.getText() : local;
                context.locals.add(local);
                lines.push(`A.let($, E, ${js(local)}, A.read($, E, ${holder}, ${js(key)}, ${js(siteOf(element))}, false), null, ${js(siteOf(element))}, ${isConst});`);
              }
              return lines.join("\n");
            }
            return `/* unsupported binding */`;
          })
          .join("\n");
      case K.ExpressionStatement: return `${expr(node.expression, context)};`;
      case K.ReturnStatement:
        return `A.ret($, E, ${node.expression ? expr(node.expression, context) : "A.undef()"}, ${js(siteOf(node))}); return;`;
      case K.IfStatement:
        return `A.if($, E, (E) => ${expr(node.expression, context)}, (E) => {\n${stmt(node.thenStatement, context)}\n}, (E) => {\n${node.elseStatement ? stmt(node.elseStatement, context) : ""}\n});\nif (E.dead) return;`;
      case K.Block: return block(node.statements, context);
      case K.SwitchStatement: {
        const groups = [];
        let pending = [];
        let hasDefault = false;
        for (const clause of node.caseBlock.clauses) {
          if (ts.isDefaultClause(clause)) hasDefault = true;
          else pending.push(`(E) => ${expr(clause.expression, context)}`);
          if (clause.statements.length > 0 || ts.isDefaultClause(clause)) {
            groups.push(`[[${pending.join(", ")}], ${ts.isDefaultClause(clause)}, (E) => {\n${block(clause.statements, context)}\n}]`);
            pending = [];
          }
        }
        return `A.switch($, E, (E) => ${expr(node.expression, context)}, [\n${groups.join(",\n")}\n], ${js(siteOf(node))});\nif (E.dead) return;`;
      }
      case K.ForOfStatement: {
        const declaration = node.initializer.declarations?.[0];
        const name = declaration && ts.isIdentifier(declaration.name) ? declaration.name.text : "_";
        context.locals.add(name);
        return `A.forOf($, E, (E) => ${expr(node.expression, context)}, ${js(name)}, (E) => {\n${stmt(node.statement, context)}\n}, ${js(siteOf(node))});\nif (E.dead) return;`;
      }
      case K.ForStatement: {
        let init = "";
        if (node.initializer && ts.isVariableDeclarationList(node.initializer)) {
          init = node.initializer.declarations
            .map((declaration) => {
              context.locals.add(declaration.name.text);
              const value = declaration.initializer ? expr(declaration.initializer, context) : "A.undef()";
              return `A.let($, E, ${js(declaration.name.text)}, ${value}, null, ${js(siteOf(declaration))}, false);`;
            })
            .join("\n");
        } else if (node.initializer) init = `${expr(node.initializer, context)};`;
        return `${init}\nA.loop($, E, (E) => ${node.condition ? expr(node.condition, context) : "A.boolLit(true)"}, (E) => {\n${stmt(node.statement, context)}\n}, (E) => { ${node.incrementor ? expr(node.incrementor, context) : ""}; });\nif (E.dead) return;`;
      }
      case K.WhileStatement:
        return `A.loop($, E, (E) => ${expr(node.expression, context)}, (E) => {\n${stmt(node.statement, context)}\n}, (E) => {});\nif (E.dead) return;`;
      case K.BreakStatement: return "A.brk($, E); return;";
      case K.ContinueStatement: return "A.cont($, E); return;";
      case K.ThrowStatement: return `${expr(node.expression, context)}; A.kill(E); return;`;
      case K.EmptyStatement: return "";
      default:
        return `A.unsupported($, E, ${js(K[node.kind])}, ${js(siteOf(node))});`;
    }
  }

  const functionTable = [];
  for (const [name, declaration] of functions) {
    const typeParameters = (declaration.typeParameters ?? []).map((parameter) => parameter.name.text);
    const params = declaration.parameters.map((parameter) => ({
      name: ts.isIdentifier(parameter.name) ? parameter.name.text : "_",
      rest: !!parameter.dotDotDotToken,
      annotated: !!parameter.type,
      site: siteOf(parameter),
      type: annotation(parameter.type, typeParameters),
      text: parameter.type ? parameter.type.getText() : null,
    }));
    const context = { locals: new Set(params.map((param) => param.name)), typeParameters };
    const exported = !!declaration.modifiers?.some((modifier) => modifier.kind === K.ExportKeyword);
    functionTable.push({ name, exported, params, typeParameters });
    out.push(`// function ${name}(${params.map((param) => param.name + (param.text ? `: ${param.text}` : "")).join(", ")})`);
    out.push(
      `A.define(${js(name)}, { exported: ${exported}, site: ${js(siteOf(declaration))}, typeParameters: ${js(typeParameters)}, params: [${params
        .map((param) => `{ name: ${js(param.name)}, rest: ${param.rest}, site: ${js(param.site)}, text: ${js(param.text)}, type: ${param.type} }`)
        .join(", ")}], returns: ${annotation(declaration.type, typeParameters)} }, ($, E) => {\n${block(declaration.body.statements, context)}\n});`,
    );
  }

  const header = [
    `// P_t for ${file.fileName}: generated by gen.mjs; do not edit.`,
    `import { T } from "../lib/t.mjs";`,
    `import { ${preludeAliases.map((name) => `$t_${name}`).join(", ")} } from "./prelude.pt.mjs";`,
    `export const A = (await import("../lib/analysis.mjs")).program();`,
    "",
  ];
  const footer = [
    "",
    `export const probes = { ${probes.map((name) => `${name}: $t_${name}`).join(", ")} };`,
    "",
  ];
  return {
    code: [...header, ...out, ...footer].join("\n"),
    probes,
    functions: functionTable,
    imports: Object.fromEntries(imports),
  };
}
