// The OAuth Lab page: a world of providers, client applications and people's
// browsers (lab/world.mjs), every party a statechart on tinyactors compiled to
// WebAssembly, replaying the scenarios of lab/scenarios/ step by step, or played
// by hand. It draws the wire (every request and answer between parties), each
// person's page, and each party's running actors on their charts.
{
const base=new URL('../',import.meta.url);
const $=id=>document.getElementById(id);
const SVG='http://www.w3.org/2000/svg';
const svg=(name,attributes={},text)=>{const node=document.createElementNS(SVG,name);for(const [k,v] of Object.entries(attributes))node.setAttribute(k,v);if(text!==undefined)node.textContent=text;return node};
const el=(name,attributes={},text)=>{const node=document.createElement(name);for(const [k,v] of Object.entries(attributes))node.setAttribute(k,v);if(text!==undefined)node.textContent=text;return node};
const host=origin=>{try{return new URL(origin).host}catch{return origin}};

let tinyactors,image,scenarios=[],modules;
let world=null,scenario=null,next=0,running=false,selectedParty=null,selectedActor=null,drawQueued=false;

async function boot() {
  try{
    // The charts, scenarios and policy script are XML islands in the page (#sources).
    const islands=[...document.querySelectorAll('#sources script[data-path]')];
    const source=path=>{const island=islands.find(s=>s.dataset.path===path);if(!island)throw Error('No '+path+' in the page');return island.text.trim()};
    const charts=islands.filter(s=>s.hasAttribute('data-chart')).map(s=>s.dataset.path.slice('charts/'.length));
    tinyactors=await import(new URL('vendor/tinyactors-wasm/index.mjs',base).href);
    modules={world:await import(new URL('lab/world.mjs',base).href),scenario:await import(new URL('lab/scenario.mjs',base).href),charts:await import(new URL('lab/charts.mjs',base).href)};
    image=await modules.charts.compileImage(tinyactors,charts,async path=>source(path));
    scenarios=islands.filter(s=>s.hasAttribute('data-scenario')).map(s=>({file:s.dataset.path,...modules.scenario.readScenario(source(s.dataset.path))}));
    const select=$('scenario');select.replaceChildren(...scenarios.map((s,i)=>{const o=el('option',{value:String(i)},s.title);return o}));
    let saved=0;try{saved=Number(localStorage.getItem('lab-scenario')||0)}catch{}
    select.value=String(scenarios[saved]?saved:0);
    select.onchange=()=>{try{localStorage.setItem('lab-scenario',select.value)}catch{};reset()};
    $('reset').onclick=reset;$('zoom').onclick=()=>{const full=$('chart').classList.toggle('full');$('zoom').setAttribute('aria-pressed',String(full));$('zoom').textContent=full?'Fit':'Full size';drawActors()};$('step').onclick=()=>step();$('run').onclick=run;
    new ResizeObserver(()=>drawWire()).observe($('wire'));
    await reset();
  }catch(error){$('description').textContent='The lab could not start: '+error.message;console.error(error)}
}

async function reset() {
  running=false;
  if(world){const old=world;world=null;await old.close().catch(()=>{})}
  scenario=scenarios[Number($('scenario').value)];next=0;selectedParty=null;selectedActor=null;
  $('description').textContent=scenario.description;$('say').textContent='';
  world=new modules.world.World({tinyactors,image,datamodel:'quickjs'});
  world.subscribe(event=>{if(event.kind==='say'){$('say').textContent=event.text}queueDraw()});
  setBusy(true);
  try{await modules.scenario.setUp(world,scenario)}catch(error){$('say').textContent='Setting up failed: '+error.message}
  setBusy(false);await render();
}
async function step() {
  if(!world||next>=scenario.steps.length)return false;
  setBusy(true);
  const current=scenario.steps[next++];
  try{await modules.scenario.runStep(world,current)}catch(error){$('say').textContent='Step '+next+' did not hold: '+error.message;running=false}
  setBusy(false);await render();return true;
}
async function run(){running=true;while(running&&await step())await new Promise(resolve=>setTimeout(resolve,matchMedia('(prefers-reduced-motion: reduce)').matches?0:350));running=false;await render()}
function setBusy(busy){for(const id of ['step','run','reset'])$(id).disabled=busy;if(!busy){$('step').disabled=$('run').disabled=!scenario||next>=scenario.steps.length}}

async function render() {
  if(!world)return;
  const minutes=Math.floor((world.now()-modules.world.LAB_START)/60),seconds=(world.now()-modules.world.LAB_START)%60;
  $('clock').textContent='t + '+minutes+'m '+String(seconds).padStart(2,'0')+'s';
  $('progress').textContent='step '+Math.min(next,scenario.steps.length)+' / '+scenario.steps.length;
  drawWire();drawPeople();await drawActors();
}
function queueDraw(){if(drawQueued)return;drawQueued=true;requestAnimationFrame(()=>{drawQueued=false;drawWire()})}

// ---- the wire: lanes of parties, a row per request, answer, note or clock tick
function lanes() {
  const order=[...world.browsers.keys(),...(world.clients?world.clients.keys():[]),...world.providers.keys(),'https://login.lab'];
  for(const e of world.events)for(const party of [e.from,e.to])if(party&&!order.includes(party))order.push(party);
  return order;
}
function drawWire() {
  const box=$('wire');if(!world){box.replaceChildren();return}
  const events=world.events.filter(e=>['request','response','say','clock','expect'].includes(e.kind));
  $('wire-count').textContent=events.filter(e=>e.kind==='request').length+' requests';
  const names=lanes(),W=Math.max(box.parentElement.clientWidth,names.length*120),gap=W/names.length,row=26,top=16,H=top+events.length*row+16;
  const x=name=>gap*(names.indexOf(name)+.5);
  const root=svg('svg',{width:W,height:H,viewBox:`0 0 ${W} ${H}`,role:'img','aria-label':'Requests between the parties'});
  const head=svg('svg',{width:W,height:28,viewBox:`0 0 ${W} 28`,'aria-hidden':'true'});
  names.forEach(name=>{root.append(svg('line',{x1:x(name),x2:x(name),y1:0,y2:H,class:'lane'}));head.append(svg('text',{x:x(name),y:18,'text-anchor':'middle',class:'lane-name'},host(name)))});
  $('wire-lanes').replaceChildren(head);
  events.forEach((e,i)=>{
    const y=top+i*row+row/2;
    if(e.kind==='say'){const note=svg('g');note.append(svg('rect',{x:8,y:y-row/2+3,width:W-16,height:row-6,rx:4,class:'note'}));const t=svg('text',{x:16,y:y+4,class:'note-text'},e.text.length>W/6.5?e.text.slice(0,Math.floor(W/6.5))+'…':e.text);note.append(svg('title',{},e.text),t);root.append(note);return}
    if(e.kind==='clock'){root.append(svg('text',{x:8,y:y+4,class:'tick'},'⏱ +'+e.seconds+' s'));return}
    if(e.kind==='expect'){root.append(svg('text',{x:8,y:y+4,class:e.ok?'tick':'label-bad'},(e.ok?'✓ ':'✗ ')+e.person+(e.ok?' sees what the story expects':': '+e.problems.join('; '))));return}
    const from=x(e.from),to=x(e.to),dir=Math.sign(to-from)||1,bad=e.kind==='response'&&e.status>=400;
    const cls=e.kind==='request'?'req':'res'+(bad?' bad':'');
    root.append(svg('path',{d:`M${from} ${y} L${to-dir*6} ${y}`,class:cls}));
    root.append(svg('path',{d:`M${to} ${y} l${-dir*7} -4 l0 8 z`,class:(e.kind==='request'?'req-head':'res-head')+(bad?' bad-head':'')}));
    const label=e.kind==='request'?e.method+' '+e.path.split('?')[0]:String(e.status)+(e.location?' → '+host(new URL(e.location,e.from).origin)+new URL(e.location,e.from).pathname:'');
    const t=svg('text',{x:(from+to)/2,y:y-5,'text-anchor':'middle',class:e.kind==='request'?'':'label-res'+(bad?' label-bad':'')},label);
    t.append(svg('title',{},e.kind==='request'?e.method+' '+e.path:label));root.append(t);
  });
  box.replaceChildren(root);
  const scroller=box.parentElement;if(scroller.scrollHeight-scroller.scrollTop-scroller.clientHeight<200)scroller.scrollTop=scroller.scrollHeight;
}

// ---- people: each browser's page, its buttons, and what it can open
function drawPeople() {
  const box=$('people');box.replaceChildren();
  for(const [name,browser] of world.browsers){
    const card=el('article',{class:'person'}),headLine=el('div',{class:'person-head'});
    headLine.append(el('strong',{},name));
    if(!name.includes('(tab')){const tab=el('button',{type:'button',title:'Open another tab with the same cookies'},'+ tab');tab.onclick=()=>{world.tab(name);render()};headLine.append(tab)}
    card.append(headLine);
    const page=browser.page;
    if(page){
      const line=el('div',{class:'address'});line.append(el('span',{class:'status'+(page.status>=400?' bad':'')},String(page.status)),document.createTextNode(' '+page.url));card.append(line);
      const title=typeof page.body==='string'?/<title>([^<]*)<\/title>/.exec(page.body)?.[1]:null;
      if(title)card.append(el('div',{class:'page-title'},title));
      else card.append(el('pre',{class:'page-body'},typeof page.body==='string'?page.body.slice(0,400):JSON.stringify(page.body,null,1)));
    }else card.append(el('div',{class:'address'},'A new tab'));
    const actions=el('div',{class:'actions'});
    if(page)for(const form of browser.forms())for(const button of form.buttons){const b=el('button',{type:'button'},button.label);b.onclick=()=>act(()=>browser.submit(button.label));actions.append(b)}
    for(const client of (world.clients||new Map()).values()){
      const label=host(client.origin);
      for(const [text,path] of [['Sign in to '+label,'/login'],['Call whoami','/call?tool=whoami'],['Sign out','/logout']]){const b=el('button',{type:'button',class:'go'},text);b.onclick=()=>act(()=>browser.open(client.origin+path));actions.append(b)}
    }
    card.append(actions);box.append(card);
  }
}
async function act(action){setBusy(true);try{await action()}catch(error){$('say').textContent=error.message}setBusy(false);await render()}

// ---- actors: each party's running actors, and the chart of the one selected
function leaves(state){if(typeof state==='string')return[state];if(!state||typeof state!=='object')return[];return Object.values(state).flatMap(leaves)}
async function drawActors() {
  const parties=[...(world.clients||new Map()).values(),...world.providers.values()];
  if(!selectedParty||!parties.some(p=>p.origin===selectedParty))selectedParty=parties[0]?.origin;
  const chips=$('parties');chips.replaceChildren(...parties.map(p=>{const b=el('button',{type:'button',role:'tab','aria-selected':String(p.origin===selectedParty)},host(p.origin));b.onclick=()=>{selectedParty=p.origin;selectedActor=null;drawActors()};return b}));
  const party=parties.find(p=>p.origin===selectedParty);const list=$('actors');list.replaceChildren();if(!party)return;
  const actors=await party.host.inspect();
  if(!actors.length)list.append(el('li',{class:'empty'},'No actor is running here.'));
  for(const actor of actors){
    const states=leaves(actor.state),li=el('li'),b=el('button',{type:'button','data-session':String(actor.session),'aria-pressed':'false'});
    b.append(el('span',{},actor.chart+(actor.parent?' ⤷':'')),el('span',{class:'state'},states.join(', ')));
    b.onclick=()=>{selectedActor=actor.session;drawActors()};li.append(b);list.append(li);
  }
  const chosen=actors.find(a=>a.session===selectedActor)||actors.find(a=>a.chart!=='maintenance')||actors[0];
  if(chosen){selectedActor=chosen.session;for(const b of list.querySelectorAll('button'))b.setAttribute('aria-pressed',String(b.dataset.session===String(chosen.session)));await drawChart(chosen.chart,new Set(leaves(chosen.state)))}
  else{$('chart-name').textContent='Chart';$('chart-state').textContent='';$('chart').replaceChildren(el('p',{class:'hint'},'Nothing is running at '+host(party.origin)+'.'))}
}
const svgCache=new Map();
async function chartSVG(name){if(!svgCache.has(name))svgCache.set(name,fetch(new URL('lab/diagrams/'+name+'.svg',base)).then(r=>r.ok?r.text():null).catch(()=>null));return svgCache.get(name)}
async function drawChart(name,active) {
  const box=$('chart'),text=await chartSVG(name);
  if(!text){box.replaceChildren(el('p',{class:'hint'},'No diagram for '+name+'.'));return}
  $('chart-name').textContent=name+'.scxml';$('chart-state').textContent=[...active].join(', ');
  const holder=el('div',{class:'diagram'});holder.innerHTML=text;
  let first=null;
  for(const label of holder.querySelectorAll('text.ta-name')){
    if(!active.has(label.textContent.trim()))continue;
    let shape=label.previousElementSibling;while(shape&&shape.tagName!=='rect')shape=shape.previousElementSibling;
    if(shape){shape.classList.add('ta-highlight');first??=shape}
  }
  box.replaceChildren(holder);
  if(first){const r=first.getBoundingClientRect(),b=box.getBoundingClientRect();box.scrollBy({left:r.left-b.left-b.width/2+r.width/2,top:r.top-b.top-b.height/2+r.height/2})}
}

boot();
}
