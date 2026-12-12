// A task describes the work that was interrupted. IDs and tracker facts
// enter a person's notebook only through the tool results they received.
const repo='tinyactors-dev/tinyactors-napi'
const tasks=[
  {component:'examples', kind:'tooling', goal:'Run the first example in a clean checkout',
   title:'Examples fail on first run', variant:'Examples fail on first run with Node 24',
   symptom:'The example exits before startup. The native addon is missing.',
   advice:'Build the native addon with mise run build before starting the example.', cost:12},
  {component:'docs', kind:'docs', goal:'Follow the service invocation guide',
   title:'Service guide links to missing sample', variant:'Missing sample linked from service guide',
   symptom:'The link in the service guide opens a missing page instead of the sample chart.',
   advice:'Open the service chart in the examples directory directly.', cost:6},
  {component:'test', kind:'environment', goal:'Get the clock suite green in CI',
   title:'Clock tests time out on shared runners', variant:'Clock tests time out on slow shared runners',
   symptom:'The clock suite reaches the timeout only on shared runners. Running locally succeeds.',
   advice:'Run the clock suite in a separate job with one worker.', cost:28},
  {component:'lib', kind:'api', goal:'Restore a session after a worker restart',
   title:'Restored session drops the first message', variant:'First message lost in a restored session',
   symptom:'The first message after restoring a session never arrives. A second send works.',
   advice:'Wait for the host to become idle after restoring, then send the first message.', cost:35},
  {component:'tools', kind:'error', goal:'Package a chart from a workspace with spaces',
   title:'Chart compiler truncates paths with spaces', variant:'Chart compiler truncates input paths with spaces',
   symptom:'The compiler stops at the first space in the input path and reports file not found.',
   advice:'Change into the workspace directory and pass a relative file name.', cost:10}
]
const findTask=issue=>tasks.find(t=>t.component===issue.component)
const number=id=>'#'+id.split(':').at(-1)
export function people(minute){
  return {
    ann:{due:minute, role:'Builds examples and reads the guides. Checks for advice first.', checkout:'c1',links:{}},
    cy:{due:minute+4, role:'Maintains CI. Often reports straight from a failing build.',checkout:'c2',links:{}},
    bob:{due:minute+9, role:'Prioritizes regressions and time lost. Returns after preparing a patch.'}
  }
}

