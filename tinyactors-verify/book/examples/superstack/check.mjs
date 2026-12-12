// Run from the monorepo after installing tinyactors-support's pinned Node binding.
import { createRequire } from 'node:module'
import { readFileSync } from 'node:fs'
import assert from 'node:assert/strict'
import { campaign, policies, key } from './mail.mjs'
const load=createRequire(new URL('../../../../tinyactors-support/package.json',import.meta.url))
const { Host, compileCharts, SimulatedClock }=await import(load.resolve('@tinyactors/node'))
const charts=compileCharts(['author','expectation','investigator','delivery'].map(name=>({
  name:name+'.scxml',text:readFileSync(new URL(name+'.scxml',import.meta.url),'utf8')
})),{warningsAsErrors:true})
const findings=[], requests=[], submissions=[], clock=new SimulatedClock()
const host=new Host(charts,{system:'mail',clock,ioProcessors:{
  'urn:gateway':{receive:send=>{submissions.push(structuredClone(send.data))}},
  'urn:findings':{receive:send=>{findings.push(send.event)}},
  'urn:superstack':{receive:send=>{requests.push(structuredClone(send.data))}}
}})
async function monitor(events){
  const actor=host.spawn('expectation')
  findings.length=0
  for(const {name,data} of events)actor.send(name,data)
  await host.idle()
  return [...findings]
}
try{
  const alice=host.spawn('author')
  alice.send('publish',{publication:'field-notes',title:'Spring tides'})
  await host.idle()
  alice.send('published',{post:'42'})
  alice.send('correct',{text:'High tide at noon'})
  await host.idle()
  assert.deepEqual(requests[1],{post:'42',text:'High tide at noon'})
  const job={key:key(3413),version:1,subscriber:3413}
  const worker=host.spawn('delivery')
  worker.send('dispatch',job)
  await host.idle()
  clock.increment(5000)
  await host.idle()
  assert.equal((await worker.state()).value,'uncertain')
  worker.send('ack')
  await host.idle()
  const replacement=host.spawn('delivery')
  replacement.send('restore',{job,attempt:1})
  replacement.send('retry')
  await host.idle()
  assert.equal((await replacement.context()).variables.attempt,2)
  assert.deepEqual(submissions,[job,job])
  replacement.send('ack')
  const withdrawn=host.spawn('delivery')
  withdrawn.send('restore',{job,attempt:1})
  withdrawn.send('withdraw')
  await host.idle()
  assert.equal(submissions.length,2)
  let cases=0
  for(const policy of Object.keys(policies))for(const redeploy of [true,false]){
    for(const edit of [false,true])for(const audience of ['snapshot','current','frozen']){
      const pair=['reply','request'].map(lost=>campaign({policy,redeploy,edit,audience,lost}))
      assert.deepEqual(pair[0].sender,pair[1].sender)
      for(const [i,result] of pair.entries()){
        const {observations,expected,violations:v}=result
        assert.equal(expected,9983)
        assert.equal(v.unwanted.length,{snapshot:0,current:42,frozen:17}[audience])
        const duplicate=i===0 && (['retry','expire'].includes(policy)||policy==='rotate' && redeploy)
        const missing=i===1 && policy==='stop'
        assert.equal(v.duplicate.length,Number(duplicate))
        assert.equal(v.missing.length,Number(missing))
        assert.equal(result.copies,9983+v.unwanted.length+Number(duplicate)-Number(missing))
        assert.equal(v.changed.length,edit?6570+Number(duplicate||i===1&&!missing):0)
        const verdicts=await monitor(observations)
        for(const name of ['duplicate','missing','changed']){
          assert.equal(verdicts.includes(name),v[name].includes(result.charlie))
        }
        cases++
      }
    }
  }
  const events=(...names)=>names.map(name=>({name,data:{key:key(1),version:1}}))
  assert.deepEqual(await monitor(events('expected','cancelled','mail.arrived')),['unwanted'])
  assert.deepEqual(await monitor(events('mail.arrived')),['unexpected'])
  assert.deepEqual(await monitor(events('expected','deadline','mail.arrived','mail.arrived')),['missing','late','duplicate'])
  for(const [recover,copies] of [[11,1],[12,2],[13,2]]){
    assert.equal(campaign({size:3,policy:'expire',recover}).mail.length,copies)
  }
  console.log(cases+' campaigns checked, including Charlie’s SCXML monitor, plus three edge histories')
}finally{ await host.close() }
