// A finite model. All times are minutes since 09:00.
// The sender sees the result of submit(), never the mailbox or dedup table.
export const policies = {
  retry: 'Send again', stop: 'Stop on timeout', stable: 'Reuse the delivery key',
  rotate: 'Change keys on deploy', expire: 'Forget keys after 10 minutes'
}
export const key = id => 'field-notes/42/' + id
export function campaign({size=10000, policy='retry', lost='reply', redeploy=true,
  audience='snapshot', edit=false, recover=13}={}) {
  if(![3,10000].includes(size) || !Object.hasOwn(policies,policy) ||
     !['reply','request'].includes(lost) || !['snapshot','current','frozen'].includes(audience) ||
     !Number.isInteger(recover) || recover<11 || recover>20) throw Error('Invalid experiment')
  const first=size===3?1:3412, charlie=first+1
  const leaving=size===3?1:17, joining=size===3?1:42
  const initial=Array.from({length:size},(_,i)=>i+1)
  const members=new Set(initial)
  const jobs=new Map(), expected=new Set(), inbox=new Map(), accepted=new Map()
  const history=[], sender=[], observations=[]
  const record=(time,event,detail)=>history.push({time,event,detail})
  const observe=(time,name,data)=>observations.push({time,name,data:{key:key(charlie),...data}})
  let revision=1
  function enqueue(id){
    jobs.set(id,{id,version:revision,status:'pending',token:key(id)})
  }
  for(const id of initial){
    enqueue(id)
    expected.add(id)
  }
  record(0,'Alice publishes','Field Notes · Post 42 · Revision 1')
  observe(0,'expected',{version:1})
  function submit({id,token,version},time,fault){
    if(fault==='request')return 'timeout'
    const ttl=policy==='expire'?10:1440
    const remembers=['stable','rotate','expire'].includes(policy) && time-accepted.get(token)<ttl
    if(!remembers){
      accepted.set(token,time)
      // Exactly one arrival per new acceptance in this model.
      const messages=inbox.get(id)??[]
      messages.push({time,version,token})
      inbox.set(id,messages)
      if(id===charlie)observe(time,'mail.arrived',{version})
    }
    if(id===charlie)record(time,remembers?'Gateway recognizes the key':'Gateway accepts a message',
      remembers?'No new message enters the mailbox.':'Charlie receives revision '+version+'.')
    return fault==='reply'?'timeout':'ack'
  }
  function attempt(job,time,fault){
    const version=edit?revision:job.version
    if(job.id===charlie)record(time,'Worker sends',job.token+' · Revision '+version)
    const result=submit({...job,version},time,fault)
    if(job.id===charlie){
      sender.push({time,token:job.token,result})
      record(time,result==='timeout'?'Worker times out':'Worker gets a receipt',
        result==='timeout'?'No reply arrived.':'This request is settled.')
    }
    job.status=result==='ack'?'done':'uncertain'
  }
  for(let id=1;id<=first;id++)attempt(jobs.get(id),1)
  record(1,'First batch acknowledged',first.toLocaleString('en-US')+' receipts')
  attempt(jobs.get(charlie),2,lost)
  record(2,'Gateway goes offline','Workers pause further sends.')
  revision=2
  record(4,'Alice edits the post','The website now shows revision 2.')
  for(let id=charlie+1;id<=charlie+leaving;id++){
    members.delete(id)
    expected.delete(id)
  }
  for(let i=1;i<=joining;i++)members.add(size+i)
  record(6,'Subscriptions change',leaving+' leave before acceptance. '+joining+' join after publication.')
  if(redeploy){
    // Replace worker memory with a copy of the last durable records.
    const saved=JSON.stringify([...jobs.values()])
    jobs.clear()
    for(const job of JSON.parse(saved)){
      if(policy==='rotate')job.token+='/v2'
      jobs.set(job.id,job)
    }
    record(10,'New workers start','The gateway and mailboxes keep their history.')
  }
  if(audience==='current')for(const id of members)if(!jobs.has(id))enqueue(id)
  record(recover,'Gateway recovers','Pending jobs can run again.')
  for(const job of jobs.values()){
    if(job.status==='done')continue
    if(job.status==='uncertain' && policy==='stop'){
      record(recover,'Worker stops','Charlie’s outcome remains unknown to the sender.')
      continue
    }
    if(audience!=='frozen' && !members.has(job.id))continue
    attempt(job,recover)
  }
  // Independent oracle. Do not infer arrivals from jobs or acknowledgements.
  const violations={missing:[],duplicate:[],unwanted:[],changed:[]}
  for(const id of expected)if(!inbox.has(id))violations.missing.push(id)
  let copies=0
  for(const [id,mail] of inbox){
    copies+=mail.length
    if(!expected.has(id))violations.unwanted.push(id)
    if(mail.length>1)violations.duplicate.push(id)
    if(expected.has(id)&&mail.some(m=>m.version!==1))violations.changed.push(id)
  }
  observe(20,'deadline',{})
  record(20,'Mailbox audit','All arrivals through 09:20 are visible.')
  return {charlie,expected:expected.size,copies,recipients:inbox.size,mail:inbox.get(charlie)??[],
    violations,history,sender,observations}
}
