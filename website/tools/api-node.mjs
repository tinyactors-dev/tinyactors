// The API reference of a TypeScript declaration file, as XML for
// render/site.xsl (mise/api.rb runs it on the index.d.ts of the
// @tinyactors/node the site pins): every exported class, function,
// interface, type and constant in the file's order, with its signature and
// its doc comment, grouped as the file groups them. A banner comment
//
//   // =====
//   // THE APPLICATION API
//   // =====
//   //
//   // What it holds ...
//
// opens a part, a line `// ---- the clock ----` a group of it, and the
// same line indented inside a class a group of its members. The file's
// first comment is the reference's introduction. Doc comments are read as
// the package writes them: paragraphs, `- ` lists, `code`, {@link Name} and
// @example blocks.
//
//   node tools/api-node.mjs index.d.ts NAME VERSION > api.xml
import { readFileSync } from 'node:fs';
import ts from 'typescript';

const [file, name, version] = process.argv.slice(2);
if (!file || !name || !version) {
  console.error('usage: node tools/api-node.mjs index.d.ts NAME VERSION');
  process.exit(2);
}
const text = readFileSync(file, 'utf8');
const source = ts.createSourceFile(file, text, ts.ScriptTarget.Latest, true, ts.ScriptKind.TS);
const lines = text.split('\n');
const lineOf = (pos) => source.getLineAndCharacterOfPosition(pos).line;

const escape = (s) => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
const sentence = (s) => s.charAt(0).toUpperCase() + s.slice(1);
// A banner's title is in capitals; in sentence case its acronyms stay so
// (the repository's acronyms.txt).
const ACRONYMS = new Set(readFileSync(new URL('../../acronyms.txt', import.meta.url), 'utf8').split('\n')
  .map((line) => line.trim()).filter((line) => line && !line.startsWith('#')));
const slug = (s) => s.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');

