// The image browser in Node.js: decodes each image beside it, as the page
// does, and prints its sections with their sizes, then what tinyscript.abi
// and tinyscript.functions say. Every byte of every section must belong to
// a field (the page draws them). Run: node main.mjs
import { readFileSync } from 'node:fs';
import { decode } from './image.mjs';

const images = ['checkout.wasm', 'bigint.wasm', 'deadline.wasm'];
let failed = false;
for (const file of images) {
  const { size, sections } = decode(new Uint8Array(readFileSync(new URL(file, import.meta.url))));
  console.log(`${file}: ${size} bytes, ${sections.length} regions`);
  for (const section of sections) {
    let at = section.start;
    for (const field of section.fields) {
      if (field.start !== at) { console.log(`  ${section.name}: bytes ${at} to ${field.start} belong to no field`); failed = true; }
      at = field.end;
    }
    if (section.fields.length && at !== section.end) { console.log(`  ${section.name}: its fields end at ${at}, the section at ${section.end}`); failed = true; }
    if (section.error) { console.log(`  ${section.name}: ${section.error}`); failed = true; }
    console.log(`  ${section.name.padEnd(28)} ${String(section.end - section.start).padStart(5)} bytes, ${section.fields.length} fields`);
  }
  for (const name of ['tinyscript.abi', 'tinyscript.functions']) {
    const section = sections.find((s) => s.name === name);
    for (const row of section?.rows ?? []) console.log(`  ${name}: ${row.join(' | ')}`);
  }
}
if (failed) process.exit(1);
