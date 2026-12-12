const get=id=>document.querySelector('#'+id)
const menu=get('experiment'), run=get('verify')
const explanations=[
  'The old job still knows how to send. Check the first arrival and the number of emails.',
  'Only a job matching the current schedule may publish. Charlie should get one copy at noon.',
  'The provider cannot cancel its queued message. Alice still gets a confirmation.',
  'The provider has taken responsibility. Can the service truthfully refuse and keep the original schedule?',
  'If we suppress every job, nothing leaks. Will anyone catch the missing release?',
  'A subscriber can read the headline in a preview. The email itself is on time.',
  'A gap in the feed could have hidden an early copy. Can we still conclude the release was safe?',
  'Run a real HTTP client against a deliberately faulty build. It restarts at +0 s, with the old job due at +3 s and the new release at +6 s.',
  'Repeat the same seven-second test with the fix. Dana leaves and Eli joins between the two release times.',
  'Connect to the running old build. Watch Charlie and Dana’s inboxes at +3 s. Alice was promised +6 s.',
  'Run the same scenario against the running fixed build. Look for a quiet first check and one email each for Charlie and Eli at +6 s.'
]
const text=(tag,content,cls='')=>{
  const node=document.createElement(tag)
  node.className=cls
  node.textContent=content
  return node
}
const selected=new URLSearchParams(location.search).get('case')
if([...menu.options].some(o=>o.value===selected))menu.value=selected
function reset(){
  history.replaceState({},'','/postpone?case='+menu.value)
  get('verdict').replaceChildren()
  get('evidence').replaceChildren()
  get('aim').textContent=explanations[menu.selectedIndex]
  get('lessonLink').href='/tutorial/'+(menu.selectedIndex>=7?'15-accounts':menu.selectedIndex?'14-guard':'13-postpone')
}
function explain(f){
  const route={rss:'RSS',web:'the web page',email:'email',push:'push',preview:'a preview'}[f.channel]
  if(f.event==='early'){
    const seconds=(f.release-f.at)/1000
    const interval=seconds===10800?'three hours':seconds.toLocaleString('en-US')+' seconds'
    return f.reader+' saw the post via '+route+' '+interval+' early.'
  }
  if(f.event==='duplicate')return f.reader+' got a second email.'
  if(f.event==='unwanted')return f.reader+' was outside the audience at publication but got the post via '+route+'.'
  if(f.event==='missing')return f.reader+' was missing the post on '+route+' at the deadline.'
  return 'The confirmed schedule differs from the requested one.'
}
function appendRow([name,detail],live=false){
  const line=text('div','','moment experiment-row')
  line.append(text('time',name),text('span',detail))
  get('evidence').append(line)
  if(live && name==='Finding')get('verdict').textContent='The monitor found a violation. Checking the other readers through the deadline…'
}
async function observe(response){
  get('evidence').replaceChildren(text('h2','Live observations'))
  let rest='',result
  for await(const chunk of response.body.pipeThrough(new TextDecoderStream())){
    const lines=(rest+chunk).split('\n')
    rest=lines.pop()
    for(const line of lines){
      const message=JSON.parse(line)
      if(message.row)appendRow(message.row,true)
      else result=message
    }
  }
  if(!result || rest)throw Error()
  return result
}
function show(row){
  const label={passed:'Promise kept in this run',failed:'Promise broken',inconclusive:'Inconclusive'}
  const result=text('section','','result'+(row.verdict==='failed'?' bad':''))
  result.append(text('h2',label[row.verdict]))
  for(const finding of row.findings)result.append(text('p',explain(finding)))
  if(row.decision==='refused')result.append(text('p','Alice was told the change was too late. The 09:00 release still applies.'))
  if(['accounts','running'].includes(menu.value) && row.verdict==='passed')result.append(text('p','Charlie and Eli received the post on all five channels. Dana received nothing. No copy appeared early.'))
  if(menu.value==='fixed' && row.verdict==='passed')result.append(text('p','The old job woke up at 09:00. Charlie’s first copy arrived at noon.'))
  if(row.verdict==='inconclusive')result.append(text('p','The evidence is incomplete. Keep this run out of the passing results.'))
  get('verdict').replaceChildren(result)
  const evidence=get('evidence')
  evidence.replaceChildren(text('h2','What happened'))
  for(const entry of row.trace)appendRow(entry)
  const next={old:'fixed',promise:'refuse',stale:'accounts',fixed:'promise',refuse:'running-old','running-old':'running',running:'running-old'}[menu.value]
  if(next){
    const a=text('a','Try next · '+[...menu.options].find(o=>o.value===next).text,'related')
    a.href='/postpone?case='+next
    evidence.append(a)
  }
}
menu.onchange=reset
reset()
run.onclick=async()=>{
  const model=menu.selectedIndex<7
  const attached=menu.value.startsWith('running')
  menu.disabled=run.disabled=true
  get('evidence').replaceChildren()
  get('verdict').textContent=model?'Checking the observations…':attached?'Following the running service for seven seconds…':'Running the HTTP test. Allow about seven seconds for both release times…'
  try{
    const response=await fetch('/run/'+(model?'postpone':menu.value),{method:'POST',headers:{'X-Verify-Lab':'1'}})
    if(response.status===503){
      get('verdict').textContent='No running service is configured here. See Test accounts below.'
      return
    }
    if(!response.ok)throw Error()
    const data=attached?await observe(response):await response.json()
    show(model?data[menu.selectedIndex]:data)
  }catch{get('verdict').textContent='The test could not finish. Try again in a moment.'}
  finally{menu.disabled=run.disabled=false}
}
