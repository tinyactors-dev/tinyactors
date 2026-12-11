// Runs tsc over test/types/tsconfig.json to verify index.d.ts covers ".", "./node", and "./wasm".
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const tsc = process.argv[2];
if (!tsc) {
  console.error('usage: node tools/typecheck.mjs <path-to-tsc>');
  process.exit(1);
}
const tsconfig = fileURLToPath(new URL('../test/types/tsconfig.json', import.meta.url));
execFileSync(tsc, ['--project', tsconfig, '--noEmit'], { stdio: 'inherit' });
console.log('lint: tsc: index.d.ts typechecks against test/types/check.ts (., ./node, ./wasm)');
