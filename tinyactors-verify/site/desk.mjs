// One writer. Run independently of the reader so visits continue with no open tabs.
import { existsSync, mkdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { setTimeout as wait } from 'node:timers/promises'
import { randomInt } from 'node:crypto'
import assert from 'node:assert/strict'
import { createRequire } from 'node:module'
import { stack, BASE } from '../../tinyactors-support/test/stack.mjs'
import { Catalog } from '../../tinyactors-support/lib/processors/catalog.mjs'
import { FakeGitHub, FakeJev } from '../../tinyactors-support/lib/processors/standins.mjs'
import { MemoryBlobs } from '../../tinyactors-support/lib/processors/blobs.mjs'

const load = createRequire(new URL('../../tinyactors-support/package.json', import.meta.url))
const {compileCharts, Host, SimulatedClock} = await import(load.resolve('@tinyactors/node'))
const dir = resolve(process.env.VERIFY_DATA || './desk-data')
mkdirSync(dir, {recursive:true})
const file = resolve(dir, 'desk.json')
const state = existsSync(file) ? JSON.parse(readFileSync(file)) : {
  since: Date.now(), visits: 0, checks: 0, incidents: 0, recent: []
}
const beat = Number(process.env.VERIFY_BEAT_MS || 2200)
const limit = Number(process.env.VERIFY_VISITS || Infinity)
const catalog = new Catalog(resolve(dir, 'support.sqlite'))
const shared = {catalog, github: new FakeGitHub(), jev: new FakeJev(),
  blobs: new MemoryBlobs({secret:'test', base:BASE})}
const charts = compileCharts(['reporter','receipts'].map(name => ({
  name: name + '.scxml',
  text: readFileSync(new URL('../book/examples/support/' + name + '.scxml', import.meta.url), 'utf8')
})), {warningsAsErrors:true})
const problem = {repo:'tinyactors-dev/tinyactors-napi', component:'examples',
  title:'Examples fail on first run', kind:'tooling', minutes:20}
let service, token, monitor, remaining, current
function checkpoint() {
  state.updated = Date.now()
  writeFileSync(file + '.tmp', JSON.stringify(state))
  renameSync(file + '.tmp', file)
}
function log(event, fields = {}) {
  current.trace.push({event, at:Date.now(), ...fields})
  checkpoint()
}
function publish(event, data) {
  log(event, data)
  monitor.send(event, data)
}
function observe({event, data}) {
  if (event === 'checked') {
    state.checks++
    current.checks++
    state.reports = data.reports
    state.minutes = data.minutes
  } else {
    if (!current.findings.length) state.incidents++
    current.findings.push({event, ...data})
    state.lastIncident = current
  }
  log(event, data)
}
const write = catalog.processor
catalog.processor = (event, data) => {
  if (event === 'ledger.append' && data.kind === 'counted' && remaining > 0) {
    remaining--
    log('refused', {id:data.key})
    return null
  }
  const result = write(event, data)
  if (event === 'ledger.append' && result?.event === 'ledger.written' &&
      ['filed','counted'].includes(data.kind)) {
    publish('commit.' + data.kind, {id:data.key, minutes:data.record.minutes, seq:result.data.seq})
  }
  return result
}
let answer
const host = new Host(charts, {system:'desk',clock:new SimulatedClock(),ioProcessors:{
  'urn:findings': {receive:observe},
  'urn:support': {async receive(send) {
    log('call.' + send.event, send.event === 'report_issue' ? {minutes:send.data.minutes} : {})
    await wait(beat)
    answer = await service.tool(token, send.event, send.data)
    const {id, count, minutes} = answer
    publish('reply.' + answer.answer, {id, count, minutes})
    send.answer(answer.answer, answer)
  }}
}})
async function open(rebuild) {
  service = await stack({data:null, shared, rebuild})
  token = (await service.signIn('code-ann')).access_token
}
async function visit() {
  current = {number:++state.visits, started:Date.now(), trace:[], checks:0, findings:[]}
  state.recent.unshift(current)
  state.recent.length = Math.min(20, state.recent.length)
  const driver = host.spawn('reporter')
  const act = async (event,data={}) => {
    driver.send(event,data)
    await host.idle()
    assert.deepEqual(service.faults, [])
  }
  remaining = 0
  if (!state.issue) {
    await act('encounter',problem)
    assert.equal(answer.answer,'filed')
    state.issue = answer.id
    const first = await service.tool(null,'get_issue',{id:state.issue})
    publish('reply.issue',{id:first.id, count:first.count, minutes:first.minutes})
    await host.idle()
  } else {
    await act('open',{id:state.issue})
    assert.equal(answer.answer,'issue')
    await wait(beat)
    // Alternate controls with one or two refused writes. Only the processor sees this choice.
    remaining = current.number % 2 === 0 ? randomInt(1,3) : 0
    await act('link',{minutes:randomInt(5,56)})
    for(let retry=1; answer.answer==='failed' && retry<=2; retry++){
      await wait(beat)
      log('retry', {retry})
      await act('retry')
    }
    assert.equal(answer.answer,'issue')
    assert.equal(remaining,0)
    assert.equal(current.trace.filter(row=>row.event==='commit.counted').length,1)
    assert.ok(current.trace.some(row=>row.event==='reply.counted'))
  }
  assert.equal(current.checks,current.trace.some(e=>e.event==='commit.filed') ? 1 : 3)
  if(current.findings.length){
    await wait(beat)
    await service.support.close()
    await open(true)
    log('rebuilt')
  }
  current.completed = Date.now()
  checkpoint()
}

try {
  // Reconstruct only from completed transactions, once on worker startup.
  monitor = host.spawn('receipts')
  if (state.recent[0] && !state.recent[0].completed) {
    state.recent[0].interrupted = true
    if (state.lastIncident?.number === state.recent[0].number) state.lastIncident = state.recent[0]
  }
  state.issue = null
  let seen = 0
  const history = catalog.database.prepare(
    "SELECT seq, kind, key, record FROM ledger WHERE kind IN ('filed','counted') ORDER BY seq"
  )
  for (const row of history.iterate()) {
    state.issue ??= row.key
    assert.equal(row.key,state.issue)
    monitor.send('commit.' + row.kind, {id:row.key, minutes:JSON.parse(row.record).minutes, seq:row.seq})
    if (++seen % 128 === 0) await host.idle()
  }
  await host.idle()
  await open(Boolean(state.issue))
  for(let i=0; i<limit; i++) {
    await visit()
    if(i+1<limit) await wait(beat*3)
  }
} finally {
  await host.close()
  await service?.support.close()
  catalog.close()
}