// The markers, by line: parts (banners) and groups (---- name ----), at the
// top level and inside a class (indented).
const markers = [];
for (let i = 0; i < lines.length; i++) {
  const group = lines[i].match(/^(\s*)\/\/ ---- (.+?) -*\s*$/);
  if (group) {
    const title = group[2].replace(/\s*\(.*\)\s*$/, '');
    markers.push({ line: i, kind: group[1] ? 'member-group' : 'group', title });
    continue;
  }
  if (/^\/\/ =+\s*$/.test(lines[i]) && /^\/\/ [A-Z][A-Z /,'-]+$/.test(lines[i + 1] ?? '') && /^\/\/ =+\s*$/.test(lines[i + 2] ?? '')) {
    const title = lines[i + 1].slice(3).trim();
    const prose = [];
    let j = i + 3;
    while (j < lines.length && /^\/\/( |$)/.test(lines[j])) prose.push(lines[j++].replace(/^\/\/ ?/, ''));
    markers.push({ line: i, kind: 'part', title, prose: prose.join('\n').trim() });
    i = j - 1;
  }
}

// The file's first comment, its introduction: the line comments before the
// first marker or statement.
const intro = [];
for (const line of lines) {
  if (!/^\/\//.test(line)) break;
  intro.push(line.replace(/^\/\/ ?/, ''));
}

// Names the doc comments may link to: every export, and Class.member.
const exported = new Set();
const declarations = source.statements.filter((statement) =>
  ts.getCombinedModifierFlags(statement) & ts.ModifierFlags.Export || ts.isExportDeclaration(statement));
for (const statement of declarations) for (const n of names(statement)) exported.add(n);

function names(statement) {
  if (ts.isVariableStatement(statement)) return statement.declarationList.declarations.map((d) => d.name.getText());
  return statement.name ? [statement.name.getText()] : [];
}

function kind(statement) {
  if (ts.isClassDeclaration(statement)) return 'class';
  if (ts.isInterfaceDeclaration(statement)) return 'interface';
  if (ts.isTypeAliasDeclaration(statement)) return 'type';
  if (ts.isFunctionDeclaration(statement)) return 'function';
  if (ts.isVariableStatement(statement)) return 'const';
  if (ts.isEnumDeclaration(statement)) return 'enum';
  throw new Error(`${file}:${lineOf(statement.getStart()) + 1}: an export of a kind this reference does not read (${ts.SyntaxKind[statement.kind]})`);
}

// A node's doc comment, its text without the comment's marks: the last
// /** */ before it.
function docOf(node) {
  const ranges = ts.getLeadingCommentRanges(text, node.getFullStart()) ?? [];
  const doc = ranges.filter((range) => text.startsWith('/**', range.pos)).at(-1);
  if (!doc) return '';
  return text.slice(doc.pos + 3, doc.end - 2).split('\n')
    .map((line) => line.replace(/^\s*\* ?/, '').replace(/\s+$/, ''))
    .join('\n').replace(/^\n+|\n+$/g, '');
}

// Inline text: `code` and {@link Name}, a link when Name is in this file.
function inline(s) {
  let out = '';
  const re = /`([^`]+)`|\{@link\s+([^\s}|]+)(?:[\s|]+([^}]*))?\}/g;
  let at = 0;
  for (let m; (m = re.exec(s));) {
    out += escape(s.slice(at, m.index));
    if (m[1] !== undefined) out += `<code>${escape(m[1])}</code>`;
    else {
      const target = m[2];
      const label = (m[3] ?? '').trim() || target;
      out += exported.has(target.split('.')[0]) ? `<link anchor="${escape(target)}"><code>${escape(label)}</code></link>` : `<code>${escape(label)}</code>`;
    }
    at = m.index + m[0].length;
  }
  return out + escape(s.slice(at)).replace(/\s+/g, ' ');
}

// Prose as blocks: paragraphs (lines up to a blank line or a list), lists
// (items opening with "- ", their indented lines theirs).
function blocks(prose) {
  const out = [];
  let paragraph = [];
  let list = null;
  const flush = () => {
    if (paragraph.length) out.push(`<p>${inline(paragraph.join(' ').trim())}</p>`);
    paragraph = [];
    if (list) out.push(`<list>${list.map((item) => `<item>${inline(item.join(' ').trim())}</item>`).join('')}</list>`);
    list = null;
  };
  for (const line of prose.split('\n')) {
    if (!line.trim()) { flush(); continue; }
    const item = line.match(/^\s*- (.*)$/);
    if (item) {
      if (paragraph.length) { out.push(`<p>${inline(paragraph.join(' ').trim())}</p>`); paragraph = []; }
      (list ??= []).push([item[1]]);
    } else if (list && /^\s+/.test(line)) list.at(-1).push(line.trim());
    else {
      if (list) flush();
      paragraph.push(line.trim());
    }
  }
  flush();
  return out.join('');
}

// A doc comment as blocks: its description, then each @example's code.
function doc(comment) {
  const [description, ...examples] = comment.split(/^@example[ \t]*\n?/m);
  const unknown = description.match(/^@(?!link\b)[a-z]+(?=\s|$)/m);
  if (unknown) throw new Error(`${file}: a doc comment's tag ${unknown[0]}, which this reference does not read`);
  return blocks(description) + examples.map((example) => `<example>${escape(example.replace(/\n+$/, ''))}</example>`).join('');
}

