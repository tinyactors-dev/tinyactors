// Exercise both builds as a client would, including the worker restart.
import test from 'node:test'
import assert from 'node:assert/strict'
import { spawn } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import { once } from 'node:events'

async function run(...args){
  const script=fileURLToPath(new URL('verify.mjs',import.meta.url))
  const child=spawn(process.execPath,[script,...args],{stdio:['ignore','pipe','inherit'],timeout:30000})
  let output=''
  child.stdout.setEncoding('utf8').on('data',chunk=>{output+=chunk})
  const [status]=await once(child,'close')
  const result=JSON.parse(output)
  assert.ok(result.trace.some(([step])=>step==='Restart'))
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
