// The lab's engine: one World (lab/world.mjs) and the scenario stepper, driven
// by commands and reporting what happens as events. Both are the messages of
// the lab's page protocol (contracts/lab-page.xsd, processor urn:corpo:lab-page):
// {type, event, data}. The page runs it in a module Worker (lab/worker.mjs), so
// every party's tinyactors host, the simulated network and the stepper stay off
// the main thread; Node's tests run it in process and check every message
// against its contract.
//
//   commands (page -> engine)   load, step, run, pause, reset, open, press, tab
//   events   (engine -> page)   ready, scenario, progress, narration, message,
//                               configuration, browser, failure
import {World,LAB_START} from './world.mjs';
import {readScenario,relationships,setUp,runStep} from './scenario.mjs';
import {compileImage} from './charts.mjs';

export const PROTOCOL='urn:corpo:lab-page';
const host=origin=>{try{return new URL(origin).host}catch{return String(origin)}};
const leaves=state=>typeof state==='string'?[state]:state&&typeof state==='object'?Object.values(state).flatMap(leaves):[];
const sleep=ms=>new Promise(resolve=>setTimeout(resolve,ms));

export class LabEngine {
  /** {tinyactors, sources: [[path, text]], post(message), datamodel, image}: image, the
   *  charts compiled ahead (site/stage-lab.mjs), or none to compile them here. */
  constructor({tinyactors,sources,post,datamodel='quickjs',image}) {
    this.tinyactors=tinyactors;this.image=image;this.sources=new Map(sources);this.post=post;this.datamodel=datamodel;
    this.scenarios=[...this.sources.keys()].filter(path=>path.startsWith('lab/scenarios/')).map(path=>({file:path.slice('lab/scenarios/'.length),...readScenario(this.sources.get(path))}));
    this.queue=Promise.resolve();this.world=null;this.scenario=null;this.next=0;this.running=false;this.generation=0;
  }
  emit(event,data){this.post({type:PROTOCOL,event,data})}
  /** Commands run one at a time, in order; pause takes effect at once. */
  command({event,data={}}) {
    if(event==='pause'){this.running=false;this.progress();return this.queue}
    this.queue=this.queue.then(()=>this.perform(event,data)).catch(error=>this.emit('failure',{message:String(error?.message||error)}));
    return this.queue;
  }
  async perform(event,data) {
    if(event==='load')return this.load(data.scenario);
    if(!this.world)throw Error('No scenario is loaded');
    if(event==='reset')return this.load(this.scenario.file);
    if(event==='step')return this.step();
    if(event==='run')return this.run(data.pace??400);
    const browser=this.world.browsers.get(data.person);
    if(event==='tab'){const tab=this.world.tab(data.person);this.browserState(tab);return}
    if(!browser)throw Error('No person '+data.person);
    this.busy=true;this.progress();
    try{
      if(event==='open'){this.world.trace({kind:'say',text:this.label(data.person)+' opens '+data.url+'.',person:data.person});await browser.open(data.url)}
      else if(event==='press'){this.world.trace({kind:'say',text:this.label(data.person)+' presses “'+data.button+'”.',person:data.person});await browser.submit(data.button)}
      else throw Error('Unknown command '+event);
    }catch(error){this.emit('failure',{message:String(error.message||error)})}
    finally{this.busy=false;await this.inspectAll();this.browserState(browser);this.progress()}
  }
  async ready() {
    if(!this.image)this.image=await compileImage(this.tinyactors,[...this.sources.keys()].filter(p=>p.startsWith('charts/')).map(p=>p.slice('charts/'.length)),async path=>{const text=this.sources.get(path);if(text===undefined)throw Error('No source '+path);return text});
    this.emit('ready',{scenarios:this.scenarios.map(s=>({file:s.file,title:s.title,description:s.description}))});
  }
  label(person){return this.scenario?.cast.find(m=>m.kind==='person'&&m.name===person)?.label?.split(' and ')[0]||person}