// A declaration's signature: its text, without its doc comment and, for a
// class or an interface, without its body (its members follow).
function signature(node) {
  if (ts.isClassDeclaration(node) || ts.isInterfaceDeclaration(node)) {
    return text.slice(node.getStart(), node.members.pos).replace(/\s*\{\s*$/, '').trim();
  }
  return node.getText().replace(/\s*;$/, (s) => s.trim());
}

function memberName(member) {
  if (ts.isConstructorDeclaration(member) || ts.isConstructSignatureDeclaration(member)) return 'constructor';
  if (ts.isCallSignatureDeclaration(member)) return '(call)';
  if (ts.isIndexSignatureDeclaration(member)) return '[index]';
  return member.name.getText();
}

// A class's or an interface's members, in groups (its indented markers),
// each name once with its overloads' signatures and doc comments.
function members(node, owner) {
  const groups = [];
  let current = { title: null, members: [] };
  groups.push(current);
  const inside = markers.filter((m) => m.kind === 'member-group' && m.line > lineOf(node.getStart()) && m.line < lineOf(node.end));
  for (const member of node.members) {
    const line = lineOf(member.getStart());
    const marker = inside.filter((m) => m.line < line).at(-1);
    if (marker && marker.title !== current.title) groups.push((current = { title: marker.title, members: [] }));
    const name = memberName(member);
    const same = current.members.find((m) => m.name === name);
    const overload = { signature: member.getText(), doc: docOf(member) };
    if (same) same.overloads.push(overload);
    else current.members.push({ name, overloads: [overload] });
  }
  return groups.filter((group) => group.members.length).map((group) =>
    `<member-group${group.title ? ` title="${escape(sentence(group.title))}"` : ''}>` +
    group.members.map((member) =>
      `<member name="${escape(member.name)}" id="${escape(`${owner}.${member.name.replace(/[^\w$]+/g, '')}`)}">` +
      member.overloads.map((o) => `<signature>${escape(o.signature)}</signature>${o.doc ? `<doc>${doc(o.doc)}</doc>` : ''}`).join('') +
      '</member>').join('') +
    '</member-group>').join('');
}

// The exports in the file's order, in their parts and groups; a name
// declared again (a function's overloads) joins its first declaration.
const parts = [];
let part = null;
let group = null;
const items = new Map();
for (const statement of declarations) {
  if (ts.isExportDeclaration(statement)) throw new Error(`${file}: an export { ... } list, which this reference does not read`);
  const line = lineOf(statement.getStart());
  const here = markers.filter((m) => m.kind !== 'member-group' && m.line < line);
  const partMarker = here.filter((m) => m.kind === 'part').at(-1);
  const groupMarker = here.filter((m) => m.kind === 'group' && (!partMarker || m.line > partMarker.line)).at(-1);
  if (!part || part.marker !== partMarker) parts.push((part = { marker: partMarker, groups: [] }));
  if (!group || group.marker !== groupMarker || !part.groups.includes(group)) part.groups.push((group = { marker: groupMarker, items: [] }));
  const [itemName] = names(statement);
  const known = items.get(itemName);
  const entry = { signature: signature(statement), doc: docOf(statement) };
  if (known) { known.overloads.push(entry); continue; }
  const item = { name: itemName, kind: kind(statement), overloads: [entry],
                 members: ts.isClassDeclaration(statement) || ts.isInterfaceDeclaration(statement) ? members(statement, itemName) : '' };
  items.set(itemName, item);
  group.items.push(item);
}

const out = [`<?xml version="1.0" encoding="UTF-8"?>`,
  `<api package="${escape(name)}" version="${escape(version)}" language="typescript" file="${escape(file.split('/').at(-1))}">`,
  `<intro>${blocks(intro.join('\n'))}</intro>`];
for (const p of parts) {
  const title = p.marker ? sentence(p.marker.title.split(' ').map((word) => (ACRONYMS.has(word) ? word : word.toLowerCase())).join(' ')) : null;
  out.push(`<part${title ? ` id="${slug(title)}" title="${escape(title)}"` : ''}>${p.marker?.prose ? `<doc>${blocks(p.marker.prose)}</doc>` : ''}`);
  for (const g of p.groups) {
    const t = g.marker ? sentence(g.marker.title) : 'Declarations';
    out.push(`<group id="${slug(t)}" title="${escape(t)}">`);
    for (const item of g.items) {
      out.push(`<item name="${escape(item.name)}" kind="${item.kind}" id="${escape(item.name)}">` +
        item.overloads.map((o) => `<signature>${escape(o.signature)}</signature>${o.doc ? `<doc>${doc(o.doc)}</doc>` : ''}`).join('') +
        item.members + '</item>');
    }
    out.push('</group>');
  }
  out.push('</part>');
}
out.push('</api>');
process.stdout.write(out.join('\n') + '\n');
