// Exercise both builds as a client would, including the worker restart.
import test from 'node:test'
import assert from 'node:assert/strict'
import { mkdtempSync, rmSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { fork, spawn } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import { once } from 'node:events'

async function run(...args){
  const script=fileURLToPath(new URL('verify.mjs',import.meta.url))
  const child=spawn(process.execPath,[script,...args],{stdio:['ignore','pipe','inherit'],timeout:30000})
  let output=''
  child.stdout.setEncoding('utf8').on('data',chunk=>{output+=chunk})
  const [status]=await once(child,'close')
  const events=output.trim().split('\n').map(line=>JSON.parse(line))
  const result=events.pop()
  if(args.includes('--events'))assert.deepEqual(events.map(e=>e.row),result.trace)
  assert.equal(result.trace.some(([step])=>step==='Restart'),!args.includes('--config'))
  assert.ok(result.trace.some(([step])=>step==='Cleanup'))
  return {status,...result}
}

test('an old queued send leaks before noon, then the same monitor accepts the guarded release',async()=>{
  const broken=await run('--stale')
  assert.equal(broken.status,1)
  assert.equal(broken.verdict,'failed')
  assert.deepEqual(broken.findings.filter(f=>f.event==='early' && f.channel==='email')
    .map(f=>f.reader).sort(),['Charlie','Dana'])
  assert.ok(broken.findings.some(f=>f.event==='duplicate' && f.reader==='Charlie'))
  const fixed=await run()
  assert.equal(fixed.status,0)
  assert.equal(fixed.verdict,'passed')
  assert.deepEqual(fixed.findings,[])
})

test('two external verifiers share the running service and isolate their evidence',async()=>{
  const dir=mkdtempSync(join(tmpdir(),'superstack-test-'))
  const server=fork(new URL('reference.mjs',import.meta.url),[],{
    env:{SUPERSTACK_TEST_DIR:dir,NODE_NO_WARNINGS:'1'}
  })
  try{
    await once(server,'message',{signal:AbortSignal.timeout(5000)})
    const check=()=>run('--config',join(dir,'accounts.json'),'--events')
    const [left,right]=await Promise.all([check(),check()])
    for(const result of [left,right]){
      assert.equal(result.status,0)
      assert.equal(result.verdict,'passed')
      assert.equal(result.findings.length,0)
      assert.ok(result.trace.some(([label])=>label==='Monitors'))
      assert.ok(result.trace.some(([label,detail])=>label==='Service' && detail.startsWith('Still connected')))
    }
    const row=(result,key)=>result.trace.find(([label])=>label===key)[1]
    assert.equal(row(left,'Connected'),row(right,'Connected'))
    assert.notEqual(row(left,'Publication'),row(right,'Publication'))
    assert.equal(server.exitCode,null)
  }finally{
    if(server.exitCode===null && !server.signalCode){
      const exit=once(server,'exit')
      server.kill()
      await exit
    }
    rmSync(dir,{recursive:true,force:true})
  }
})
