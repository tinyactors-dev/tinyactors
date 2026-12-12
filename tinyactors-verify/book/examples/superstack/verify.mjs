// External client. It only knows the staging HTTP contract and the test accounts.
import { fork } from 'node:child_process'
import { randomUUID } from 'node:crypto'
import { mkdtempSync, readFileSync, rmSync, statSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { once } from 'node:events'
import { setTimeout as sleep } from 'node:timers/promises'
import { verify } from './embargo.mjs'

const args=process.argv.slice(2)
const readers=['Charlie','Dana','Eli']
const names=['Alice',...readers]
const trace=[]
let step='Configuration'
function requireEvidence(condition){
  if(!condition)throw Error('Insufficient evidence')
}
function config(file){
  requireEvidence((statSync(file).mode & 0o077)===0)
  const {url,accounts,tenant}=JSON.parse(readFileSync(file))
  const target=new URL(url)
  requireEvidence(target.origin===url && (target.protocol==='https:' ||
    target.protocol==='http:' && target.hostname==='127.0.0.1'))
  requireEvidence(tenant==='book-test' && names.every(n=>typeof accounts[n]==='string' && accounts[n].length>0))
  requireEvidence(new Set(names.map(n=>accounts[n])).size===names.length)
  return async (name,path,method='GET',body)=>{
    step=method+' '+path.split('/').at(-1)+' as '+name
    const response=await fetch(url+path,{
      method,redirect:'error',signal:AbortSignal.timeout(4000),
      headers:{Authorization:'Bearer '+accounts[name],'Content-Type':'application/json'},
      body:JSON.stringify(body)
    })
    requireEvidence(response.ok)
    return response.json()
  }
}

async function run(file,reboot){
  let call=config(file)
  for(const name of names){
    const me=await call(name,'/me')
    requireEvidence(me.name===name && me.tenant==='book-test' && me.delivery==='capture' &&
      me.role===(name==='Alice'?'author':'subscriber'))
  }
  trace.push(['Accounts','Authenticated Alice, Charlie, Dana and Eli in a capture-only tenant.'])
  const {id}=await call('Alice','/publications','POST',{})
  requireEvidence(typeof id==='string' && /^[a-zA-Z0-9_-]{1,100}$/.test(id))
  const pub='/publications/'+id
  const title='Tides '+randomUUID()
  const member=async(name,active)=>{
    const result=await call(name,pub+'/membership','PUT',{active})
    requireEvidence(result.active===active && Number.isSafeInteger(result.at))
    return result.at
  }
  let result
  try{
    await member('Charlie',true)
    await member('Dana',true)
    const now=async()=>{
      const me=await call('Alice','/me')
      requireEvidence(Number.isSafeInteger(me.now))
      return me.now
    }
    const waitUntil=async time=>{
      const remaining=time-await now()
      requireEvidence(remaining<30000)
      if(remaining>0)await sleep(remaining+50)
      requireEvidence(await now()>=time)
    }
    const start=await now()
    const original=start+3000, requested=start+6000, deadline=requested+1000
    const scheduled=await call('Alice',pub+'/schedule','POST',{title,due:original})
    const post=scheduled.post
    requireEvidence(typeof post==='string' && post && scheduled.due===original)
    const reply=await call('Alice',pub+'/postpone','POST',{post,due:requested})
    requireEvidence(reply.decision==='confirmed' && Number.isSafeInteger(reply.due) && await now()<original)
    trace.push(['+0 s','Alice requested a move from +3 s to +6 s. The service confirmed.'])
    if(reboot){
      await reboot()
      call=config(file)
      requireEvidence(await now()<original)
      trace.push(['Restart','Replaced the server process before the old timer fired.'])
    }
    const observations=async reader=>{
      const log=await call(reader,pub+'/observations')
      requireEvidence(log.reader===reader && log.complete===true && Number.isSafeInteger(log.through) && Array.isArray(log.entries))
      for(const e of log.entries){
        requireEvidence(e.post===post && e.name===reader && e.title===title && typeof e.id==='string' &&
          Number.isSafeInteger(e.at) && e.at>=start && e.at<=log.through)
      }
      return log
    }
    await waitUntil(original+250)
    const early=new Map()
    for(const reader of readers)early.set(reader,(await observations(reader)).entries)
    const count=[...early.values()].flat().length
    trace.push(['+3 s',count?count+' early insertions observed.':'No reader saw the post at the original cutoff.'])
    const left=await member('Dana',false)
    const joined=await member('Eli',true)
    requireEvidence(left>original && left<requested && joined>original && joined<requested)
    trace.push(['Audience','Dana left and Eli joined between the two scheduled times.'])
    await waitUntil(deadline)
    const evidence=[]
    for(const reader of readers){
      const {entries,through}=await observations(reader)
      requireEvidence(through>=deadline)
      const byID=new Map(entries.map(e=>[e.id,e]))
      requireEvidence(byID.size===entries.length && early.get(reader).every(e=>{
        const final=byID.get(e.id)
        return final && final.at===e.at && final.channel===e.channel
      }))
      const observed=entries.filter(e=>e.at<=deadline)
      evidence.push({reader,eligible:reader!=='Dana',entries:observed})
      trace.push([reader,observed.map(e=>e.channel+' +'+(e.at-start)+' ms').join(' · ')||'No copies through the deadline.'])
    }
    result=await verify({original,requested,decision:reply.decision,promised:reply.due,readers:evidence})
  }finally{
    const prior=step
    const cleanup=await call('Alice',pub,'DELETE')
    requireEvidence(cleanup.removed===true)
    trace.push(['Cleanup','Removed this run’s publication and captured messages.'])
    step=prior
  }
  return {...result,trace}
}

async function demo(stale){
  const dir=mkdtempSync(join(tmpdir(),'verify-postpone-'))
  let child
  const stop=async()=>{
    if(child && child.exitCode===null && !child.signalCode){
      const exited=once(child,'exit')
      child.kill()
      await exited
    }
  }
  const start=async()=>{
    child=fork(new URL('reference.mjs',import.meta.url),stale?['--stale']:[],{
      env:{SUPERSTACK_TEST_DIR:dir,NODE_NO_WARNINGS:'1'},stdio:['ignore','ignore','inherit','ipc']
    })
    const signal=AbortSignal.timeout(4000)
    const ready=await Promise.race([
      once(child,'message',{signal}).then(([message])=>message.ready),
      once(child,'exit',{signal}).then(()=>false)
    ])
    requireEvidence(ready)
  }
  try{
    await start()
    return await run(join(dir,'accounts.json'),async()=>{await stop();await start()})
  }finally{
    await stop()
    rmSync(dir,{recursive:true,force:true})
  }
}
try{
  let result
  if(args.length===2 && args[0]==='--config')result=await run(args[1])
  else if(!args.length || args.length===1 && args[0]==='--stale')result=await demo(args.length===1)
  else throw Error('Use --config FILE or --stale')
  console.log(JSON.stringify(result))
  process.exitCode=result.verdict==='passed'?0:result.verdict==='failed'?1:3
}catch{
  trace.push(['Stopped',step+' did not supply the evidence required for this run.'])
  console.log(JSON.stringify({verdict:'inconclusive',trace,findings:[]}))
  process.exitCode=3
}
