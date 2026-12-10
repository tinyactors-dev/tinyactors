import { marked } from "marked";

const doc = `# Release Notes

Tinyscript compiles **strict JavaScript** and _erasable TypeScript_ into:

1. Portable zero-JIT C11 register bytecode (~1 KB idle sessions)
2. Standalone WebAssembly (\`--target wasm\`)

| Engine | Cold start | Memory |
| --- | ---: | ---: |
| tinyscript | 0.2 ms | ~1 KB |
| quickjs-wasi | 12 ms | 2 MB |

> Every host call crosses one CBOR message buffer.

\`\`\`ts
export function price(qty: number, cents: number) {
  return qty * cents;
}
\`\`\`
`;

export function main() {
  let len = 0;
  for (let i = 0; i < 25; i++) {
    const html = marked.parse(doc);
    len += html.length;
  }
  return len;
}
