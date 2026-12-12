import test from 'node:test'
import assert from 'node:assert/strict'
import {execFileSync} from 'node:child_process'
import {mkdtempSync, readFileSync, rmSync} from 'node:fs'
import {tmpdir} from 'node:os'
import {join} from 'node:path'

test('the same desk continues across worker restarts', t => {
  const dir = mkdtempSync(join(tmpdir(),'verify-desk-'))
  t.after(()=>rmSync(dir,{recursive:true,force:true}))
  function run(n) {
    execFileSync(process.execPath,[join(import.meta.dirname,'desk.mjs')],{
      env:{...process.env, VERIFY_DATA:dir, VERIFY_BEAT_MS:'1', VERIFY_VISITS:String(n)},
      timeout:30000
    })
    return JSON.parse(readFileSync(join(dir,'desk.json')))
  }
  const before=run(4)
  const after=run(20)
  assert.equal(before.reports,4)
  assert.equal(after.issue,before.issue)
  assert.equal(after.since,before.since)
  assert.equal(after.visits,24)
  assert.equal(after.reports,24)
  assert.equal(after.checks,70)
  assert.equal(after.recent.length,20)
  for(const visit of after.recent){
    const rows = visit.trace
    const attempts = rows.filter(e=>e.event==='refused').length
    assert.equal(attempts>0,visit.number%2===0)
    assert.equal(rows.filter(e=>e.event==='commit.counted').length,1)
    const receipt=rows.find(e=>e.event==='reply.counted')
    assert.equal(receipt.id,after.issue)
    assert.equal(rows.findLast(e=>e.event==='reply.issue').count,visit.number)
    // A future fix can make the mismatch disappear. The monitor must follow the actual answer.
    assert.equal(visit.findings.length, Number(receipt.count!==visit.number))
    if(visit.findings.length){
      assert.equal(visit.findings[0].expected,visit.number)
      assert.equal(visit.findings[0].observed,receipt.count)
      assert.equal(rows.at(-1).event,'rebuilt')
    }
  }
})