  async load(file) {
    const generation=++this.generation;this.running=false;
    if(this.world){const old=this.world;this.world=null;await old.close().catch(()=>{})}
    const scenario=this.scenarios.find(s=>s.file===file)||this.scenarios[0];
    this.scenario=scenario;this.next=0;this.busy=true;this.shown=undefined;this.lastConfigurations=new Map();
    this.emit('scenario',{file:scenario.file,title:scenario.title,description:scenario.description,
      cast:scenario.cast.map(member=>({id:member.kind==='person'?member.name:member.origin,kind:member.kind,name:member.name||member.origin,label:member.label||member.name||member.origin,
        about:member.about||'',trusts:member.trusts||'',host:member.kind==='person'?'':host(member.origin),charts:(member.charts||'').split(/\s+/).filter(Boolean)})),
      links:relationships(scenario),
      steps:scenario.steps.map((step,index)=>({index,kind:step.kind,text:narrate(step,this),...(step.person?{person:step.person}:{}),...(step.spec?{spec:step.spec}:{}),...(step.href?{href:step.href}:{})}))});
    const world=new World({tinyactors:this.tinyactors,image:this.image,datamodel:this.datamodel});this.world=world;
    world.subscribe(event=>{if(this.world===world&&this.generation===generation)this.observe(event)});
    this.progress();
    await setUp(world,scenario);
    // Setting up registers the applications at their servers: that traffic is
    // the cast's own, before the story starts, and is not shown.
    this.shown=world.sequence;
    this.busy=false;
    for(const browser of world.browsers.values())this.browserState(browser);
    await this.inspectAll();this.progress();
  }
  async step() {
    if(this.next>=this.scenario.steps.length)return false;
    const index=this.next++,step=this.scenario.steps[index];this.busy=true;this.progress();
    let ok=true,problem='';
    try{await runStep(this.world,step)}catch(error){ok=false;problem=String(error.message||error);this.running=false}
    this.emit('narration',{step:index,kind:step.kind,text:narrate(step,this),ok,...(problem?{problem}:{}),...(step.person?{person:step.person}:{}),...(step.spec?{spec:step.spec}:{}),...(step.href?{href:step.href}:{})});
    this.busy=false;await this.inspectAll();
    if(step.person)this.browserState(this.world.browsers.get(step.person));
    this.progress();return ok;
  }
  async run(pace) {
    this.running=true;this.progress();
    while(this.running&&this.world&&this.next<this.scenario.steps.length){
      if(!await this.step())break;
      if(this.running&&pace>0)await sleep(pace);
    }
    this.running=false;this.progress();
  }
  progress(){if(!this.scenario)return;this.emit('progress',{next:this.next,total:this.scenario.steps.length,running:this.running,busy:!!this.busy,seconds:(this.world?.now()??LAB_START)-LAB_START})}

  observe(event) {
    if(event.seq<=(this.shown??Infinity))return;
    if(event.kind==='request'||event.kind==='response'||event.kind==='tls-refused'){
      this.emit('message',wire(event,this.world));
      if(event.kind==='response'&&this.world.parties.has(event.from))this.inspectLater(event.from);
    }
  }
  /** Each party's running actors and their active states: after every exchange
      a party answers, and after every step. */
  inspectLater(party){(this.pending??=new Set()).add(party);this.inspecting??=Promise.resolve().then(async()=>{while(this.pending.size){const [next]=this.pending;this.pending.delete(next);await this.inspect(next)}this.inspecting=null})}
  hostsOf(origin) {
    const world=this.world;if(!world)return[];
    const provider=world.providers.get(origin);if(provider)return[provider.host];
    const client=world.clients?.get(origin);if(client)return[client.host];
    const agent=world.agents?.get(origin);if(agent)return[agent.host,...(agent.publisher?.host?[agent.publisher.host]:[])];
    return[];
  }
  async inspect(party) {
    const world=this.world,actors=[];
    for(const actorHost of this.hostsOf(party))for(const actor of await actorHost.inspect().catch(()=>[]))actors.push({session:String(actor.session),chart:actor.chart.replace(/\.scxml$/,''),...(actor.parent!==undefined&&actor.parent!==null?{parent:String(actor.parent)}:{}),states:leaves(actor.state)});
    if(this.world!==world)return;
    const key=JSON.stringify(actors);if((this.lastConfigurations??=new Map()).get(party)===key)return;
    this.lastConfigurations.set(party,key);
    this.emit('configuration',{party,actors});
  }
  async inspectAll(){if(this.inspecting)await this.inspecting;for(const member of this.scenario.cast)if(member.kind!=='person')await this.inspect(member.origin)}

