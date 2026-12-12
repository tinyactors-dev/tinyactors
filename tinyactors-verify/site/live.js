const el = id => document.querySelector('#'+id)
const stamp = ms => new Date(ms).toLocaleTimeString([], {hour12:false})
const roles = {
  ann: ['Ann','Reporter','/visitor.scxml'],
  bob: ['Bob','Maintainer','/editor.scxml'],
  cy: ['Cy','Reporter','/visitor.scxml'],
  support: ['Issue tracker','Last seen by the team'],
  ledger: ['Ledger','I/O processor'],
  monitor: ['Monitor','Statechart','/audit.scxml'],
  classifier: ['Classifier','I/O processor']
}
const paths = {
  encounter:'First filing', review:'Triage', link:'Direct link',
  search:'Search for help', direct:'Report directly', bookmark:'Saved link', follow:'Follow up', resume:'Resume draft', patch:'Ship a fix',
  describe:'Exact title', paraphrase:'Similar title'
}
const icons = {
  ann:'<path d="M4 17C4 4 8 2 12 2s8 2 8 15M3 22q1-6 9-6t9 6"/><circle cx="12" cy="10" r="5"/><path d="M7 9q4 0 6-4 1 3 4 4"/>',
  cy:'<path d="M3 22q1-6 9-6t9 6M6 10a6 6 0 0 0 12 0V7H6Z"/><path d="M6 8Q1 3 8 3q4-4 7 0 7 0 3 6M7 19l5 3 5-3"/>',
  bob:'<circle cx="12" cy="9" r="7"/><path d="M3 22q1-6 9-6t9 6M6 7l7-3 5 3M6 10h12"/><circle cx="9" cy="10" r="2"/><circle cx="15" cy="10" r="2"/>',
  ledger:'<ellipse cx="12" cy="5" rx="8" ry="3"/><path d="M4 5v14c0 4 16 4 16 0V5M4 12c0 4 16 4 16 0"/>',
  support:'<path d="M3 3h18v14H9l-6 5zM8 8h8M8 12h5"/>',
  monitor:'<rect x="2" y="3" width="20" height="16" rx="3"/><path d="M5 11h4l2-4 3 8 2-4h3M9 22h6"/>',
  classifier:'<circle cx="5" cy="12" r="3"/><circle cx="19" cy="5" r="3"/><circle cx="19" cy="19" r="3"/><path d="M8 12h4V5h4M12 12v7h4"/>'
}
let frozen=false, snapshot, selected, focus='ann'
const ticket=id=>id?'#'+id.split(':').at(-1):''
const clock=m=>'Day '+(1+Math.floor(m/1440))+' · '+[Math.floor(m/60)%24,m%60].map(i=>String(i).padStart(2,'0')).join(':')
const phase=value=>typeof value==='object' ? value.working : value
const plan=p=>p.next?.handoff?'Reproduce':p.next?.notice?'Retest fix':({patch:'Prepare a patch',draft:'Resume a draft',follow:'Check for updates'}[p.next?.kind]||'Return to work')
function finding(f){
  const issue=ticket(f.id)
  if(f.event==='unpublishedFix')return `${issue} · The tracker announced fix ${f.observed.slice(0,8)} even though its write failed on visit ${f.from}.`
  const unit={wrongCount:'reports',wrongMinutes:'minutes',wrongState:'state',wrongAdvice:'workaround'}[f.event]
  return `${issue} · Expected ${unit} · ${f.expected??'none'}. The tracker returned ${f.observed??'none'}.`
}
const who = v => roles[v.person || 'ann'][0]
function describe(r){
  const person = who(r)
  switch(r.event){
    case 'decision':return r.text
    case 'probe.issue':return 'An independent reader sees '+ticket(r.id)+' as '+r.state+'.'
    case 'renewed':return person+' refreshes an expired session.'
    case 'release':return 'Dependencies changed on main at '+r.sha.slice(0,8)+'.'
    case 'push':return 'A patch lands on main for '+ticket(r.id)+'.'
    case 'call.known_issues':return person+(r.component?' searches in '+r.component+'.':' checks the open queue.')
    case 'reply.list':return r.issues.length+' matching issues.'
    case 'notice.fixed':case 'notice.workaround':case 'notice.regressed':return person+' receives an update on '+ticket(r.id)+' · '+r.state+'.'
    case 'call.get_issue':return person+' opens '+ticket(r.id)+'.'
    case 'call.mark_fixed':return 'Bob links '+r.commit.slice(0,8)+' to '+ticket(r.id)+'.'
    case 'reply.fixed':return r.advice||'The tracker confirms a fix for '+ticket(r.id)+'.'
    case 'reply.refused':return r.reason
    case 'reply.regressed':return 'The tracker reopens '+ticket(r.id)+'.'
    case 'commit.fixed':return 'The ledger records the fix for '+ticket(r.id)+'.'
    case 'commit.regressed':return 'The ledger records a regression on '+ticket(r.id)+'.'
    case 'commit.closed':return 'The ledger records the closure of '+ticket(r.id)+'.'
    case 'call.report_issue':return `${person} reports ${r.minutes} minutes lost.`
    case 'call.triage':return 'Bob accepts the issue for review.'
    case 'reply.triaged':return 'The tracker confirms Bob’s review.'
    case 'call.attach_workaround':return person+' suggests “'+r.text+'”'
    case 'reply.noted':return 'The tracker confirms the new advice.'
    case 'decided':return `The classifier chose ${r.choice} at ${(r.confidence*100).toFixed(1)}% confidence.`
    case 'refused':return 'The lab refuses a write before it reaches the database.'
    case 'reply.failed':return person+' hears that the change could not be saved.'
    case 'retry':return person+' tries the same report again.'
    case 'commit.filed':return 'The ledger records the first report.'
    case 'commit.counted':return `The ledger adds one report for ${r.minutes} minutes.`
    case 'commit.triaged':return 'The ledger saves Bob’s review.'
    case 'commit.workaround':return 'The ledger saves the new workaround.'
    case 'commit.decided':return 'The ledger saves the classifier’s decision.'
    case 'reply.filed':return 'The tracker returns a link to the new issue.'
    case 'reply.counted':return `The receipt says ${r.count} reports.`
    case 'reply.issue':return `The issue page shows ${r.count} ${r.count===1?'report':'reports'} and ${r.minutes} minutes.`
    case 'checked':return `The monitor checks ${ticket(r.id)} against ${r.reports} saved reports.`
    case 'wrongAdvice':case 'wrongState':case 'unpublishedFix':return finding(r)
    case 'wrongCount':return `Count mismatch. Expected ${r.expected}, saw ${r.observed}.`
    case 'wrongMinutes':return `Time mismatch. Expected ${r.expected}, saw ${r.observed}.`
    case 'rebuilt':return 'The lab rebuilds the tracker from saved reports.'
    default:return r.event
  }
}
function node(tag,text,cls=''){
  const n=document.createElement(tag)
  n.className=cls
  n.textContent=text
  return n
}
function button(label,fn){
  const b=node('button',label)
  b.onclick=fn
  return b
}
function inspect(v){
  selected=v
  frozen=true
  focus=v.findings.length?'monitor':v.person||'ann'
  paint()
  el('desk').scrollIntoView({block:'start'})
}
for(const [key,[name,role]] of Object.entries(roles)){
  const b=button('',()=>{
    focus=key
    el('raw').open=false
    if(snapshot) renderPanels(selected||snapshot.recent[0])
    if(matchMedia('(max-width:900px)').matches) el('inspector').scrollIntoView({block:'nearest'})
  })
  b.id='card-'+key
  b.className='entity '+key
  b.innerHTML=`<svg viewBox="0 0 24 24" aria-hidden="true">${icons[key]}</svg><span><strong>${name}</strong><small>${role}</small></span><em></em>`
  const group=key==='support'?'tracker':roles[key][1]==='Reporter'||key==='bob'?'people':'services'
  el(group).append(b)
}
function renderPanels(v){
  const p=v.panels
  const active=v.completed||v.interrupted?null:v.active
  const states={
    support:p?.board?Object.keys(p.board).length+' issues seen':p?.support?.title||'Awaiting first read',
    ledger:p?.ledger?.entries.length?'Write #'+p.ledger.entries[0].seq:'Waiting',
    classifier:p?.classifier?.calls?p.classifier.calls+' calls':'Waiting',
    monitor:p?.monitor?.context?.reports+' reports'
  }
  for(const key of Object.keys(roles)){
    const card=el('card-'+key)
    card.setAttribute('aria-pressed',String(key===focus))
    card.classList.toggle('busy',key===active)
    const phaseName=phase(p?.[key]?.state)
    const waiting=p?.people?.[key]?.next && phaseName==='available'
    card.querySelector('em').textContent=p?(states[key]||(waiting?plan(p.people[key]):phaseName)||'Idle'):'No snapshot'
  }
  for(const path of document.querySelectorAll('[data-line]')){
    path.classList.toggle('flow',path.dataset.line===active)
  }
  const [name,role,source]=roles[focus]
  const data=p?.[focus]
  el('name').textContent=name
  el('kind').textContent=role+(data?.session?' · Actor '+data.session:'')
  el('source').hidden=!source
  if(source) el('source').href=focus==='monitor'&&!p?.people?'/examples/support/receipts.scxml':source
  const contents=el('contents')
  contents.replaceChildren()
  const field=(key,value)=>{
    if(value==null)return
    const entry=node('div','','field')
    entry.append(node('span',key),node('b',value))
    contents.append(entry)
  }
  const tip=text=>contents.append(node('p',text,'hint'))
  if(focus==='support' && p?.board){
    tip('The latest page or search result seen for each issue. Select a title to revisit the team’s last interaction with it.')
    for(const item of Object.values(p.board)){
      const target=snapshot.recent.find(x=>x.id===item.id && x.number<=v.number)
      const label=ticket(item.id)+' · '+item.title
      if(target)contents.append(button(label,()=>inspect(target)))
      else contents.append(node('strong',label))
      field(item.state,item.count+' reports · '+item.minutes+' min')
    }
  }else if(!data) tip(p?'Waiting for the first issue page.':'This older visit predates the actor inspector. The event history is still available.')
  else if(focus==='ledger'){
    field('Refused writes',data.refused)
    field('Recording since','Visit '+snapshot.inspectedFrom)
    if(data.lastRefusal)field('Last refusal','Visit '+data.lastRefusal.visit+' · '+who(data.lastRefusal))
    tip('Latest saved changes, newest first')
    for(const row of data.entries){
      field(row.seq+' · '+row.kind,[row.kind==='decided'?'':ticket(row.id),row.by,row.minutes!=null?row.minutes+' min':row.text||row.title||row.sha?.slice(0,8)].filter(Boolean).join(' · '))
    }
  }else if(focus==='classifier'){
    const last=data.decisions[0]
    field('Calls recorded',data.calls)
    field('Recording since','Visit '+snapshot.inspectedFrom)
    if(!last)tip('Waiting for a report whose wording needs a closer look.')
    else{
      const verdict=last.answers.duplicate
      field('Last question','Visit '+last.visit+' · '+who(last))
      field('Incoming title',last.title)
      for(const c of last.candidates) field('Candidate '+c.id,c.title)
      if(verdict){
        field('Best match',verdict.choice+' · '+(verdict.confidence*100).toFixed(1)+'% confidence')
        for(const [k,n] of Object.entries(verdict.probabilities))field(k==='new'?'New issue':k,(n*100).toFixed(1)+'%')
      }
      field('Kind',last.answers.kind?.choice)
      tip('Local classifier stand-in. The data below keeps its last three decisions.')
    }
  }else if(focus==='support'){
    tip('The most recent issue page a participant read.')
    field('Title',data.title);field('State',data.state);field('Repository',data.repo)
    field('Component',data.component);field('Reports',data.count)
    field('Time lost',data.minutes+' minutes');field('Workaround',data.workaround||'None yet')
  }else{
    const ctx=data.context
    field('Current state',phase(data.state))
    if(focus==='monitor'){
      field('Saved reports',ctx.reports);field('Minutes lost',ctx.minutes)
      field('Last report write','#'+ctx.seq)
      field('Checks this visit',v.checks)
      for(const f of v.findings)tip(finding(f))
      for(const [id,t] of Object.entries(ctx.tickets||{}))field(ticket(id)+' · '+t.state,t.count+' reports · '+t.minutes+' min')
      tip('The monitor counts confirmed writes for each issue and checks the replies people receive.')
    }else{
      const person=p.people?.[focus]
      if(person){
        tip(person.role)
        field('Goal',person.goal)
        field('Checkout',person.checkout?.slice(0,8))
        if(person.news)field('Latest news',ticket(person.news.id)+' · '+person.news.state)
        if(person.due>=v.minute && (v.person!==focus||v.completed))field('Next',plan(person)+' · '+clock(person.due))
        if(person.next?.draft)field('Saved draft',person.next.draft.title)
        field('Last outcome',person.last)
      }
      if(ctx.issue){
        field('Last read',ctx.issue.title)
        field('Count at read',ctx.issue.count)
        field('Advice at read',ctx.issue.workaround||'None yet')
      }
      if(ctx.report){
        field('Report title',ctx.report.title)
        field('Minutes lost',ctx.report.minutes)
        field('Sent with ID',ctx.report.id||'No')
        field('Attempts',ctx.attempt)
      }
      field('Advice offered',ctx.advice)
      if(ctx.receipt)field('Last receipt',ctx.receipt.answer+(ctx.receipt.count?' · '+ctx.receipt.count+' reports':''))
    }
  }
  const raw=focus==='support'&&p?.board?p.board:p?.people?.[focus]?{...data,notebook:p.people[focus]}:data
  el('raw').hidden=!raw
  el('raw').querySelector('pre').textContent=JSON.stringify(raw,null,2)
}
function paint(){
  if(!snapshot)return
  const s=snapshot, v=selected||s.recent[0], stale=s.age>20000
  const status=el('health')
  status.textContent=frozen?'View paused':stale?'No recent activity':'● Live · '+stamp(s.updated)
  status.className=stale?'bad':''
  el('pause').textContent=frozen?'Resume live':'Pause view'
  el('follow').hidden=!frozen
  for(const key of ['reports','checks','incidents'])el(key).textContent=(s[key]??0).toLocaleString()
  el('age').textContent='Desk totals since '+new Date(s.since).toLocaleString()
  renderPanels(v)
  const last=s.lastIncident
  if(last){
    const first=last.findings[0]
    const label=node('b','Latest mismatch · Visit '+last.number+' · '+stamp(last.started))
    const detail=node('p',finding(first))
    el('incident').replaceChildren(label,detail,button('Inspect this visit →',()=>inspect(last)))
  }
  const caption='Visit '+v.number+' · '+who(v)+' · '+(paths[v.route]||'Retry test')+' '+ticket(v.id)
  el('goal').textContent=v.goal||'Follow the report'
  el('day').textContent=v.minute!=null?'Simulated time · '+clock(v.minute):''
  el('visit').textContent=caption
  el('events').textContent='Events · '+v.number
  el('now').textContent=v.interrupted?'Interrupted':v.completed?
    (v.findings.length?finding(v.findings[0]):v.outcome||'Checks agree'):describe(v.trace.at(-1))
  const origin=v.findings.find(f=>f.from)?.from??v.from
  const earlier=s.recent.find(x=>x.number===origin)||(s.cause?.number===origin?s.cause:null)
  el('previous').hidden=!earlier
  if(earlier){
    el('previous').textContent='← Visit '+origin+' · '+who(earlier)+' · '+paths[earlier.route]
    el('previous').onclick=()=>inspect(earlier)
  }
  el('activity').replaceChildren(...v.trace.map(row=>{
    const p=node('div','','step '+(row.event.startsWith('wrong')||row.event==='unpublishedFix'?'alert':row.event==='refused'?'fault':''))
    p.append(node('time',stamp(row.at)),node('span',describe(row)),node('code',row.event))
    return p
  }))
  el('visits').replaceChildren(...s.recent.map(item=>{
    const outcome=item.findings.length?'Mismatch':item.interrupted?'Interrupted':item.completed?'':'Running'
    const b=button([`${item.number} · ${who(item)}`,paths[item.route]||stamp(item.started),ticket(item.id),outcome].filter(Boolean).join(' · '),()=>inspect(item))
    if(item.outcome)b.append(node('small',item.outcome))
    if(item.findings.length)b.className='bad'
    return b
  }))
}
async function refresh(){
  if(frozen)return
  try{
    const headers=snapshot?{'X-Desk-Update':String(snapshot.updated)}:{}
    const response=await fetch('/desk.json',{headers,cache:'no-store',signal:AbortSignal.timeout(5000)})
    if(!response.ok)throw Error()
    const fresh=await response.json()
    if(frozen)return
    if(!fresh.recent){
      if(!snapshot||snapshot.updated!==fresh.updated)return
      snapshot.age=fresh.age
      if(fresh.age<=20000&&el('health').textContent.startsWith('●'))return
    }else snapshot=fresh
    paint()
  }catch{
    if(!frozen)el('health').textContent='Disconnected · retrying'
  }
}
function resume(){
  selected=null
  frozen=false
  snapshot=null
  refresh()
}
el('follow').onclick=resume
el('pause').onclick=()=>{if(frozen)resume();else if(snapshot){frozen=true;paint()}}
async function poll(){
  await refresh()
  setTimeout(poll,1000)
}
poll()
