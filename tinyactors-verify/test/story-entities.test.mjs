import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { storyEntities } from '../src/explain.mjs';

test('provenance is opt-in and uses the world’s identifiers and sources', () => {
  const observations = [
    {kind:'filled',key:'box',at:10,data:{batch:'__proto__',depot:'Paris'}},
    {kind:'stored',key:'box',at:20,data:{batch:'__proto__',contents:'abc'}},
    {kind:'stored',key:'box',at:30,data:{batch:'other',contents:'abc'}},
  ];
  assert.deepEqual(storyEntities(observations),{});
  const entities = storyEntities(observations,{id:'batch',origin:'filled',source:'depot',stored:'stored',compare:'contents',match:'from'});
  assert.equal(entities.__proto__.depot,'Paris');
  assert.deepEqual(entities.other,{kind:'batch',key:'box',at:30,from:'Paris'});
});

test('the publishing world attributes stored text and individual assets', () => {
  const {story} = JSON.parse(readFileSync(new URL('../worlds/obsidian/presentation.json',import.meta.url)));
  const entities = storyEntities([
    {kind:'pressed',at:1,key:'post',data:{revision:'original',device:'desktop',images:{photo:{sha256:'abc'}}}},
    {kind:'row',at:2,key:'post',data:{revision:'original',markdown:'title'}},
    {kind:'row',at:3,key:'post',data:{revision:'derived',markdown:'title'}},
  ],story.entity);
  assert.deepEqual(entities.original,{kind:'revision',at:1,key:'post',device:'desktop',images:{photo:'abc'}});
  assert.equal(entities.derived.text,'desktop');
});