  /** A person's browser as the page shows it: the address, the page, its buttons. */
  browserState(browser) {
    if(!browser)return;
    const page=browser.page,body=page?.body;
    const html=typeof body==='string'&&/<[a-z!]/i.test(body);
    const title=html?(/<title>([^<]*)<\/title>/.exec(body)?.[1]||/<h1>([^<]*)<\/h1>/.exec(body)?.[1]||''):'';
    const heading=html?/<h1>([\s\S]*?)<\/h1>/.exec(body)?.[1]?.replace(/<[^>]+>/g,'')||'':'';
    const text=html?heading:typeof body==='string'?body:JSON.stringify(body??'');
    const buttons=page&&html?browser.forms().flatMap(form=>form.buttons.map(button=>button.label)):[];
    const apps=[...(this.world.clients?.values()||[])].map(client=>client.origin);
    const links=[...apps.flatMap(origin=>[{label:'Sign in to '+(this.scenario.cast.find(m=>m.origin===origin)?.name||host(origin)),url:origin+'/login'},{label:'Ask it to call the API',url:origin+'/call?tool=whoami'},{label:'Sign out',url:origin+'/logout'}])];
    for(const agent of this.world.agents?.values()||[]){const server=this.scenario.cast.find(m=>m.origin===agent.origin)?.server;if(server)links.push({label:'Ask the agent to call whoami',url:agent.origin+'/start?resource='+server+'/mcp&tool=whoami'})}
    this.emit('browser',{person:browser.name,...(page?{url:page.url,status:page.status}:{}),title,text:String(text).slice(0,280),buttons:[...new Set(buttons)],links,tab:browser.name.includes('(tab')});
  }
}

/** A step in plain words. */
function narrate(step,engine) {
  if(step.say)return step.say;
  const who=step.person?engine.label(step.person):'';
  if(step.kind==='expect'){
    const parts=[];if(step.origin)parts.push('is at '+host(step.origin));if(step.status)parts.push('got status '+step.status);if(step.text)parts.push('shows “'+step.text+'”');
    return 'Check: '+who+'’s browser '+parts.join(', ')+'.';
  }
  if(step.kind==='open')return who+' opens '+step.url+'.';
  if(step.kind==='press')return who+' presses “'+step.button+'”.';
  if(step.kind==='advance')return step.seconds+' seconds pass.';
  return step.kind;
}

/** One message on the wire: who to whom, the method and URL or the status, and a short summary. */
function wire(event,world) {
  if(event.kind==='tls-refused')return{seq:event.seq,at:event.at-LAB_START,kind:'refused',from:event.from,to:event.to,url:event.to,summary:'TLS refused: '+event.reason};
  if(event.kind==='request'){
    const url=event.to+event.path,path=event.path.split('?')[0],query=new URLSearchParams(event.path.split('?')[1]||''),body=event.body||{};
    let summary=path;
    if(path.endsWith('/authorize'))summary='authorization request'+(query.get('code_challenge')?', PKCE challenge':'')+(query.get('scope')?', scope '+query.get('scope'):'');
    else if(path.endsWith('/token'))summary='token request: '+(body.grant_type||'?').replaceAll('_',' ');
    else if(path.endsWith('/revoke'))summary='revoke the grant';
    else if(path.endsWith('/register'))summary='register a client';
    else if(path.includes('/.well-known/'))summary='read '+path.split('/.well-known/')[1].split('/')[0]+' metadata';
    else if(path.endsWith('/jwks'))summary='read signing keys';
    else if(path.endsWith('/mcp'))summary='MCP call'+(body.method?' '+body.method:'')+(event.headers?.authorization?', bearer token':'');
    else if(path.endsWith('/sign-in'))summary='sign-in page';
    else if(path.endsWith('/signed-in'))summary='sign in as '+(query.get('user')||'?');
    else if(/callback/.test(path))summary='back with '+(query.get('code')?'a code':query.get('error')||'an answer');
    return{seq:event.seq,at:event.at-LAB_START,kind:'request',from:event.from,to:event.to,method:event.method,url,summary};
  }
  const location=event.location?new URL(event.location,event.from):null;
  let summary=String(event.status);
  if(location)summary+=' → '+location.host+location.pathname;
  else if(event.body&&typeof event.body==='object'){const keys=Object.keys(event.body);summary+=keys.length?' {'+keys.slice(0,4).join(', ')+(keys.length>4?', …':'')+'}':''}
  return{seq:event.seq,at:event.at-LAB_START,kind:'response',from:event.from,to:event.to,status:event.status,url:location?location.href:'',summary};
}
