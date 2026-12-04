// tsc as the oracle for the type-level half: it checks the samples, and its
// answer for each Probe alias is read into T, so the comparison is between
// types, not between how two printers order a union.

import ts from "typescript";
import { T } from "./t.mjs";

export const compilerOptions = {
  strict: true,
  noImplicitAny: false,
  noEmit: true,
  target: ts.ScriptTarget.ES2022,
  module: ts.ModuleKind.ESNext,
  moduleResolution: ts.ModuleResolutionKind.Bundler,
  allowJs: false,
  skipLibCheck: true,
};

export function oracle(fileNames) {
  const program = ts.createProgram(fileNames, compilerOptions);
  const checker = program.getTypeChecker();
  const diagnostics = ts.getPreEmitDiagnostics(program).map((diagnostic) => {
    const where = diagnostic.file
      ? `${diagnostic.file.fileName.split("/").pop()}:${diagnostic.file.getLineAndCharacterOfPosition(diagnostic.start).line + 1}`
      : "";
    return `${where} TS${diagnostic.code}: ${ts.flattenDiagnosticMessageText(diagnostic.messageText, "\n")}`;
  });
  const probe = (fileName, name) => {
    const file = program.getSourceFile(fileName);
    const declaration = file.statements.find((statement) => ts.isTypeAliasDeclaration(statement) && statement.name.text === name);
    const type = checker.getTypeAtLocation(declaration.name);
    return { type: fromTsc(checker, type), text: checker.typeToString(type, undefined, ts.TypeFormatFlags.NoTruncation | ts.TypeFormatFlags.InTypeAlias) };
  };
  return { diagnostics, probe };
}

function fromTsc(checker, type, depth = 0) {
  const F = ts.TypeFlags;
  if (depth > 20) return T.dyn;
  const recur = (inner) => fromTsc(checker, inner, depth + 1);
  if (type.flags & F.Any) return T.any;
  if (type.flags & F.Unknown) return T.unknown;
  if (type.flags & F.Never) return T.never;
  if (type.flags & F.Number) return T.number;
  if (type.flags & F.String) return T.string;
  if (type.flags & F.Boolean) return T.boolean;
  if (type.flags & F.BigInt) return T.bigint;
  if (type.flags & F.Null) return T.null;
  if (type.flags & F.Undefined) return T.undefined;
  if (type.flags & F.Void) return T.void;
  if (type.flags & F.StringLiteral) return T.lit(type.value);
  if (type.flags & F.NumberLiteral) return T.lit(type.value);
  if (type.flags & F.BooleanLiteral) return T.lit(type.intrinsicName === "true");
  if (type.flags & F.Union) return T.union(...type.types.map(recur));
  if (type.flags & F.TemplateLiteral) {
    const parts = [type.texts[0]];
    type.types.forEach((inner, index) => parts.push(recur(inner), type.texts[index + 1]));
    return T.template(parts);
  }
  if (type.flags & F.Object) {
    if (checker.isTupleType(type)) {
      const flags = type.target.elementFlags;
      return T.tuple(checker.getTypeArguments(type).map((inner, index) => {
        const variable = !!(flags[index] & ts.ElementFlags.Variable);
        return { type: variable ? T.array(recur(inner)) : recur(inner), spread: variable };
      }));
    }
    if (checker.isArrayType(type)) return T.array(recur(checker.getTypeArguments(type)[0]));
    const properties = checker.getPropertiesOfType(type);
    const signatures = type.getCallSignatures();
    if (signatures.length === 1 && properties.length === 0) {
      const signature = signatures[0];
      const params = [];
      let rest = null;
      for (const parameter of signature.parameters) {
        const declaration = parameter.valueDeclaration;
        const parameterType = recur(checker.getTypeOfSymbol(parameter));
        if (declaration && ts.isParameter(declaration) && declaration.dotDotDotToken) rest = parameterType;
        else params.push(parameterType);
      }
      return T.fn(params, recur(signature.getReturnType()), rest);
    }
    return T.object(properties.map((property) => {
      const optional = !!(property.flags & ts.SymbolFlags.Optional);
      let propertyType = recur(checker.getTypeOfSymbol(property));
      if (optional && propertyType.kind === "union") propertyType = T.union(...propertyType.members.filter((member) => member !== T.undefined));
      return { name: property.name, type: propertyType, optional };
    }));
  }
  return T.dyn;
}
