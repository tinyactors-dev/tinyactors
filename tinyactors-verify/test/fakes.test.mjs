import test from 'node:test';
import assert from 'node:assert/strict';
import { compileFakes } from '../src/fakes.mjs';

const chart = body => '<scxml xmlns="http://www.w3.org/2005/07/scxml"><state id="example">' + body + '</state></scxml>';

test('only chooser invocations without a source get a default', async () => {
  const text = await compileFakes(chart(`
    <invoke type="verify:chooser"/>
    <invoke type="verify:chooser" src="custom"/>
    <invoke type="verify:chooser" srcexpr="source"/>
    <invoke type="verify:chooser"><content>embedded</content></invoke>
    <invoke type="other"/>
  `));
  assert.equal(text.match(/src="episode"/g)?.length, 1);
  assert.match(text, /src="custom"/);
  assert.match(text, /srcexpr="source"/);
  assert.match(text, /<content>embedded<\/content>/);
});

test('direct sends and unrelated targets do not become link replies', async () => {
  const text = await compileFakes(chart(`
    <onentry>
      <send targetexpr="caller" event="updated"/>
      <send targetexpr="select().origin" event="updated"/>
      <send type="http" targetexpr="_event.origin" event="fetch"/>
    </onentry>
  `));
  assert.doesNotMatch(text, /world\.answer/);
});

test('explicit linked replies retain delay, cancellation ID and named fields', async () => {
  const text = await compileFakes(chart('<onentry><send type="verify:reply" delay="1s" id="later" event="ok" namelist="n total"/></onentry>'));
  assert.match(text, /event="world.answer"/);
  assert.match(text, /delay="1s"/);
  assert.match(text, /id="later"/);
  assert.match(text, /n:n,total:total/);
});
