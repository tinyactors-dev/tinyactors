import { test } from 'node:test';
import assert from 'node:assert/strict';
import { present, text } from '../ui/lib/presentation.js';

test('highlights come first and configured identities beat automatic ids', () => {
  const html = present({ attempts: 0, drafts: [{ id: 42, title: 'Sales', status: 'review' }] },
    { 'v:highlight': 'drafts', 'v:key': 'drafts=title', changed: { drafts: { step: 0 } } });
  assert.ok(html.indexOf('Drafts') < html.indexOf('Attempts'));
  assert.match(html, /pv-important pv-changed/);
  assert.match(html, /Changed at step 0/);
  assert.match(html, /title="0">Sales<\/span>/);
  assert.match(html, /Status · review/);
  assert.match(html, />42</);
  assert.match(html, />0</);
});

test('data, dynamic keys, actor identities and change markers remain inert', () => {
  const bad = '"><img src=x onerror=alert(0)> & </summary>';
  const html = present({ [bad]: { [bad]: bad }, items: [{ name: bad }], content: bad },
    { changed: { content: { step: bad } }, 'v:key': 'items=name' });
  assert.doesNotMatch(html, /<img|">\s*<img/);
  assert.match(html, /&quot;&gt;&lt;img/);
  assert.match(html, /&amp; &lt;\/summary&gt;/);
  assert.equal(text(bad), bad);
});

test('nested records, lists and empty values are meaningful without losing full data', () => {
  const html = present({ signedIn: false, login: null, empty: '', unset: undefined, notes: [], users: {}, files: [{ slug: 'orders', revision: '123456789abcdef' }] });
  for (const label of ['Signed In', 'No', 'None', 'Empty text', 'Not set', 'No items', 'No fields', 'orders', '123456789abcdef']) assert.ok(html.includes(label));
  assert.equal(text({ slug: 'orders', status: 'pending' }), 'orders · pending');
  assert.equal(text([{ name: 'orders' }]), '1 item');
  assert.equal(text({ value: { nested: 5 } }), '1 field');
  assert.doesNotMatch(html, /\[object Object\]/);
});

test('a repeated value is rendered in each field, with separate expansion paths', () => {
  const shared = { code: 201 };
  const html = present({ 'request/id': shared, request: { id: shared } });
  assert.match(html, /data-field="request~1id"/);
  assert.match(html, /data-field="request\/id"/);
  assert.equal(html.match(/>201</g).length, 2);
  shared.again = shared;
  assert.match(present(shared), /Repeated reference/);
});
