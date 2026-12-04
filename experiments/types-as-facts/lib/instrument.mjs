// P → P with its facts asserted: every read P_t proved a slot for, every
// check at an entry or a boundary, inserted where the compiler would put
// them. Running the result under Bun tests the facts against what P does.

import ts from "typescript";
import { pathToFileURL } from "node:url";
import { dirname, resolve } from "node:path";
import { siteOf } from "./gen.mjs";

const RUNTIME = new URL("./facts-runtime.mjs", import.meta.url).href;

export function instrument(file, claims, { assert = true } = {}) {
  const f = ts.factory;
  const directory = dirname(file.fileName);
  const literal = (value) => {
    const parsed = ts.parseJsonText("claim.json", JSON.stringify(value ?? null));
    return parsed.statements[0].expression;
  };
  const call = (name, args) => f.createCallExpression(f.createPropertyAccessExpression(f.createIdentifier("__f"), name), undefined, args);
  const lookup = (site, what, key) => claims.get(`${site}|${what}|${key ?? ""}`);

  const transformer = (context) => {
    const visit = (node) => {
      if (ts.isImportDeclaration(node) && ts.isStringLiteral(node.moduleSpecifier) && node.moduleSpecifier.text.startsWith(".")) {
        const target = pathToFileURL(resolve(directory, node.moduleSpecifier.text)).href;
        return f.updateImportDeclaration(node, node.modifiers, node.importClause, f.createStringLiteral(target), node.attributes);
      }
      if (assert && ts.isFunctionDeclaration(node) && node.body) {
        const checks = [];
        for (const parameter of node.parameters) {
          const entry = lookup(siteOf(parameter), "entry", parameter.name.getText());
          if (entry && entry.spec) {
            checks.push(f.createExpressionStatement(call("check", [f.createIdentifier(parameter.name.getText()), literal(entry.spec), f.createStringLiteral(siteOf(parameter))])));
          }
        }
        const visited = ts.visitEachChild(node, visit, context);
        return f.updateFunctionDeclaration(visited, visited.modifiers, visited.asteriskToken, visited.name, visited.typeParameters, visited.parameters, visited.type, f.updateBlock(visited.body, [...checks, ...visited.body.statements]));
      }
      if (assert && ts.isVariableDeclaration(node) && node.initializer && ts.isIdentifier(node.name)) {
        const boundary = lookup(siteOf(node), "boundary", node.name.text);
        if (boundary && boundary.spec) {
          const visited = ts.visitEachChild(node, visit, context);
          return f.updateVariableDeclaration(visited, visited.name, visited.exclamationToken, visited.type, call("check", [visited.initializer, literal(boundary.spec), f.createStringLiteral(siteOf(node))]));
        }
      }
      if (assert && ts.isPropertyAccessExpression(node) && !node.questionDotToken && !(node.flags & ts.NodeFlags.OptionalChain)) {
        const parent = node.parent;
        const isCallee = ts.isCallExpression(parent) && parent.expression === node;
        const isTarget = ts.isBinaryExpression(parent) && parent.left === node && parent.operatorToken.kind >= ts.SyntaxKind.FirstAssignment && parent.operatorToken.kind <= ts.SyntaxKind.LastAssignment;
        const isUpdate = ts.isPrefixUnaryExpression(parent) || ts.isPostfixUnaryExpression(parent);
        const site = siteOf(node);
        const claim = lookup(site, "read", node.name.text);
        if (!isCallee && !isTarget && !isUpdate && claim && ["proved", "checked", "recheck"].includes(claim.mode)) {
          let object = ts.visitNode(node.expression, visit);
          if (claim.mode === "recheck") object = call("check", [object, literal(claim.spec), f.createStringLiteral(site)]);
          return call("read", [object, f.createStringLiteral(node.name.text), literal({ mode: claim.mode, layouts: claim.layouts, value: claim.value }), f.createStringLiteral(site)]);
        }
      }
      return ts.visitEachChild(node, visit, context);
    };
    return (root) => ts.visitNode(root, visit);
  };

  const result = ts.transform(file, [transformer]);
  const printed = ts.createPrinter().printFile(result.transformed[0]);
  result.dispose();
  const source = assert ? `import * as __f from ${JSON.stringify(RUNTIME)};\n${printed}` : printed;
  return ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: false },
  }).outputText;
}
