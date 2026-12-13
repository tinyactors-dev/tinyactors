import test from 'node:test';
import assert from 'node:assert/strict';
import { formatted, describe } from '../ui/lib/orbit-help.js';

test('formatting allows only plain structural tags, never scripts, attributes or encoded markup', () => {
  const doc = formatted('<p><strong>On</strong> <em>entry</em></p><img src=x><script>danger()</script><code onclick="bad">x</code>&lt;img&gt;');
  assert.ok(doc.startsWith('<p><strong>On</strong> <em>entry</em></p>'));
  assert.doesNotMatch(doc, /<img|<script|<code |&lt;img&gt;/);
  assert.equal(formatted({}), '');
});

test('state, guard, transition and action documentation are independently optional', () => {
  const state = {id:'ready', entry:[],exit:[], transitions:[{key:'ready/0',event:'go',guard:'a < b',target:'done',
    actions:[{key:'ready/0/0',label:'<log>'}]}]};
  const result = describe(state,{states:{ready:'<p>Wait</p>'},transitions:{'ready/0':'Run'},guards:{'ready/0':'Check'},actions:{'ready/0/0':'Log'}});
  assert.equal(result.match(/circle-question-mark/g).length,4);
  assert.match(result,/a &lt; b/);
  assert.match(result,/&lt;log&gt;/);
  assert.doesNotMatch(describe(state), /circle-question-mark/);
});
