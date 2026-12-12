// One writer, one continuing support installation. The reader consumes only desk.json.
import { existsSync, mkdirSync, readFileSync, renameSync, writeFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { setTimeout as wait } from 'node:timers/promises'
import { randomInt, createHash } from 'node:crypto'
import { people, journey } from './journeys.mjs'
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
const beat = Number(process.env.VERIFY_BEAT_MS || 1450)
const limit = Number(process.env.VERIFY_VISITS || Infinity)
// Tests can repeat a specific workload. The live desk draws fresh choices.
let seed = Number(process.env.VERIFY_SEED)
function draw(size) {
  if (!Number.isFinite(seed)) return randomInt(size)
  seed = (Math.imul(seed,1664525)+1013904223) >>> 0
  return Math.floor(seed / 4294967296 * size)
}
const catalog = new Catalog(resolve(dir, 'support.sqlite'))
const shared = {catalog, github: new FakeGitHub(), jev: new FakeJev(),
  blobs: new MemoryBlobs({secret:'test', base:BASE})}
const charts = compileCharts(['visitor','editor','audit'].map(name => ({
  name: name.split('/').at(-1) + '.scxml',
  text: readFileSync(new URL(name + '.scxml', import.meta.url), 'utf8')
})), {warningsAsErrors:true})
state.minute ??= 0
state.people ??= people(state.minute)
const head=()=>shared.github.commits[1002].at(-1).sha
state.commits ??= []
function push(message){
  const sha=createHash('sha1').update(message+'-'+current.number).digest('hex')
  shared.github.commit(1002,sha,message)
  state.commits.push(sha)
  return sha
}
function patch(issue){
  const sha=push('Fix '+issue.title)
  log('push',{id:issue.id,sha})
  return sha
}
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
  } else {
    if (!current.findings.length) state.incidents++
    current.findings.push({event, ...data})
    state.lastIncident = current
    if(data.from)state.cause=state.recent.find(v=>v.number===data.from)
  }
  log(event, data)
}
function rememberEntry(seq, kind, id, record) {
  const entry = {seq, kind, id, by:typeof record.reporter==='string'?record.reporter:record.reporter?.login ?? record.caller ?? record.by,
    minutes:record.minutes, text:record.text, title:record.title, sha:record.sha}
  ledger.entries.unshift(entry)
  ledger.entries.length = Math.min(6,ledger.entries.length)
  if(kind==='filed') state.issue ??= id
  if(kind!=='decided')monitor.send('commit.' + kind, entry)
  return entry
}
const write = catalog.processor
catalog.processor = (event, data) => {
  if (event !== 'ledger.append') return write(event,data)
  const chance={counted:23,fixed:12}[data.kind]
  if (chance && refusals < 2 && draw(100)<chance) {
    refusals++
    ledger.refused++
    const refusal={visit:current.number,id:data.key, kind:data.kind, minutes:data.record.minutes, sha:data.record.sha}
    ledger.lastRefusal = {person:owner, ...refusal}
    log('refused', refusal)
    monitor.send('refused.'+data.kind,refusal)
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
  const fields = ['answer','id','repo','title','component','kind','state','count','minutes','matchedBy',
    'reason','valid','sha','advice','commit','checked']
  const result = Object.fromEntries(fields.filter(k=>reply[k]!=null).map(k=>[k,reply[k]]))
  if(reply.workaround) result.workaround = reply.workaround.text ?? reply.workaround
  if(reply.fix)result.fix=reply.fix.sha ?? reply.fix
  if(reply.issues){
    result.answer='list'
    result.issues=reply.issues.map(publicReply)
  }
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
  const epoch=state.minute*60000
  const wall=service.support.wallNow.bind(service.support)
  service.support.wallNow=()=>wall()+epoch
  for (const role of ['ann','cy','bob']) {
    tokens[role]={...await service.signIn('code-'+role),since:state.minute}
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
  state.reports=panels.monitor.context.reports
  state.minutes=panels.monitor.context.minutes
  panels.people=state.people
  current.active = active
  current.via = via
  current.panels = structuredClone(panels)
  checkpoint()
}
async function act(event,data={}) {
  const actor=actors[owner]
  actor.send(event,data)
  await host.idle()
  if(!sends.length){
    assert.ok(['begin','leave','prepare','try','resolved','blocked'].includes(event),'No request for '+event)
    if(event==='try'){
      await show(owner,null)
      await wait(beat)
    }
    return
  }
  assert.equal(sends.length,1)
  const {session,tool,args}=sends.shift()
  assert.equal(session,actor.id)
  log('call.'+tool,args)
  await show(owner,'support')
  await wait(beat)
  const result=await service.tool(tokens[owner].access_token,tool,args)
  const reply=publicReply(result)
  assert.ok(reply.answer,'missing tool answer for '+tool)
  if(!['get_issue','known_issues'].includes(tool)){
    await show('ledger','support')
    await wait(beat)
  }
  for(const item of result.sinceYourLastVisit??[]){
    const news=publicReply(item)
    state.people[owner].news=news
    if(news.state==='fixed' && owner!=='bob')state.people[owner].inbox=news
    log('notice.'+news.state,news)
    monitor.send('notice.'+news.state,news)
  }
  log('reply.'+reply.answer,reply)
  if(reply.answer==='issue'){
    panels.support=reply
    panels.board[reply.id]=reply
  }
  for(const item of reply.issues??[]){
    panels.board[item.id]=item
    monitor.send('reply.listing',item)
  }
  monitor.send('reply.'+reply.answer,reply)
  actor.send(reply.answer,reply)
  await show(['issue','list','counted'].includes(reply.answer)?'monitor':owner,'support')
  assert.deepEqual(service.faults,[])
  await wait(beat)
  return reply
}

async function visit() {
  const team=state.people
  owner=Object.keys(team).sort((a,b)=>team[a].due-team[b].due)[0]
  const person=team[owner]
  const elapsed=Math.max(0,person.due-state.minute)
  state.minute+=elapsed
  current={number:++state.visits,person:owner,minute:state.minute,started:Date.now(),trace:[],checks:0,findings:[]}
  state.recent.unshift(current)
  state.recent.length=Math.min(20,state.recent.length)
  refusals=0
  await service.advance(elapsed*60000)
  if(state.minute >= (state.releaseDue??180)){
    const sha=push('Update dependencies on main')
    log('release',{sha})
    state.releaseDue=state.minute+140+draw(150)
  }
  if(state.minute-tokens[owner].since>=59){
    const renewed=await service.gateway.refresh({refreshToken:tokens[owner].refresh_token})
    assert.equal(renewed.status,200)
    tokens[owner]={...renewed,since:state.minute}
    log('renewed')
  }
  const explain=text=>log('decision',{text})
  await journey({person,peer:owner==='ann'?team.cy:team.ann,visit:current,act,explain,draw,head,patch})
  await act('leave')
  if(current.findings.length){
    for(const id of new Set(current.findings.filter(f=>f.event==='unpublishedFix').map(f=>f.id))){
      const page=publicReply(await service.tool(null,'get_issue',{id}))
      log('probe.issue',page)
      panels.board[id]=page
      monitor.send('reply.issue',page)
      await show('monitor','support')
      await wait(beat)
    }
    await service.support.close()
    await open(true)
    log('rebuilt')
  }
  current.completed=Date.now()
  await show(null,null)
}
try {
  for(const role of ['ann','cy','bob','monitor']){
    actors[role]=host.spawn(role==='monitor'?'audit':role==='bob'?'editor':'visitor')
  }
  monitor=actors.monitor
  if(state.recent[0] && !state.recent[0].completed){
    state.recent[0].interrupted=true
    if(state.lastIncident?.number===state.recent[0].number) state.lastIncident=state.recent[0]
  }
  state.issue=null
  let seen=0
  const restored=new Set(state.commits)
  const history=catalog.database.prepare('SELECT seq, kind, key, record FROM ledger ORDER BY seq')
  for(const row of history.iterate()){
    if(!['filed','counted','triaged','workaround','decided','fixed','regressed','closed'].includes(row.kind))continue
    const record=JSON.parse(row.record)
    if(row.kind==='fixed' && !restored.has(record.sha))state.commits.push(record.sha)
    rememberEntry(row.seq,row.kind,row.key,record)
    if(++seen%128===0) await host.idle()
  }
  await host.idle()
  for(const sha of state.commits)shared.github.commit(1002,sha,'Earlier change on main')
  await open(Boolean(state.issue))
  panels={ledger,classifier,support:last?.support??null,board:structuredClone(last?.board??{})}
  for(const name of Object.keys(actors))panels[name]=await snapshot(name)
  for(let i=0;i<limit;i++){
    await visit()
    if(i+1<limit)await wait(beat*2)
  }
} finally {
  await host.close()
  await service?.support.close()
  catalog.close()
}
