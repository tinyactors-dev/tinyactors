const $=s=>document.querySelector(s)
$('#menu').onclick=()=>$('#menu').setAttribute('aria-expanded',document.body.classList.toggle('expanded'))
const current=$('#nav [aria-current]')
if(current)$('#nav').scrollTop=Math.max(current.offsetTop-200,0)
if($('.mermaid')){
 const loader=document.createElement('script')
 loader.src='/mermaid.js'
 loader.onload=async()=>{mermaid.initialize({startOnLoad:false,theme:'neutral',securityLevel:'strict'});await mermaid.run()}
 document.head.append(loader)
}
for (const block of document.querySelectorAll('pre:not(.mermaid)')){
 const wrap=document.createElement('div');wrap.className='sample'
 block.before(wrap);wrap.append(block)
 const b=document.createElement('button');b.textContent='Copy'
 b.onclick=async()=>{try{await navigator.clipboard.writeText(block.innerText);b.textContent='Copied'}catch{b.textContent='Select text'}setTimeout(()=>b.textContent='Copy',1600)}
 wrap.append(b)
}
if($('#case')){
 const select=$('#case'), variants=$('#variants'), out=$('#output'), run=$('#run')
 const questions=['Do the receipt and the public issue agree on two reports and seventy minutes?','One counted write fails before reaching the catalog. Does the retry inflate the receipt?','Cy copies the new title. Does the workaround follow the report?','Cy includes the issue ID. Can the tracker find the original issue without help?','Should the monitor ever need to start a probe?','Ann hears about a fix the catalog refused. What does an anonymous reader see?','The write succeeds, but the monitor misses it. Can a public read corroborate the notice?','The observation is missing and the public reader never hears back. What can the monitor conclude?']
 const esc=x=>String(x).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;')
 const chosen=new URLSearchParams(location.search).get('case')
 if([...select.options].some(o=>o.value===chosen))select.value=chosen
 function setup(){
   const k=select.value
   variants.hidden=k!=='variant'
   $('#question').textContent=questions[k]||'Change the title, route, recovery and classifier. Which combinations split one problem across two issues?'
   $('#read').href='/tutorial/'+(k==='0'?'01-first':k==='1'?'06-counterexample':['4','5','6','7'].includes(k)?'09-investigate':'10-replay')
   history.replaceState({},'', '/lab?case='+k)
   out.replaceChildren()
 }
 select.onchange=setup; variants.onchange=()=>out.replaceChildren();setup()
 function result(row){
   const events=row.events
   const failure=events.some(e=>/^(wrong|missingAdvice|splitAtCommit|noticeContradicted)/.test(e))
   const label=failure?'Contradiction found':events.includes('inconclusive')?'Inconclusive':events.includes('corroborated')?'Current state corroborated':'Checks agree'
   const count=row.trace.find(e=>e.event==='wrongCount')
   const message=count?`The database saved ${count.expected} reports. Cy’s receipt said ${count.observed}. Read the last issue page below to see which count it shows.`
     :events.includes('wrongIssue')?'Cy got a new issue instead of the one Ann shared. Look for the title on the earlier read and the number on the receipt.'
     :events.includes('noticeContradicted')?'Ann heard that the issue was fixed. A second reader still found it on the open list.'
     :events.includes('inconclusive')?'The reader never received an answer. We have too little information to decide whether Ann’s notice was correct.'
     :events.includes('corroborated')?'The monitor missed the save. The reader found the same fix Ann heard about.'
     :events.includes('consistent')?'The monitor saw the fix saved before Ann received the news.'
     :'The receipt refers to Ann’s issue. Compare its count with the final issue page below.'
   return `<section class="result ${failure?'bad':''}"><h2>${label}</h2><p>${esc(message)}</p><div>${events.map(e=>'<code>'+esc(e)+'</code>').join(' ')}</div></section>
   <h2>What happened, in order</h2><p class="hint">A call is a request. A commit means the database saved a change. A reply is what the person saw. Select any row to see the details.</p>${row.trace.map(({event,...data},i)=>`<details class="line ${/^(wrong|missingAdvice|splitAtCommit|noticeContradicted|fault)/.test(event)?'bad':''}"><summary><span>${String(i+1).padStart(2,'0')}</span><strong>${esc(event)}</strong> <small>${esc(Object.entries(data).filter(([key])=>!['title','request','seq','sha','lastCommit','advice'].includes(key)).map(([key,v])=>key+' '+v).join(' · '))}</small></summary><pre>${esc(JSON.stringify({event,...data},null,2))}</pre></details>`).join('')}`
 }
 function matrix(rows){
   const count=e=>rows.filter(r=>r.events.includes(e)).length
   out.innerHTML=`<h2>${rows.length} histories</h2><p>${count('repeatChecked')} comparisons · ${count('classifierConsulted')} classifier calls · ${count('wrongIssue')} wrong issues · ${count('missingAdvice')} missing workarounds</p><p class="hint">Select a history to inspect its trace and rerun it with different settings.</p><div class="table"><table><thead><tr><th>History</th><th>Consulted</th><th>Result</th></tr></thead><tbody>${rows.map((r,i)=>`<tr><td><button class="row" data-index="${i}">${esc(r.plan.name)}</button></td><td>${r.events.includes('classifierConsulted')?'Yes':'No'}</td><td>${r.events.includes('wrongIssue')?'<b class="bad">Split</b>':'Counted'}</td></tr>`).join('')}</tbody></table></div>`
   for(const b of out.querySelectorAll('button'))b.onclick=()=>{
     const row=rows[b.dataset.index]
     select.value='variant'; setup()
     row.plan.name.split(' ').forEach((v,i)=>variants.querySelectorAll('select')[i].value=v)
     out.innerHTML=result(row)
     $('.work').scrollIntoView()
   }
 }
 run.onclick=async()=>{
   const k=select.value==='variant'?[...variants.querySelectorAll('select')].map(s=>s.value).join('-'):select.value
   for(const control of document.querySelectorAll('.work select,.work button'))control.disabled=true
   out.textContent='Running on ta-verify…'
   try{
     const response=await fetch('/run/'+k,{method:'POST',headers:{'X-Verify-Lab':'1'}})
     if(!response.ok)throw Error('The run could not finish. Try again in a moment.')
     const rows=await response.json()
     if(k==='matrix')matrix(rows);else out.innerHTML=result(rows[0])
   }catch(e){out.textContent=e.message}
   finally{for(const control of document.querySelectorAll('.work select,.work button'))control.disabled=false}
 }
}
