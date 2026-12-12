// Feed one instance per (post, reader). All times are milliseconds on the same clock.
import { createRequire } from 'node:module'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
const load=createRequire(new URL('../../../../tinyactors-support/package.json',import.meta.url))
const {Host,compileCharts,SimulatedClock}=await import(load.resolve('@tinyactors/node'))
const charts=compileCharts([{name:'embargo.scxml',text:readFileSync(new URL('embargo.scxml',import.meta.url),'utf8')}],{warningsAsErrors:true})
export const channels=['email','web','rss','push','preview']

// Drain one reader at a time so each finding retains its causal reader.
export function watch(report){
  let reader,completed=0
  const host=new Host(charts,{system:'embargo',clock:new SimulatedClock(),onDone(){completed++},ioProcessors:{
    'urn:findings':{receive(send){
      report({reader,event:send.event,...structuredClone(send.data??{})})
    }}
  }})
  const actors=new Map()
  return {
    async send(name,event,data){
      reader=name
      if(event==='scheduled')actors.set(name,host.spawn('embargo'))
      const actor=actors.get(name)
      const before=completed
      actor.send(event,{...data,reader})
      await host.idle()
      if(event==='deadline' && completed!==before+1)throw Error('Monitor did not finish')
      if(event==='scheduled' && (await actor.state()).value!=='watching')throw Error('Monitor did not start')
    },
    close:()=>host.close()
  }
}

export async function verify({original,requested,decision,promised,readers,complete=true}){
  const findings=[]
  const monitor=watch(f=>findings.push(f))
  try{
    if(!['confirmed','refused'].includes(decision)||!readers.length)throw Error('No definite decision or audience')
    for(const {reader,entries,eligible} of readers){
      await monitor.send(reader,'scheduled',{at:original})
      await monitor.send(reader,decision,{requested,promised})
      const ids=new Set()
      for(const entry of entries){
        if(!channels.includes(entry.channel)||!Number.isSafeInteger(entry.at)||!entry.id)throw Error('Invalid observation')
        if(ids.has(entry.id))continue
        ids.add(entry.id)
        await monitor.send(reader,'visible',entry)
      }
      if(complete)await monitor.send(reader,'deadline',{eligible,channels})
    }
    return {verdict:findings.length?'failed':complete?'passed':'inconclusive',findings}
  }finally{ await monitor.close() }
}

// Deliberately small model of the two possible orders between a claim and a postponement.
const minute=60000
export async function exercise({policy='guarded',handoff=false,channel='email',complete=true}={}){
  const original=540*minute, requested=720*minute
  const confirmed=!(handoff && policy==='guarded')
  const decision=confirmed?'confirmed':'refused'
  const release=confirmed?requested:original
  const entries=[]
  const trace=[
    ['08:00','Alice schedules the post for 09:00.'],
    ['08:55',handoff?'The provider takes an irrevocable job for 09:00.':'A worker prepares a job with schedule version 1.'],
    ['08:58',confirmed?'Alice sees “Postponed until noon”.':'Alice sees “Too late to postpone”. The original time stands.'],
    ['08:59','A deployment replaces the worker. The old job survives.']
  ]
  const record=(name,at)=>entries.push({id:String(entries.length+1),at,channel:name})
  if(confirmed && (handoff || policy==='stale')){
    record(channel,original)
    trace.push(['09:00','Charlie can see the post via '+channel+'.'])
  }else if(confirmed){
    trace.push(['09:00','The worker checks the schedule and discards the obsolete job.'])
  }
  if(policy!=='silence'){
    for(const name of channels)record(name,release)
    trace.push([confirmed?'12:00':'09:00','The scheduled release reaches all five channels.'])
  }
  trace.push([confirmed?'12:20':'09:20',complete?'The observation window closes.':'A gap in the evidence prevents a clean verdict.'])
  const result=await verify({original,requested,decision,promised:release,complete,
    readers:[{reader:'Charlie',eligible:true,entries}]})
  return {policy,handoff,channel,decision,trace,...result}
}
export async function examples(){
  return Promise.all([
    exercise({policy:'stale'}),exercise({policy:'guarded'}),
    exercise({policy:'stale',handoff:true}),exercise({handoff:true}),
    exercise({policy:'silence'}),exercise({policy:'stale',channel:'preview'}),exercise({complete:false})
  ])
}
if(process.argv[1]===fileURLToPath(import.meta.url)){
  console.log(JSON.stringify(await examples()))
}
