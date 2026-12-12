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
      env:{...process.env, VERIFY_DATA:dir, VERIFY_BEAT_MS:'1', VERIFY_VISITS:String(n), VERIFY_SEED:'314159'},
      timeout:30000
    })
    return JSON.parse(readFileSync(join(dir,'desk.json')))
  }
  const before=run(4)
  const after=run(20)
  assert.equal(before.inspectedFrom,1)
  assert.equal(after.inspectedFrom,1)
  assert.ok(before.recent[0].panels.classifier.calls>0)
  assert.equal(after.issue,before.issue)
  assert.equal(after.since,before.since)
  assert.equal(after.visits,24)
  assert.equal(after.recent.length,20)
  let reports=before.reports, checks=before.checks
  const refusals=[]
  for(const visit of after.recent.toReversed()){
    const rows = visit.trace
    const {ledger,monitor,classifier,support}=visit.panels
    const actor=visit.panels[visit.person]
    assert.equal(actor.state,'available')
    assert.ok(ledger.entries.length<=6)
    assert.ok(classifier.decisions.length<=3)
    assert.equal(support.id,after.issue)
    assert.equal(actor.context.issue.id,after.issue)
    checks+=visit.checks
    if(visit.person==='bob'){
      assert.equal(visit.checks,1)
      assert.equal(ledger.entries[0].kind,'workaround')
      assert.equal(ledger.entries[0].text,actor.context.advice)
      assert.equal(monitor.context.reports,reports)
      continue
    }
    reports++
    assert.equal(visit.checks,3)
    assert.equal(ledger.entries[0].kind,'counted')
    assert.equal(monitor.context.reports,reports)
    assert.equal(monitor.context.minutes,support.minutes)
    if(visit.route==='paraphrase'){
      const decision=classifier.decisions[0]
      assert.equal(decision.visit,visit.number)
      assert.equal(decision.title,actor.context.report.title)
      assert.ok(decision.answers.duplicate.confidence>0)
    }
    const attempts = rows.filter(e=>e.event==='refused').length
    refusals.push(attempts)
    assert.ok(attempts<=2)
    assert.equal(actor.context.attempt,attempts+1)
    assert.equal(rows.filter(e=>e.event==='commit.counted').length,1)
    const receipt=rows.find(e=>e.event==='reply.counted')
    assert.equal(receipt.id,after.issue)
    assert.equal(actor.context.receipt.count,receipt.count)
    assert.equal(rows.findLast(e=>e.event==='reply.issue').count,reports)
    // A future fix can make the mismatch disappear. The monitor must follow the actual answer.
    assert.equal(visit.findings.length, Number(receipt.count!==reports))
    if(visit.findings.length){
      assert.equal(visit.findings[0].expected,reports)
      assert.equal(visit.findings[0].observed,receipt.count)
      assert.equal(rows.at(-1).event,'rebuilt')
    }
  }
  assert.equal(after.reports,reports)
  assert.equal(after.checks,checks)
  // This workload includes streaks in both directions.
  assert.ok(refusals.some((n,i)=>i && n && refusals[i-1]))
  assert.ok(refusals.some((n,i)=>i && !n && !refusals[i-1]))
  assert.doesNotMatch(JSON.stringify(after),/access_token|refresh_token|authorization/i)
})
