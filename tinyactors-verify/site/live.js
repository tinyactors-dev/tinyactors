const deskNode = id => document.querySelector('#'+id)
const stamp = ms => new Date(ms).toLocaleTimeString([], {hour12:false})
let frozen = false, snapshot, selected
function describe(row){
  switch(row.event){
    case 'call.get_issue':return 'Ann’s agent opens the issue.'
    case 'call.report_issue':return `The agent reports ${row.minutes} minutes lost.`
    case 'refused':return 'The lab refuses the write before anything is saved.'
    case 'reply.failed':return 'The tracker says it could not save the report.'
    case 'retry':return 'The agent tries the same report again.'
    case 'commit.filed':return 'The database saves Ann’s first report.'
    case 'commit.counted':return `The database saves one report for ${row.minutes} minutes.`
    case 'reply.filed':return 'The tracker returns a link to the new issue.'
    case 'reply.counted':return `The receipt says ${row.count} reports.`
    case 'reply.issue':return `The issue page shows ${row.count} ${row.count===1?'report':'reports'} and ${row.minutes} minutes.`
    case 'checked':return `The monitor compares the ${row.reply==='reply.issue'?'page':'receipt'} with its count of ${row.reports}.`
    case 'wrongCount':return `Count mismatch. Expected ${row.expected}, saw ${row.observed}.`
    case 'wrongMinutes':return `Time mismatch. Expected ${row.expected} minutes, saw ${row.observed}.`
    case 'rebuilt':return 'The lab rebuilds the tracker from saved reports.'
    default:return row.event
  }
}
function button(label,fn){
  const b=document.createElement('button')
  b.textContent=label
  b.onclick=fn
  return b
}
function inspect(v){
  selected=v
  frozen=true
  paint()
  deskNode('visit').scrollIntoView({block:'start'})
}
function paint(){
  if(!snapshot)return
  const s=snapshot
  const stale=s.age>20000
  const latest=s.recent[0]
  const v=selected||latest
  const status=deskNode('health')
  status.textContent=frozen?'View paused':stale?'No recent activity':'● Live · updated '+stamp(s.updated)
  status.className=stale?'bad':''
  deskNode('pause').textContent=frozen?'Resume live':'Pause view'
  deskNode('follow').hidden=!frozen
  for(const key of ['reports','checks','incidents'])deskNode(key).textContent=(s[key]??0).toLocaleString()
  deskNode('age').textContent='Issue #1 · Totals since '+new Date(s.since).toLocaleString()
  const last=s.lastIncident
  if(last){
    const first=last.findings[0]
    const label=document.createElement('b')
    label.textContent='Latest mismatch · Visit '+last.number+' · '+stamp(last.started)
    const detail=document.createElement('p')
    const source=last.trace[last.trace.findIndex(e=>e.event===first.event)-1]?.event
    const unit=first.event==='wrongCount'?'reports':'minutes'
    detail.textContent=`The monitor counted ${first.expected} ${unit}. The ${source==='reply.issue'?'issue page':'receipt'} said ${first.observed}.`
    deskNode('incident').replaceChildren(label,detail,button('Inspect this visit →',()=>inspect(last)))
  }
  deskNode('visit').textContent='Visit '+v.number+(v.interrupted?' · Interrupted':v.completed?' · Complete':' · In progress')
  deskNode('activity').replaceChildren(...v.trace.map(row=>{
    const p=document.createElement('div'), time=document.createElement('time'), text=document.createElement('span'), code=document.createElement('code')
    p.className='step '+(row.event.startsWith('wrong')?'alert':row.event==='refused'?'fault':'')
    time.textContent=stamp(row.at);text.textContent=describe(row);code.textContent=row.event
    p.append(time,text,code)
    return p
  }))
  deskNode('visits').replaceChildren(...s.recent.map(item=>{
    const outcome=item.findings.length?'Mismatch':item.interrupted?'Interrupted':item.completed?'Agreed':'Running'
    const b=button('Visit '+item.number+' · '+stamp(item.started)+' · '+outcome,()=>inspect(item))
    if(item.findings.length)b.className='bad'
    return b
  }))
}
async function refresh(){
  if(frozen)return
  try{
    const response=await fetch('/desk.json',{cache:'no-store',signal:AbortSignal.timeout(5000)})
    if(!response.ok)throw Error()
    const fresh=await response.json()
    if(frozen)return
    if(snapshot?.updated===fresh.updated && fresh.age<=20000 && deskNode('health').textContent.startsWith('●'))return
    snapshot=fresh
    paint()
  }catch{
    if(!frozen)deskNode('health').textContent='Disconnected · retrying'
  }
}
function resume(){
  selected=null
  frozen=false
  snapshot=null
  refresh()
}
deskNode('follow').onclick=resume
deskNode('pause').onclick=()=>{if(frozen)resume();else if(snapshot){frozen=true;paint()}}
async function poll(){
  await refresh()
  setTimeout(poll,1200)
}
poll()