export async function journey({person,peer,visit,act,explain,draw,head,patch}){
  const bob=visit.person==='bob', ann=visit.person==='ann'
  const pick=items=>items[draw(items.length)]
  const {next}=person
  delete person.next
  const later=(delay,plan)=>{
    person.due=visit.minute+delay
    if(plan)person.next={...plan,from:visit.number}
  }
  const finish=(summary,delay,plan)=>{
    // A fix can arrive as a side effect of a call about a different issue.
    const news=person.inbox
    if(!bob && !plan && news){
      delete person.inbox
      const component=Object.keys(person.links).find(c=>person.links[c]===news.id)
      if(component && news.id!==visit.id){
        plan={kind:'follow',component,id:news.id,notice:true}
        explain('A fix notice arrived for '+number(news.id)+'. Add a retest to the queue.')
        delay=10+draw(25)
      }
    }
    visit.outcome=summary
    person.last=summary
    later(delay??(bob?25+draw(30):12+draw(48)),plan)
    explain(summary)
  }
  const start=async (route,goal,draft=null,attempt=0)=>{
    visit.route=route
    visit.goal=goal
    person.goal=goal
    if(next)visit.from=next.from
    explain(goal)
    await act('begin',{draft,attempt})
  }
  const open=async id=>{
    visit.id=id
    const issue=await act('open',{id})
    if(!bob) person.links[issue.component]=issue.id
    return issue
  }
  if(bob){
    if(next?.kind==='patch'){
      await start('patch','Recheck '+number(next.id)+' before linking the patch')
      const issue=await open(next.id)
      if(!['regressed','triaged'].includes(issue.state))return finish('The issue changed while Bob was working. Held the patch.')
      const commit=patch(issue)
      explain('Bob pushed a fix to the test repository at '+commit.slice(0,8)+'.')
      const result=await act('publish',{commit})
      return finish(result.answer==='fixed'?'Linked the patch. Reporters can update.':'The tracker did not confirm the patch. Check the queue again.',10+draw(20))
    }
    await start('review','Choose the most urgent open issue')
    const {issues}=await act('search',{repo})
    if(!issues.length)return finish('The queue is empty. Check again later.')
    const candidate=issues.find(i=>i.state==='regressed')||issues[0]
    explain(candidate.state==='regressed'?'A regression takes priority.':'This issue cost the team '+candidate.minutes+' minutes, the most in the queue.')
    const issue=await open(candidate.id)
    if(issue.state==='new') await act('accept')
    const task=findTask(issue)
    if(!issue.workaround && task && issue.state!=='regressed'){
      const answer=await act('share',{text:task.advice})
      if(answer.answer==='noted')return finish('Published advice while preparing a longer-term fix.',45+draw(90),{kind:'patch',id:issue.id})
    }
    return finish('Set aside time to reproduce the problem and prepare a patch.',25+draw(80),{kind:'patch',id:issue.id})
  }

  const work=next?findTask(next):tasks[pick(ann?[0,0,1,1,3,4]:[2,2,3,3,0,4])]
  const {component,kind,goal,title,variant,symptom,advice,cost}=work
  const link=person.links[component]
  let report=next?.draft, issue, triedAdvice=false
  const env=next?.env??(ann?pick(['Node 24 on macOS','a clean Linux checkout']):pick(['a shared Linux runner','the nightly Node 24 build']))
  visit.environment=env
  const follow=(id)=>({kind:'follow',component,id,env})
  if(report){
    await start('resume','Resume the interrupted '+component+' report',report,next.attempt)
    explain('Reusing the original checkout and time lost, even if the issue has changed.')
  }else{
    if(!ann && draw(100)<70)person.checkout=head()
    const saved=next?.id || (link && draw(100)<55 ? link:null)
    const direct=!saved && draw(100)<(ann?8:38)
    const route=next?'follow':saved?'bookmark':direct?'direct':'search'
    const reason=next?.notice?'Retest the announced fix for ':next?.handoff?'Reproduce a teammate’s failure on ':'Check for news on '
    await start(route,next?reason+number(next.id):goal)
    if(saved)issue=await open(saved)
    else if(!direct){
      const {issues}=await act('search',{repo,component,state:'all'})
      const match=issues.find(i=>i.title===title||i.title===variant)
      if(match)issue=await open(match.id)
      else explain('No matching title in '+component+'. Prepare a new report.')
    }
    if(issue && ['fixed','closed'].includes(issue.state)){
      if(next || person.checkout===head() || draw(100)<(ann?75:40)){
        person.checkout=head()
        explain('Repeat the original steps on '+env+' at '+person.checkout.slice(0,8)+'.')
        await act('try')
        // Repeating the same test on an unchanged build gives the same outcome.
        const key=component+'@'+env
        person.tests??={}
        const previous=person.tests[key]
        const passed=person.checkout===issue.fix || (previous?.commit===person.checkout ?
          previous.passed : draw(100)<76)
        person.tests[key]={commit:person.checkout,passed}
        await act(passed?'resolved':'blocked')
        if(passed)return finish('The check passes after updating. No report needed.')
      }
      explain('The symptom is still present. Send the exact checkout for comparison.')
    }else if(issue?.workaround && issue.state!=='regressed'){
      explain('Try the published workaround on '+env+'.')
      await act('try')
      triedAdvice=true
      const passed=env==='a clean Linux checkout'||env==='Node 24 on macOS' && component!=='lib'||
        env==='the nightly Node 24 build' && component!=='test'
      await act(passed?'resolved':'blocked')
      if(passed)return finish('The workaround unblocked the task. No report needed.')
      explain('The advice did not help on this checkout.')
    }else if(issue && next && !next.handoff){
      if(!issue.workaround && draw(100)<45){
        explain('A local experiment worked. Share it with the next reporter.')
        const result=await act('share',{text:advice})
        return finish(result.answer==='noted'?'Shared a workaround.':'Could not save the workaround.')
      }
      return finish('Still waiting for a fix. Left the existing report alone.')
    }
    const minutes=cost+draw(cost+1)+(triedAdvice?5:0)
    report={repo,component,kind,commit:person.checkout,minutes,
      title:issue?.title||(draw(2)?title:variant),
      body:goal+' on '+env+'. '+symptom+(triedAdvice?' The suggested workaround did not help.':'')}
    if(issue)report.id=issue.id
    if(!issue && draw(100)<12)report.component='packages/'+component
    if(draw(100)<11)return finish('Interrupted before submitting. Saved the draft.',15+draw(60),{kind:'draft',component,env,draft:report,attempt:0})
    await act('prepare',{draft:report})
  }
  let result=await act('submit')
  if(result.answer==='refused' && result.valid?.includes(component)){
    explain('The tracker suggested a valid component. Correct the directory and resubmit.')
    result=await act('correct',{component})
    report.component=component
  }
  if(result.answer==='failed'){
    const attempts=(next?.attempt||0)+1
    if(attempts<3 && draw(100)<38)return finish('The save failed. Kept the draft for later.',8+draw(45),{kind:'draft',component,env,draft:report,attempt:attempts})
    if(attempts>=3 || draw(100)<12)return finish('The save failed. Stopped trying for now.')
    explain('The write failed. Retry the same report once.')
    result=await act('retry')
  }
  if(!result.id)return finish('The report was not accepted. Returned to other work.')
  visit.id=result.id
  person.links[component]=result.id
  if(result.answer==='fixed'){
    return finish('The checkout predates the patch. Schedule an update.',10+draw(25),follow(result.id))
  }
  if(result.answer==='filed' || result.answer==='regressed' || draw(100)<46)await open(result.id)
  if(!peer.next && !next?.handoff && draw(100)<22){
    peer.next={kind:'follow',component,id:result.id,handoff:true,from:visit.number}
    explain('Sent '+number(result.id)+' to '+(ann?'Cy':'Ann')+' to try in a different environment.')
  }
  const summary={filed:'Filed a new issue.',counted:'Added the time lost to an existing issue.',regressed:'Reopened a problem on a build containing the fix.'}
  if(draw(100)<47)return finish(summary[result.answer]+' Check back later.',30+draw(80),follow(result.id))
  return finish(summary[result.answer])
}
