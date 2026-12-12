// External client. It only knows the staging HTTP contract and the test accounts.
import { fork } from 'node:child_process'
import { randomUUID } from 'node:crypto'
import { mkdtempSync, readFileSync, rmSync, statSync } from 'node:fs'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { once } from 'node:events'
import { setTimeout as sleep } from 'node:timers/promises'
import { channels, watch } from './embargo.mjs'
import { author } from './author.mjs'
import { postpone } from './postpone.mjs'

const args=process.argv.slice(2)
const readers=['Charlie','Dana','Eli']
const names=['Alice',...readers]
const trace=[], findings=[]
const stream=args.at(-1)==='--events'
if(stream)args.pop()
function note(label,detail){
  const row=[label,detail]
  trace.push(row)
  if(stream)console.log(JSON.stringify({row}))
}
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
  let instance
  for(const name of names){
    const me=await call(name,'/me')
    if(name==='Alice' && /^[0-9a-f]{8}$/.test(me.instance) && Number.isSafeInteger(me.started)){
      instance=me.instance
      note('Connected','Superstack '+instance+' · running since '+new Date(me.started).toISOString())
    }
    requireEvidence(me.name===name && me.tenant==='book-test' && me.delivery==='capture' &&
      me.role===(name==='Alice'?'author':'subscriber'))
  }
  note('Accounts','Authenticated Alice, Charlie, Dana and Eli in a capture-only tenant.')
  const {id}=await call('Alice','/publications','POST',{})
  requireEvidence(typeof id==='string' && /^[a-zA-Z0-9_-]{1,100}$/.test(id))
  const pub='/publications/'+id
  const title='Tides '+randomUUID()
  const members=new Set()
  const seen=new Map(readers.map(name=>[name,new Map()]))
  let start,original,requested,post
  const now=async()=>{
    const me=await call('Alice','/me')
    requireEvidence(Number.isSafeInteger(me.now))
    return me.now
  }
  const monitor=watch(f=>{
    findings.push(f)
    note('Finding',[f.reader,f.event,f.channel].filter(Boolean).join(' · '))
  })
  const alice=author(async(tool,args)=>{
    if(tool==='schedule'){
      original=args.due
      const scheduled=await call('Alice',pub+'/schedule','POST',{title,due:original})
      post=scheduled.post
      requireEvidence(typeof post==='string' && post && scheduled.due===original)
      for(const reader of readers)await monitor.send(reader,'scheduled',{post,at:original})
      note('Scheduled','Alice scheduled a post for +'+(original-start)+' ms. Three monitors are watching.')
      return scheduled
    }
    requireEvidence(tool==='postpone' && args.post===post)
    requested=args.due
    const reply=await call('Alice',pub+'/postpone','POST',args)
    requireEvidence(reply.decision==='confirmed' && Number.isSafeInteger(reply.due) && await now()<original)
    note('Confirmed','Alice asked for +'+(requested-start)+' ms. Superstack promised +'+(reply.due-start)+' ms.')
    for(const reader of readers)await monitor.send(reader,'confirmed',{post,requested,promised:reply.due})
    if(reboot){
      await reboot()
      call=config(file)
      requireEvidence(await now()<original)
      note('Restart','Replaced the server process before the old timer fired.')
    }
    return reply
  })
  let finished=false
  async function collect({through,final}){
    const remaining=through-await now()
    requireEvidence(remaining<30000)
    if(remaining>0)await sleep(remaining+50)
    requireEvidence(await now()>=through)
    for(const reader of readers){
      const log=await call(reader,pub+'/observations')
      requireEvidence(log.reader===reader && log.complete===true && Number.isSafeInteger(log.through) &&
        log.through>=through && Array.isArray(log.entries))
      const prior=seen.get(reader)
      const byID=new Map()
      for(const e of log.entries){
        requireEvidence(e.post===post && e.name===reader && e.title===title && typeof e.id==='string' && e.id &&
          channels.includes(e.channel) && !byID.has(e.id) && Number.isSafeInteger(e.at) && e.at>=start && e.at<=log.through)
        byID.set(e.id,e)
      }
      for(const [id,e] of prior){
        const current=byID.get(id)
        requireEvidence(current?.at===e.at && current.channel===e.channel)
      }
      const fresh=log.entries.filter(e=>!prior.has(e.id) && e.at<=through)
      note(reader,fresh.map(e=>e.channel+' +'+(e.at-start)+' ms').join(' · ')||'No new copies through +'+(through-start)+' ms.')
      for(const entry of fresh){
        prior.set(entry.id,entry)
        await monitor.send(reader,'visible',entry)
      }
      if(final)await monitor.send(reader,'deadline',{post,eligible:members.has(reader),channels})
    }
    if(final){
      finished=true
      note('Monitors','All three readers checked through +'+(through-start)+' ms.')
    }
  }
  async function visit(name,tool,args){
    if(name==='Alice' && tool==='clock'){
      start=await now()
      return {now:start}
    }
    if(name==='observer' && tool==='collect')return collect(args)
    requireEvidence(readers.includes(name) && ['subscribe','unsubscribe'].includes(tool))
    const active=tool==='subscribe'
    const result=await call(name,pub+'/membership','PUT',{active})
    requireEvidence(result.active===active && Number.isSafeInteger(result.at))
    if(requested)requireEvidence(result.at>original && result.at<requested)
    if(active)members.add(name)
    else members.delete(name)
    note(name,(active?'Subscribed':'Unsubscribed')+(start?' at +'+(result.at-start)+' ms.':'.'))
    return result
  }
  try{
    note('Publication','Created a private publication for this run · '+id.slice(0,8))
    await postpone({act:alice.act,call:visit})
    requireEvidence(finished)
    if(instance && !reboot){
      const me=await call('Alice','/me')
      note('Service',me.instance===instance?'Still connected to Superstack '+instance+'.':'The service instance changed during this run.')
    }
  }finally{
    const prior=step
    try{
      const cleanup=await call('Alice',pub,'DELETE')
      requireEvidence(cleanup.removed===true)
      note('Cleanup','Removed this run’s publication and captured messages.')
      step=prior
    }finally{await Promise.all([alice.close(),monitor.close()])}
  }
  return {verdict:findings.length?'failed':'passed',findings,trace}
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
  note('Stopped',step+' did not supply the evidence required for this run.')
  console.log(JSON.stringify({verdict:findings.length?'failed':'inconclusive',trace,findings}))
  process.exitCode=findings.length?1:3
}
