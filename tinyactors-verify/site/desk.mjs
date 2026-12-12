// One writer, one continuing support installation. The reader consumes only desk.json.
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
const beat = Number(process.env.VERIFY_BEAT_MS || 2000)
const limit = Number(process.env.VERIFY_VISITS || Infinity)
// Tests can repeat a specific workload. The live desk draws fresh choices.
let seed = Number(process.env.VERIFY_SEED)
function draw(size) {
  if (!Number.isFinite(seed)) return randomInt(size)
  seed = (Math.imul(seed,1664525)+1013904223) >>> 0
  return Math.floor(seed / 4294967296 * size)
}
const pick = values => values[draw(values.length)]
const catalog = new Catalog(resolve(dir, 'support.sqlite'))
const shared = {catalog, github: new FakeGitHub(), jev: new FakeJev(),
  blobs: new MemoryBlobs({secret:'test', base:BASE})}
const charts = compileCharts(['visitor','editor','../book/examples/support/receipts'].map(name => ({
  name: name.split('/').at(-1) + '.scxml',
  text: readFileSync(new URL(name + '.scxml', import.meta.url), 'utf8')
})), {warningsAsErrors:true})
const problem = {repo:'tinyactors-dev/tinyactors-napi', component:'examples',
  title:'Examples fail on first run', kind:'tooling', minutes:20}
const variants = ['Examples fail on first run with Node 24','Fresh checkout examples fail on first run',
  'Example scripts fail on first run']
const advice = ['Run mise run build first','Build the native addon before launching the examples',
  'Run mise run build from the project root, then try the example again']
