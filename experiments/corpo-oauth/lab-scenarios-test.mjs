// Every lab scenario (lab/scenarios/*.xml), replayed to its end in Node: each
// <expect> is an assertion, so a scenario in the lab is one these tests prove.
import assert from 'node:assert/strict';
import {readFileSync,readdirSync} from 'node:fs';
import {World} from './lab/world.mjs';
import {compileImage} from './lab/charts.mjs';
import {readScenario,setUp,runStep} from './lab/scenario.mjs';
const tinyactors=await import(process.env.LAB_ENGINE==='wasm'?'@tinyactors/wasm':'@tinyactors/node');
const image=await compileImage(tinyactors,readdirSync('charts').filter(n=>n.endsWith('.scxml')),path=>readFileSync(path,'utf8'));
for(const file of readdirSync('lab/scenarios').filter(n=>n.endsWith('.xml')).sort()){
  const scenario=readScenario(readFileSync('lab/scenarios/'+file,'utf8'));
  const world=new World({tinyactors,image,datamodel:process.env.LAB_DATAMODEL||'native'});
  try{
    await setUp(world,scenario);
    for(const [index,step] of scenario.steps.entries()){
      try{await runStep(world,step)}catch(error){assert.fail(file+', step '+(index+1)+' ('+step.kind+'): '+error.message)}
    }
    console.log(file+': '+scenario.steps.length+' steps, '+scenario.steps.filter(s=>s.kind==='expect').length+' expectations held, '+world.events.filter(e=>e.kind==='request').length+' requests');
  }finally{await world.close()}
}
