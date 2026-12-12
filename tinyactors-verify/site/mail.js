import {campaign, policies} from '/model.js'
const el=id=>document.querySelector('#'+id)
const controls=['policy','audience','size','edit','redeploy','recover'].map(el)
for(const [value,name] of Object.entries(policies))el('policy').add(new Option(name,value))
const params=new URLSearchParams(location.search)
for(const input of controls){
  const value=params.get(input.id)
  if(input.type==='checkbox')input.checked=value!=='no'
  else if([...input.options].some(o=>o.value===value))input.value=value
  input.onchange=paint
}
const number=n=>n.toLocaleString('en-US')
const time=m=>'09:'+String(m).padStart(2,'0')
const labels={missing:'missing by 09:20',duplicate:'received duplicates',unwanted:'outside the audience',changed:'received the edit'}
function paint(){
  const params=new URLSearchParams(controls.map(i=>[i.id,i.type==='checkbox'?(i.checked?'yes':'no'):i.value]))
  history.replaceState({},'',location.pathname+'?'+params)
  const settings={policy:el('policy').value,size:Number(el('size').value),edit:el('edit').value==='yes',
    audience:el('audience').value,redeploy:el('redeploy').checked,recover:Number(el('recover').value)}
  const pair=['reply','request'].map(lost=>campaign({...settings,lost}))
  el('pair').innerHTML=pair.map(({mail,expected,copies,violations},i)=>{
    const failures=Object.entries(violations).filter(([,ids])=>ids.length)
    const title=i?'Request lost':'Reply lost'
    const rows=mail.map(m=>`<div class="envelope"><span>✉ &nbsp;Spring tides</span><small>v${m.version} · ${time(m.time)}</small></div>`).join('')
    return `<section class="inbox ${failures.length?'oops':''}"><span class="eyebrow">${i?'B':'A'} · ${title}</span>
    <h2>${mail.length} ${mail.length===1?'email':'emails'} for Charlie</h2>
    <div class="letters">${rows||'<div class="empty">No message by 09:20</div>'}</div>
    <strong>${number(copies)} emails · ${number(expected)} expected</strong>
    ${failures.map(([k,ids])=>`<p>${number(ids.length)} ${labels[k]} · #${ids[0]}${ids.length>1?' …':''}</p>`).join('')||'<p>All inboxes match the promise.</p>'}</section>`
  }).join('')
  const [a,b]=pair
  const notes=[]
  if(a.violations.duplicate.length)notes.push('Retrying helps B and gives Charlie a second copy in A. Try “Reuse the delivery key”.')
  else if(b.violations.missing.length)notes.push('Stopping avoids a duplicate in A and leaves Charlie waiting in B.')
  else notes.push('Both histories give Charlie one copy. The gateway remembers the original key when the worker retries.')
  if(a.violations.unwanted.length)notes.push(settings.audience==='current'?'New readers received an old post.':'People who left during the outage still got mail.')
  if(a.violations.changed.length)notes.push('Some readers received a different edition from the one Alice published.')
  el('lesson').textContent=notes.join(' ')
  el('timeline').innerHTML=pair.map((row,i)=>`<h3>${i?'B · Request lost':'A · Reply lost'}</h3>
    ${row.history.map(e=>`<div class="moment"><time>${time(e.time)}</time><div><strong>${e.event}</strong><br>${e.detail}</div></div>`).join('')}`).join('')
}
paint()