const last = state.recent[0]?.panels
state.inspectedFrom ??= state.visits + 1
const ledger = {entries:[], refused:last?.ledger.refused ?? 0, lastRefusal:last?.ledger.lastRefusal}
const classifier = structuredClone(last?.classifier ?? {calls:0, decisions:[]})
const actors = {}, tokens = {}, sends = []
let service, current, panels, refusals, owner, monitor
function checkpoint() {
  state.updated = Date.now()
  writeFileSync(file + '.tmp', JSON.stringify(state))
  renameSync(file + '.tmp', file)
}
function log(event, fields = {}) {
  current.trace.push({event, at:Date.now(), person:owner, ...fields})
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
function rememberEntry(seq, kind, id, record) {
  const entry = {seq, kind, id, by:typeof record.reporter==='string'?record.reporter:record.reporter?.login ?? record.caller ?? record.by,
    minutes:record.minutes, text:record.text, title:record.title}
  ledger.entries.unshift(entry)
  ledger.entries.length = Math.min(6,ledger.entries.length)
  if (['filed','counted'].includes(kind)) {
    monitor.send('commit.' + kind, {id, minutes:record.minutes, seq})
  }
  return entry
}
const write = catalog.processor
catalog.processor = (event, data) => {
  if (event !== 'ledger.append') return write(event,data)
  // Each counted append can fail independently. After two refusals let the retry through.
  if (data.kind === 'counted' && refusals < 2 && draw(100) < 23) {
    refusals++
    ledger.refused++
    ledger.lastRefusal = {visit:current.number, id:data.key, person:owner, minutes:data.record.minutes}
    log('refused', {id:data.key})
    return null
  }
  const result = write(event, data)
  if (result?.event === 'ledger.written') {
    const row = rememberEntry(result.data.seq, data.kind, data.key, data.record)
    log('commit.' + data.kind, row)
  }
  return result
}
const decide = shared.jev.processor
shared.jev.processor = async (event,data) => {
  const result = decide(event,data)
  if (event === 'decide') {
    const decision = {visit:current.number, person:owner, title:data.state.report.title,
      candidates:data.state.issues.map(({id,title,component})=>({id,title,component})),
      model:result.data.model, answers:result.data.answers}
    classifier.calls++
    classifier.decisions.unshift(decision)
    classifier.decisions.length = Math.min(3,classifier.decisions.length)
    log('decided', {title:decision.title, ...decision.answers.duplicate})
    // The stand-in otherwise retains every question for the lifetime of the process.
    shared.jev.requests.length = shared.jev.answers.length = 0
    await show('classifier','support')
    await wait(beat)
  }
  return result
}

// Copy structured tool data only. Never send credentials or whole account responses to the reader.
function publicReply(reply) {
  const fields = ['answer','id','repo','title','component','kind','state','count','minutes','matchedBy']
  const result = Object.fromEntries(fields.filter(k=>reply[k]!=null).map(k=>[k,reply[k]]))
  if(reply.workaround?.text) result.workaround = reply.workaround.text
  return result
}
const host = new Host(charts, {system:'desk',clock:new SimulatedClock(),ioProcessors:{
  'urn:findings': {receive:observe},
  'urn:support': {receive(send) {
    // Save only our own copy. The I/O batch ends when this handler returns.
    sends.push({session:send.session, tool:send.event, args:structuredClone(send.data)})
  }}
}})
async function open(rebuild) {
  service = await stack({data:null, shared, rebuild})
  for (const role of ['ann','cy','bob']) {
    tokens[role]=(await service.signIn('code-'+role)).access_token
  }
}

// Inspect only the lab's people and monitor. No verdict reads these snapshots.
async function snapshot(name) {
  const actor = actors[name]
  const {value} = await actor.state()
  const {variables} = await actor.context()
  return {state:value, context:variables, session:String(actor.id)}
}
async function show(active, via) {
  await host.idle()
  panels[owner] = await snapshot(owner)
  panels.monitor = await snapshot('monitor')
  current.active = active
  current.via = via
  current.panels = structuredClone(panels)
  checkpoint()
}
async function act(event,data={}) {
  const actor=actors[owner]
  actor.send(event,data)
  await host.idle()
  let reply
  while(sends.length) {
    const {session,tool,args} = sends.shift()
    assert.equal(session,actor.id)
    log('call.'+tool,args)
    await show(owner,'support')
    await wait(beat)
    const result = await service.tool(tokens[owner],tool,args)
    assert.ok(result.answer,'missing tool answer for '+tool)
    reply=publicReply(result)
    if (tool!=='get_issue') {
      await show('ledger','support')
      await wait(beat)
    }
    log('reply.'+reply.answer,reply)
    if(reply.answer==='issue') panels.support=reply
    if(['issue','counted'].includes(reply.answer)) monitor.send('reply.'+reply.answer,reply)
    actor.send(reply.answer,reply)
    await show(['issue','counted'].includes(reply.answer)?'monitor':owner,'support')
    assert.deepEqual(service.faults,[])
    await wait(beat)
  }
  return reply
}

async function visit() {
  const first = !state.issue
  const edit = !first && (!state.advice || draw(100)<18)
  const introduce = !first && !edit && !classifier.calls
  owner = first?'ann':edit?'bob':introduce?'cy':pick(['ann','cy'])
  const route = first?'encounter':edit?'review':introduce?'paraphrase':
    pick(['link','describe','paraphrase','paraphrase','link'])
  current = {number:++state.visits, person:owner, route, started:Date.now(), trace:[], checks:0, findings:[]}
  state.recent.unshift(current)
  state.recent.length = Math.min(20,state.recent.length)
  refusals=0
  if (first) {
    const read=await act('encounter',problem)
    state.issue=read.id
  } else if (edit) {
    const read=await act('review',{id:state.issue})
    if(read.state==='new') await act('accept')
    const text=pick(advice.filter(t=>t!==read.workaround))
    const reply=await act('share',{text})
    assert.equal(reply.answer,'noted')
    state.advice=text
  } else {
    const read=await act('open',{id:state.issue})
    assert.equal(read.answer,'issue')
    const data={minutes:draw(51)+5}
    if(route==='paraphrase') data.title=pick(variants)
    let answer=await act(route,data)
    for(let retry=1;answer.answer==='failed' && retry<=2;retry++){
      log('retry',{retry})
      answer=await act('retry')
    }
    assert.equal(answer.answer,'issue')
    assert.equal(current.trace.filter(row=>row.event==='commit.counted').length,1)
    assert.ok(current.trace.some(row=>row.event==='reply.counted'))
  }
  assert.equal(current.checks,first||edit?1:3)
  if(current.findings.length){
    await service.support.close()
    await open(true)
    log('rebuilt')
  }
  current.completed=Date.now()
  await show(null,null)
}
try {
  for(const role of ['ann','cy','bob','monitor']){
    actors[role]=host.spawn(role==='monitor'?'receipts':role==='bob'?'editor':'visitor')
  }
  monitor=actors.monitor
  if(state.recent[0] && !state.recent[0].completed){
    state.recent[0].interrupted=true
    if(state.lastIncident?.number===state.recent[0].number) state.lastIncident=state.recent[0]
  }
  state.issue=null
  let seen=0
  const history=catalog.database.prepare('SELECT seq, kind, key, record FROM ledger ORDER BY seq')
  for(const row of history.iterate()){
    if(row.kind==='filed') state.issue ??= row.key
    if(!['filed','counted','triaged','workaround','decided'].includes(row.kind))continue
    if(row.kind!=='decided') assert.equal(row.key,state.issue)
    const record=JSON.parse(row.record)
    if(row.kind==='workaround') state.advice=record.text
    rememberEntry(row.seq,row.kind,row.key,record)
    if(++seen%128===0) await host.idle()
  }
  await host.idle()
  await open(Boolean(state.issue))
  panels={ledger,classifier,support:null}
  for(const name of Object.keys(actors))panels[name]=await snapshot(name)
  for(let i=0;i<limit;i++){
    await visit()
    if(i+1<limit)await wait(beat*(1+draw(3)))
  }
} finally {
  await host.close()
  await service?.support.close()
  catalog.close()
}
