import assert from 'node:assert/strict'
import test from 'node:test'
import { channels, exercise, verify } from './embargo.mjs'

test('both handoff orders, every channel, both implementations',async()=>{
  for(const channel of channels)for(const handoff of [false,true]){
    const broken=await exercise({policy:'stale',channel,handoff})
    assert.equal(broken.verdict,'failed')
    assert.ok(broken.findings.some(f=>f.event==='early' && f.channel===channel))
    const guarded=await exercise({policy:'guarded',channel,handoff})
    assert.equal(guarded.decision,handoff?'refused':'confirmed')
    assert.equal(guarded.verdict,'passed')
  }
})

test('missing mail fails, missing evidence stays inconclusive',async()=>{
  const quiet=await exercise({policy:'silence'})
  assert.equal(quiet.findings.filter(f=>f.event==='missing').length,channels.length)
  assert.equal((await exercise({complete:false})).verdict,'inconclusive')
  assert.equal((await exercise({policy:'stale',complete:false})).verdict,'failed')
})

test('use the requested time, include equality, distinguish a repeated poll from a duplicate',async()=>{
  const entries=channels.map(channel=>({id:channel,channel,at:1200}))
  const check=(promised,extra)=>verify({
    original:900,requested:1200,decision:'confirmed',promised,
    readers:[{reader:'Charlie',eligible:true,entries:[...entries,extra]}]
  })
  assert.equal((await check(1200,entries[0])).verdict,'passed')
  const result=await check(1100,{id:'other',channel:'email',at:1199})
  assert.deepEqual(result.findings.map(f=>f.event),['wrongPromise','early','duplicate'])
})
