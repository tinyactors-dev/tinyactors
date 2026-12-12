import test from 'node:test'
import assert from 'node:assert/strict'
import {execFileSync} from 'node:child_process'
import {mkdtempSync, readFileSync, rmSync} from 'node:fs'
import {tmpdir} from 'node:os'
import {join} from 'node:path'

test('people return to their own work across restarts and monitors count per issue', t => {
  const dir=mkdtempSync(join(tmpdir(),'verify-desk-'))
  t.after(()=>rmSync(dir,{recursive:true,force:true}))
  const visits=[], counts=new Map()
  let before,checks=0,reports=0
  for(const seed of [11,12,13,14]){
    execFileSync(process.execPath,[join(import.meta.dirname,'desk.mjs')],{
      env:{...process.env,VERIFY_DATA:dir,VERIFY_BEAT_MS:'1',VERIFY_VISITS:'20',VERIFY_SEED:String(seed)},
      timeout:30000
    })
    const desk=JSON.parse(readFileSync(join(dir,'desk.json')))
    assert.doesNotMatch(JSON.stringify(desk),/access_token|refresh_token|authorization/i)
    assert.equal(desk.recent.length,20)
    if(before){
      assert.equal(desk.issue,before.issue)
      assert.equal(desk.since,before.since)
      assert.ok(desk.minute>before.minute)
    }
    for(const visit of desk.recent.toReversed()){
      assert.equal(visit.number,visits.length+1)
      const {panels,person,trace,findings}=visit
      assert.equal(panels[person].state,'available')
      assert.equal(panels.people[person].last,visit.outcome)
      assert.ok(panels.ledger.entries.length<=6)
      assert.ok(panels.classifier.decisions.length<=3)
      assert.ok(visit.minute>=(visits.at(-1)?.minute??0))
      if(visit.route==='resume'){
        const prior=visits[visit.from-1]
        assert.equal(prior.person,person)
        const draft=prior.panels.people[person].next.draft
        const call=trace.find(e=>e.event==='call.report_issue')
        for(const [k,v] of Object.entries(draft))assert.deepEqual(call[k],v)
      }
      for(const row of trace){
        if(['commit.filed','commit.counted','commit.regressed'].includes(row.event)){
          const value=counts.get(row.id)??{reports:0,minutes:0}
          value.reports++
          value.minutes+=row.minutes
          counts.set(row.id,value)
          reports++
        }
        if(row.event==='checked'){
          checks++
          assert.equal(row.reports,counts.get(row.id).reports)
        }
        if(row.event==='reply.counted'){
          const expected=counts.get(row.id).reports
          assert.equal(findings.some(f=>f.event==='wrongCount'&&f.id===row.id),row.count!==expected)
        }
      }
      for(const finding of findings){
        if(finding.event==='unpublishedFix'){
          const origin=visits[finding.from-1]
          assert.ok(origin.trace.some(r=>r.event==='refused' && r.sha===finding.observed && r.id===finding.id))
          assert.ok(trace.some(r=>r.event==='probe.issue' && r.id===finding.id))
        }
      }
      for(const [id,count] of counts){
        const observed=panels.monitor.context.tickets[id]
        assert.equal(observed.count,count.reports)
        assert.equal(observed.minutes,count.minutes)
      }
      visits.push(visit)
    }
    assert.equal(desk.checks,checks)
    assert.equal(desk.reports,reports)
    before=desk
  }
  assert.ok(counts.size>=3)
  const events=new Set(visits.flatMap(v=>v.trace.map(r=>r.event)))
  for(const e of ['call.known_issues','commit.workaround','commit.fixed','notice.fixed','reply.regressed','renewed','refused']){
    assert.ok(events.has(e),e)
  }
  assert.ok(visits.some(v=>v.route==='resume' && v.from<=60 && v.number>60))
  assert.ok(visits.some(v=>v.goal.startsWith('Reproduce')))
  assert.ok(visits.some(v=>v.outcome.includes('No report') && !v.trace.some(e=>e.event==='call.report_issue')))
})
