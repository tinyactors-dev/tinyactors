// The OAuth Lab page. The world (every party's tinyactors host, the simulated
// network and clock, the scenario stepper) runs in a module Worker
// (lab/worker.mjs, lab/engine.mjs); this page only sends it commands and draws
// the events it sends back (contracts/lab-page.xsd): the cast before anything
// runs, the messages on the wire, the people's browsers, and each party's
// charts, drawn by scxmljs's <scxml-view> from a session that shows the
// configurations tinyactors reports and runs nothing.
import {compile,parseSCXML} from '../vendor/scxmljs/trusted.js';
import '../vendor/scxmljs/view.js';
import {LAB_SOURCES} from '../sources.mjs';
{
const PROTOCOL='urn:corpo:lab-page';
const $=id=>document.getElementById(id);
const el=(name,attributes={},...children)=>{const node=document.createElement(name);for(const [k,v] of Object.entries(attributes))if(v!==undefined&&v!==null&&v!==false)node.setAttribute(k,v===true?'':v);for(const child of children)if(child!==null&&child!==undefined)node.append(child);return node};
const sources=new Map(LAB_SOURCES);
const reduced=matchMedia('(prefers-reduced-motion: reduce)');

// ---- the engine: a module Worker, or (where a page cannot start one) in this page
let send=()=>{};
async function startEngine() {
  let started=false;
  const receive=message=>{if(message?.event==='ready')started=true;handle(message)};
  const inPage=async()=>{
    // A sandbox that refuses module Workers still gets the lab, on the main thread.
    const [{LabEngine},tinyactors]=await Promise.all([import('./engine.mjs'),import('../vendor/tinyactors-wasm/index.mjs')]);
    const engine=new LabEngine({tinyactors,sources:LAB_SOURCES,post:message=>setTimeout(()=>receive(structuredClone(message)))});
    engine.queue=engine.ready();
    send=(event,data={})=>engine.command({type:PROTOCOL,event,data});
    window.labEngine='page';
  };
  try{
    const worker=new Worker(new URL('worker.mjs',import.meta.url),{type:'module'});
    worker.onmessage=event=>receive(event.data);
    worker.onerror=event=>{
      event.preventDefault?.();
      if(!started){worker.terminate();inPage().catch(error=>showProblem('The engine could not start: '+error.message));return}
      showProblem('The engine stopped: '+(event.message||'an error in the Worker'));
    };
    send=(event,data={})=>worker.postMessage({type:PROTOCOL,event,data});
    window.labEngine='worker';
  }catch{await inPage()}
}

// ---- state the events build
const state={scenarios:[],scenario:null,cast:new Map(),columns:new Map(),lanes:[],progress:null,configurations:new Map(),browsers:new Map(),messages:0,selected:null,selectedActor:null,lastParty:null};
window.labState=state;

function handle(message) {
  if(!message||message.type!==PROTOCOL)return;
  const {event,data}=message;
  if(event==='ready')return ready(data);
  if(event==='scenario')return loaded(data);
  if(event==='progress')return progress(data);
  if(event==='narration')return narration(data);
  if(event==='message')return wire(data);
  if(event==='configuration')return configuration(data);
  if(event==='browser')return browser(data);
  if(event==='failure')return showProblem(data.message);
}
function showProblem(text){$('now-text').textContent=text;$('now-text').classList.add('bad')}

function ready({scenarios}) {
  state.scenarios=scenarios;
  const select=$('scenario');select.replaceChildren(...scenarios.map(s=>el('option',{value:s.file},s.title)));
  let saved=null;try{saved=localStorage.getItem('lab-scenario')}catch{}
  const fromHash=decodeURIComponent(location.hash.slice(1));
  select.value=scenarios.find(s=>s.file===fromHash+'.xml')?.file||scenarios.find(s=>s.file===saved)?.file||scenarios[0].file;
  select.disabled=false;
  select.onchange=()=>{try{localStorage.setItem('lab-scenario',select.value)}catch{}load()};
  $('reset').onclick=()=>send('reset');
  $('step').onclick=()=>send('step');
  $('run').onclick=()=>state.progress?.running?send('pause'):send('run',{pace:reduced.matches?0:650});
  load();
}
function load(){send('load',{scenario:$('scenario').value})}

// ---- the cast: who is who, as a picture, before anything runs
function loaded(data) {
  state.scenario=data;state.cast=new Map(data.cast.map(m=>[m.id,m]));state.configurations.clear();state.browsers.clear();state.messages=0;state.selected=null;state.selectedActor=null;state.lastParty=null;
  $('title').textContent=data.title;$('description').textContent=data.description;
  // Columns follow the relationships: people first, then what they use, then what that trusts.
  const column=new Map();for(const m of data.cast)if(m.kind==='person')column.set(m.id,0);
  for(let pass=0;pass<data.cast.length;pass++)for(const link of data.links)if(column.has(link.from))column.set(link.to,Math.max(column.get(link.to)??0,column.get(link.from)+1));
  for(const m of data.cast)if(!column.has(m.id))column.set(m.id,1);
  state.columns=column;
  const count=Math.max(...column.values())+1,cast=$('cast');
  cast.style.setProperty('--columns',count);cast.replaceChildren();
  for(let c=0;c<count;c++){
    const members=data.cast.filter(m=>column.get(m.id)===c);
    const stack=el('div',{class:'cast-column'});
    for(const m of members){
      const card=el('article',{class:'card '+m.kind,id:'card-'+slug(m.id),'data-party':m.id},
        el('h3',{},m.label),
        el('p',{class:'about'},m.about),
        m.trusts?el('p',{class:'trusts'},el('span',{},'Trusts '),m.trusts+'.'):null,
        m.charts.length?el('p',{class:'charts'},...m.charts.flatMap((chart,i)=>[i?' ':'',el('code',{},chart)])):null,
        el('p',{class:'host'},el('span',{},m.host||'a browser, named '+m.name),m.kind==='person'?null:el('span',{class:'count'},'')));
      if(m.kind!=='person'){card.tabIndex=0;card.setAttribute('role','button');card.setAttribute('aria-label','Show the charts of '+m.name);card.onclick=card.onkeydown=e=>{if(e.type==='keydown'&&e.key!=='Enter'&&e.key!==' ')return;e.preventDefault?.();$('follow').checked=false;select(m.id)}}
      stack.append(card);
    }
    cast.append(stack);
    if(c<count-1){
      const labels=[...new Set(data.links.filter(l=>column.get(l.from)===c&&column.get(l.to)===c+1).map(l=>l.label))];
      cast.append(el('div',{class:'link','data-from-column':c},el('span',{class:'arrow','aria-hidden':'true'}),...labels.map(label=>el('span',{class:'link-label'},label))));
    }
  }
  // The lanes of the wire, in the same order.
  state.lanes=[...data.cast].sort((a,b)=>column.get(a.id)-column.get(b.id)).map(m=>m.id);
  $('lanes').style.setProperty('--lanes',state.lanes.length);$('wire').style.setProperty('--lanes',state.lanes.length);
  $('lanes').replaceChildren(...state.lanes.map(id=>{const m=state.cast.get(id);return el('div',{class:'lane-name'},el('strong',{},short(m)),el('span',{},m.host||'browser'))}));
  $('wire').replaceChildren();$('wire-count').textContent='0 messages';
  $('now-step').textContent='Before the first step';$('now-text').textContent='Press Step to run the first step, or Run to play the whole story.';$('now-text').classList.remove('bad');$('now-spec').replaceChildren();
  upNext(0);
  $('people').replaceChildren(...data.cast.filter(m=>m.kind==='person').map(m=>personCard(m)));
  const tabs=$('parties');tabs.replaceChildren(...data.cast.filter(m=>m.kind!=='person').map(m=>{const b=el('button',{type:'button',role:'tab','aria-selected':'false','data-party':m.id},short(m));b.onclick=()=>{$('follow').checked=false;select(m.id)};return b}));
  $('actors').replaceChildren();
  showChart(null);
  prepare([...new Set(data.cast.flatMap(m=>m.charts))]);
  try{history.replaceState(null,'','#'+data.file.replace(/\.xml$/,''))}catch{}
}
const slug=id=>id.replace(/[^a-z0-9]+/gi,'-');
function short(m){if(m.kind==='person')return m.label.split(' and ')[0];return m.name}
function laneOf(id){if(state.cast.has(id))return id;const person=id.replace(/ \(tab \d+\)$/,'');return state.cast.has(person)?person:null}

function progress(data) {
  if(!data)return;
  state.progress=data;
  $('progress').textContent='step '+Math.min(data.next,data.total)+' of '+data.total;
  $('clock').textContent='t + '+Math.floor(data.seconds/60)+':'+String(Math.floor(data.seconds%60)).padStart(2,'0');
  const end=data.next>=data.total;
  const preparing=!!state.preparing;
  $('step').disabled=preparing||data.busy||data.running||end;$('reset').disabled=preparing||data.busy&&!data.running;
  $('run').disabled=preparing||end&&!data.running;$('run').textContent=data.running?'Pause':'Run';
  $('run').setAttribute('aria-pressed',String(data.running));
  document.body.dataset.state=data.running?'running':data.busy||preparing?'busy':end?'done':'idle';
}

// ---- the narration of each step, and a marker in the wire
function narration(data) {
  const total=state.scenario?.steps.length||0;
  $('now-step').textContent='Step '+(data.step+1)+' of '+total+(data.ok?'':' did not hold');
  $('now-text').textContent=data.text+(data.ok?'':' '+data.problem);$('now-text').classList.toggle('bad',!data.ok);
  const spec=$('now-spec');spec.replaceChildren();
  if(data.spec)spec.append('Shows ',data.href?el('a',{href:data.href,target:'_blank',rel:'noopener'},data.spec):data.spec);
  upNext(data.step+1);
  if(data.kind!=='expect'){
    const row=el('li',{class:'step-row'},el('span',{class:'step-number'},String(data.step+1)),el('span',{class:'step-text'},data.text));
    appendRow(row);
  }else{
    const row=el('li',{class:'check-row'+(data.ok?'':' bad')},el('span',{},(data.ok?'✓ ':'✗ ')+data.text.replace(/^Check: /,'')));
    appendRow(row);
  }
}

function upNext(index) {
  const steps=state.scenario?.steps||[],next=steps.slice(index).find(s=>s.kind!=='expect');
  $('now-next').textContent=next?'Next: '+next.text:index>=steps.length?'The story is over. Reset to play it again, or act as one of the people below.':'';
}

// ---- the wire: one row per message, an arrow between two lanes
function wire(data) {
  const from=laneOf(data.from),to=laneOf(data.to);
  if(from===null||to===null)return;
  state.messages++;$('wire-count').textContent=state.messages+' messages';
  const a=state.lanes.indexOf(from),b=state.lanes.indexOf(to),n=state.lanes.length;
  const left=Math.min(a,b),right=Math.max(a,b);
  const bad=data.kind==='refused'||(data.status>=400);
  const row=el('li',{class:'msg '+data.kind+(bad?' bad':'')+(b<a?' leftward':''),title:(data.method?data.method+' ':'')+(data.url||'')+'\n'+data.from+' → '+data.to});
  row.style.setProperty('--from',(left+.5)/n);row.style.setProperty('--to',(right+.5)/n);
  row.append(el('span',{class:'shaft'}),el('span',{class:'label'},el('span',{class:'verb'},data.kind==='request'?data.method:data.kind==='refused'?'TLS':String(data.status)),' ',data.summary.replace(/^\d{3} ?/,'')));
  appendRow(row);
  light(from,to,data.kind);
  if(data.kind==='response'&&state.cast.get(from)?.kind!=='person')state.lastParty=from;
}
let scrollQueued=false;
function appendRow(row) {
  const box=$('wire-scroll'),list=$('wire');
  const stick=box.scrollHeight-box.scrollTop-box.clientHeight<80;
  list.append(row);
  if(stick&&!scrollQueued){scrollQueued=true;requestAnimationFrame(()=>{scrollQueued=false;box.scrollTop=box.scrollHeight})}
}
const lit=new Map();
function light(from,to,kind) {
  for(const id of [from,to]){const card=$('card-'+slug(id));if(card)flash(card,'hot')}
  const cf=state.columns.get(from),ct=state.columns.get(to);
  for(const link of document.querySelectorAll('#cast .link')){const c=Number(link.dataset.fromColumn);if(c>=Math.min(cf,ct)&&c<Math.max(cf,ct)){link.classList.toggle('back',ct<cf);flash(link,'hot')}}
}
function flash(node,cls){node.classList.add(cls);clearTimeout(lit.get(node));lit.set(node,setTimeout(()=>node.classList.remove(cls),reduced.matches?400:1100))}

// ---- people: each browser, its page, its buttons and its links
function personCard(m) {
  const card=el('article',{class:'browser','data-person':m.id},
    el('div',{class:'browser-bar'},el('strong',{},m.label),el('button',{type:'button',class:'quiet','data-action':'tab',title:'Another tab: its own page, the same cookies'},'New tab')),
    el('div',{class:'address'},el('span',{class:'status'},'—'),el('span',{class:'url'},'A new tab')),
    el('div',{class:'page'},el('p',{class:'page-title'},'Nothing open yet'),el('p',{class:'page-text'},'')),
    el('div',{class:'buttons'}),
    el('div',{class:'bookmarks'}));
  card.querySelector('[data-action=tab]').onclick=()=>send('tab',{person:m.id});
  return card;
}
function browser(data) {
  state.browsers.set(data.person,data);
  const person=laneOf(data.person);let card=document.querySelector('.browser[data-person="'+CSS.escape(data.person)+'"]');
  if(!card&&person){const m={...state.cast.get(person),id:data.person,label:data.person.replace(/^\w/,c=>c.toUpperCase())};card=personCard(m);card.querySelector('[data-action=tab]').remove();$('people').append(card)}
  if(!card)return;
  const status=card.querySelector('.status'),url=card.querySelector('.url');
  status.textContent=data.status===undefined?'—':String(data.status);status.className='status'+(data.status>=400||data.status===0?' bad':data.status?' good':'');
  if(data.url){const u=new URL(data.url);url.replaceChildren(el('b',{},u.host),u.pathname+(u.search?'?…':''));url.title=data.url}
  card.querySelector('.page-title').textContent=data.title||(data.url?pageKind(data):'Nothing open yet');
  card.querySelector('.page-text').textContent=data.title?data.text:data.text.slice(0,160);
  card.querySelector('.buttons').replaceChildren(...data.buttons.map(label=>{const b=el('button',{type:'button'},label);b.onclick=()=>send('press',{person:data.person,button:label});return b}));
  card.querySelector('.bookmarks').replaceChildren(...data.links.map(link=>{const b=el('button',{type:'button',class:'link-button',title:link.url},link.label);b.onclick=()=>send('open',{person:data.person,url:link.url});return b}));
}
function pageKind(data){return data.status>=400?'An error page':'A JSON answer'}

// ---- inside a party: its actors, and one actor's chart drawn by scxmljs
function configuration(data) {
  state.configurations.set(data.party,data.actors);
  const card=$('card-'+slug(data.party));
  const count=card?.querySelector('.count');
  if(count)count.textContent=data.actors.length===1?'1 actor':data.actors.length+' actors';
  if($('follow').checked&&state.lastParty===data.party&&state.selected!==data.party)select(data.party);
  else if(!state.selected&&state.cast.get(data.party)?.kind!=='person'&&$('follow').checked&&data.actors.some(a=>a.chart!=='maintenance'))select(data.party);
  else if(state.selected===data.party)drawActors();
}
function select(party) {
  state.selected=party;state.selectedActor=null;
  if(state.shown&&state.shown.party!==party)showChart(null);
  for(const b of $('parties').querySelectorAll('button'))b.setAttribute('aria-selected',String(b.dataset.party===party));
  for(const card of document.querySelectorAll('#cast .card'))card.classList.toggle('selected',card.dataset.party===party);
  drawActors();
}
function drawActors() {
  const actors=state.configurations.get(state.selected)||[],list=$('actors');
  // Follow: the actor whose states changed last, the maintenance cycle last of all.
  const previous=list.__shown||new Map();
  let changed=null;for(const a of actors){const key=a.states.join(',');if(previous.get(a.session)!==key&&a.chart!=='maintenance')changed=a.session}
  list.__shown=new Map(actors.map(a=>[a.session,a.states.join(',')]));
  if(!actors.some(a=>a.session===state.selectedActor)||($('follow').checked&&changed))state.selectedActor=changed||actors.find(a=>a.chart!=='maintenance')?.session||actors[0]?.session||null;
  list.replaceChildren(...(actors.length?actors.map(a=>{
    const b=el('button',{type:'button','aria-pressed':String(a.session===state.selectedActor)},el('span',{class:'actor-chart'},a.chart+(a.parent?' (invoked)':'')),el('span',{class:'actor-states'},a.states.join(', ')));
    b.onclick=()=>{$('follow').checked=false;state.selectedActor=a.session;drawActors()};
    return el('li',{},b);
  }):[el('li',{class:'empty'},'No actor is running here.')]));
  const actor=actors.find(a=>a.session===state.selectedActor);
  if(actor)showChart(actor);
  else if(state.shown&&state.shown.party===state.selected)$('chart-state').textContent=state.shown.states+' · ended';
}

// A session for <scxml-view> that runs nothing: it holds a model compiled by
// scxmljs and the configuration tinyactors reports, and says what changed
// with the microstep and macrostep events the view listens to. One session
// and one view per chart, made before the story runs: laying out a chart is
// the view's costliest work, and showing another actor of the chart only
// changes the configuration.
class ShownSession extends EventTarget {
  constructor(model,id){super();this.model=model;this.sessionId=id;this.status='running';this.active=new Set();this.invocations=[];this.controller=new AbortController();this.clock={now:()=>performance.now()}}
  get signal(){return this.controller.signal}
  get configuration(){return [...this.active].sort((a,b)=>a.order-b.order)}
  isActiveNode(node){return this.active.has(node)}
  activeStateIds(){return this.configuration.map(s=>s.id)}
  send(){}
  dispose(){this.controller.abort()}
  /** The active states, from the leaf ids tinyactors reports; jump: another actor's, so no transition is shown firing. */
  show(ids,{jump=false}={}) {
    const next=new Set();
    for(const id of ids){let node=this.model.byId.get(id);while(node&&node.kind!=='scxml'){next.add(node);node=node.parent}}
    const entered=[...next].filter(s=>!this.active.has(s)).sort((a,b)=>a.order-b.order),exited=[...this.active].filter(s=>!next.has(s));
    if(!entered.length&&!exited.length)return;
    // The transitions that most likely fired: from a state left to a state entered.
    const transitions=jump?[]:exited.flatMap(s=>s.transitions||[]).filter(t=>t.targets?.some(target=>entered.includes(target)));
    this.active=next;
    this.dispatchEvent(Object.assign(new Event('microstep'),{event:null,transitions,entered,exited}));
    this.dispatchEvent(Object.assign(new Event('macrostep'),{event:null,configuration:this.configuration}));
  }
}
const models=new Map();
function model(chart) {
  if(models.has(chart))return models.get(chart);
  let result=null;
  const text=sources.get('charts/'+chart+'.scxml');
  if(text){try{const root=parseSCXML(text);result=compile(root,{loader:src=>sources.get(src.replace(/^(\.\.\/)+/,''))??'',source:text})}catch(error){console.warn('scxmljs could not compile '+chart+': '+error.message);result=null}}
  models.set(chart,result);return result;
}
const views=new Map();
function viewFor(chart) {
  if(views.has(chart))return views.get(chart);
  const compiled=model(chart);let entry=null;
  if(compiled){
    const view=el('scxml-view',{'max-states':'150',interactive:'false',announce:'off',warnings:'off','data-chart':chart,'aria-label':'The chart '+chart});
    $('views').append(view);
    const session=new ShownSession(compiled,'lab-'+chart);view.session=session;
    entry={view,session,actor:null};
  }
  views.set(chart,entry);return entry;
}
/** Lays out the charts of the cast, one at a time between frames, before the story runs. */
async function prepare(charts) {
  state.preparing=true;progress(state.progress);
  for(const chart of charts){if(views.has(chart))continue;await new Promise(resolve=>setTimeout(resolve,16));viewFor(chart)}
  state.preparing=false;if(state.progress)progress(state.progress);
}
function showChart(actor) {
  for(const entry of views.values())entry?.view.classList.remove('on');
  $('views').classList.toggle('empty',!actor);
  if(!actor){state.shown=null;$('chart-name').textContent='No chart yet';$('chart-state').textContent='';return}
  const entry=viewFor(actor.chart);
  $('chart-name').textContent=state.cast.get(state.selected)?.name+' · '+actor.chart+'.scxml';
  $('chart-state').textContent=actor.states.join(', ');
  state.shown={actor:actor.session,party:state.selected,states:actor.states.join(', ')};
  if(!entry){$('chart-state').textContent+=' (scxmljs cannot draw this chart)';return}
  entry.view.classList.add('on');
  entry.session.show(actor.states,{jump:entry.actor!==actor.session});entry.actor=actor.session;
}

startEngine();
}
