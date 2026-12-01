import { createMachine,createActor,assign,raise,fromCallback,SimulatedClock } from 'xstate';
import vm from 'node:vm';
import { factories,model as compiledModel } from './generated/provider-machines.mjs';
import { sources } from './generated/xstate-sources.mjs';
import {createHash} from 'node:crypto';
import { readFileSync,existsSync } from 'node:fs';
import {ProcessorWork} from './processor-work.mjs';
const NS='http://www.w3.org/2005/07/scxml';
const children=(n,tag)=>n.children.filter(c=>c.ns===NS && (!tag||c.tag===tag));
const first=(n,tag)=>children(n,tag)[0];
const duration=text=>{const m=/^(\d+(?:\.\d+)?)(ms|s)?$/.exec(text);if(!m)throw Error('Invalid SCXML delay '+text);return Number(m[1])*(m[2]==='s'?1000:1)};
function expression(scope,source){return vm.runInContext('('+source+')',scope,{timeout:1000})}
function eventScope(context,event){context.scope._event={name:event.type,data:event.data,sendid:event.sendid,origin:event.origin,invokeid:event.invokeid};return context.scope}
function dataOf(node,scope){const content=first(node,'content');if(content)return content.attrs.expr?expression(scope,content.attrs.expr):content.text;const params=children(node,'param');return Object.fromEntries(params.map(p=>[p.attrs.name,p.attrs.expr?expression(scope,p.attrs.expr):expression(scope,p.attrs.location)]))}
export function buildMachine(ast,host){
 const chart=ast.attrs.name,prefix='chart-'+chart;
 const actions=nodes=>nodes.filter(n=>n.ns===NS).map(node=>{
  const a=node.attrs;
  if(node.tag==='assign')return assign(({context,event})=>{const scope=eventScope(context,event);scope.__assignment=expression(scope,a.expr);vm.runInContext(a.location+'=__assignment',scope);delete scope.__assignment;return {scope}});
  if(node.tag==='script')return ({context,event})=>{vm.runInContext(node.text,eventScope(context,event),{timeout:1000})};
  if(node.tag==='send')return ({context,event,self})=>{
   const scope=eventScope(context,event),name=a.eventexpr?expression(scope,a.eventexpr):a.event,target=a.targetexpr?expression(scope,a.targetexpr):a.target;
   const id=a.id || 'send.'+(++context.sequence);
   if(a.idlocation){scope.__sendId=id;vm.runInContext(a.idlocation+'=__sendId',scope);delete scope.__sendId;}
   const data=dataOf(node,scope);
   if(a.type){host.effect(self,context.session,{type:a.type,event:name,data,sendid:id});return;}
   const e={type:name,data,sendid:id,origin:'tinyactors://corpo/#_scxml_'+context.session};
   const deliver=()=>{if(!target)self.send(e);else if(target==='#_parent')context.parent?.send(e);else if(target.startsWith('#_')){const child=self.getSnapshot().children[target.slice(2)];if(!child)throw Error('Missing invocation '+target);child.send(e);}else host.address(target)?.send(e)};
   if(a.delay || a.delayexpr)host.schedule(context.session,id,deliver,duration(a.delayexpr?expression(scope,a.delayexpr):a.delay));else deliver();
  };
  if(node.tag==='cancel')return ({context,event})=>host.cancel(context.session,a.sendidexpr?expression(eventScope(context,event),a.sendidexpr):a.sendid);
  if(node.tag==='raise')return raise(({context,event})=>({type:a.eventexpr?expression(eventScope(context,event),a.eventexpr):a.event,data:dataOf(node,eventScope(context,event))}));
  if(node.tag==='log')return ({context,event})=>host.logs.push({session:context.session,label:a.label,content:a.expr?expression(eventScope(context,event),a.expr):undefined});
  throw Error('Unsupported executable SCXML element '+node.tag);
 });
 function transition(n){const a=n.attrs;return { ...(a.target?{target:a.target.split(/\s+/).map(id=>'#'+prefix+'-'+id),reenter:a.type!=='internal'}:{}),...(a.cond?{guard:({context,event})=>!!expression(eventScope(context,event),a.cond)}:{}),actions:actions(n.children)};}
 function state(n){const a=n.attrs;const out={id:prefix+'-'+a.id};
  if(n.tag==='final')out.type='final';
  if(a.initial)out.initial=a.initial;
  const nested=children(n).filter(c=>c.tag==='state'||c.tag==='final');if(nested.length)out.states=Object.fromEntries(nested.map(c=>[c.attrs.id,state(c)]));
  out.entry=actions(children(n,'onentry').flatMap(n=>n.children));out.exit=actions(children(n,'onexit').flatMap(n=>n.children));
  // Completion is resolved while XState builds the next snapshot. Keep its
  // data in the ordered assign stream, before builtin done-event raises.
  if(n.tag==='final')out.entry.push(assign(({context,event})=>{const scope=eventScope(context,event),done=first(n,'donedata');scope.__doneValue=done?dataOf(done,scope):null;return {scope}}));
  out.on={};const automatic=[];const eventful=[];
  for(const t of children(n,'transition')){if(!t.attrs.event)automatic.push(transition(t));else {const compiled=transition(t);const guard=compiled.guard;compiled.guard=({context,event})=>t.attrs.event.split(/\s+/).some(e=>e==='*' || event.type===e || event.type.startsWith(e.replace(/\.\*$/,'')+'.')) && (!guard || guard({context,event}));eventful.push(compiled);}}
  if(automatic.length)out.always=automatic;if(eventful.length)out.on['*']=eventful;
  if(nested.length)out.onDone={actions:raise(({context})=>({type:'done.state.'+a.id,data:context.scope.__doneValue}))};
  const invocations=children(n,'invoke');if(invocations.length)out.invoke=invocations.map(invoke=>{
   const id=invoke.attrs.id,source=invoke.attrs.src.replace(/\.scxml$/,'');
   return {id,src:fromCallback(({input,sendBack,receive})=>{
    const child=host.start(source,input.params,{parent:input.parent,onDone:output=>sendBack({type:'done.invoke.'+id,data:output,invokeid:id}),onError:error=>sendBack({type:'error.execution',data:{reason:error.message}})});
    receive(event=>host.sendEvent(child,event));return()=>host.stop(child);
   }),input:({context,event,self})=>({params:dataOf(invoke,eventScope(context,event)),parent:self})};
  });
  return out;
 }
 const roots=children(ast).filter(n=>n.tag==='state'||n.tag==='final');
 return createMachine({id:prefix,initial:ast.attrs.initial || roots[0]?.attrs.id,context:({input})=>{
  const scope=vm.createContext({});for(const d of children(first(ast,'datamodel')||{children:[]},'data'))scope[d.attrs.id]=d.attrs.expr?expression(scope,d.attrs.expr):undefined;
  Object.assign(scope,structuredClone(input.params));for(const script of children(ast,'script'))vm.runInContext(script.text,scope,{timeout:1000});
  return {scope,session:input.session,parent:input.parent,sequence:0};
 },states:Object.fromEntries(roots.map(n=>[n.attrs.id,state(n)])),output:({context})=>context.scope.__doneValue});
}
export class XStateHost {
 constructor(adapters,{realClock=false}={}){for(const source of sources){const path=new URL(source.file,import.meta.url);if(existsSync(path) && createHash('sha256').update(readFileSync(path)).digest('hex')!==source.sha256)throw Error('XState source changed; run npm run compile:xstate: '+source.file)}this.logs=[];this.adapters=adapters;this.clock=realClock?globalThis:new SimulatedClock();this.registry=new Map(compiledModel.map(m=>[m.attrs.name,m]));this.actors=new Map();this.next=0;this.work=new ProcessorWork(adapters);this.pending=this.work.pending;this.timers=new Map();this.errors=[];}
 start(chart,params,{parent,onDone,onError}={}){const ast=this.registry.get(chart);if(!ast)throw Error('Unknown chart '+chart);const session=++this.next;const actor=createActor(factories[chart](this),{clock:this.clock,input:{params,session,parent}});this.actors.set(session,actor);actor.subscribe({next:snapshot=>{if(snapshot.status==='done'){this.clearTimers(session);this.work.cancel(session);onDone?.(snapshot.output);this.actors.delete(session)}},error:error=>{this.errors.push(error);onError?.(error)},complete:()=>{this.clearTimers(session);this.work.cancel(session);this.actors.delete(session)}});actor.start();return session;}
 async spawn(chart,params){return this.start(chart,params)}
 async send(session,event,data){this.sendEvent(session,{type:event,data})}
 sendEvent(session,event){const actor=this.actors.get(session);if(!actor || actor.getSnapshot().status!=='active')throw Error('Actor ended');actor.send(event)}
 address(target){const m=/#_scxml_(\d+)$/.exec(target);return m?this.actors.get(Number(m[1])):null}
 effect(actor,session,effect){this.work.start({...effect,session},result=>{if(actor.getSnapshot().status==='active')actor.send({type:result[0],data:result[1],sendid:effect.sendid});});}
 schedule(session,id,fn,ms){const key=session+':'+id;this.cancel(session,id);this.timers.set(key,this.clock.setTimeout(()=>{this.timers.delete(key);fn()},ms))}
 cancel(session,id){const key=session+':'+id;if(this.timers.has(key)){this.clock.clearTimeout(this.timers.get(key));this.timers.delete(key)}}
 clearTimers(session){for(const key of this.timers.keys())if(key.startsWith(session+':'))this.cancel(session,key.slice(String(session).length+1))}
 stop(session){this.work.cancel(session);this.actors.get(session)?.stop();this.clearTimers(session);this.actors.delete(session)}
 async idle(){for(let n=0;n<500;n++){if(this.errors.length)throw this.errors[0];const version=this.work.version;await this.work.checkpoint();this.work.check();await this.work.prune(session=>this.actors.get(Number(session))?.getSnapshot().status==='active');if(this.work.version===version)return;}throw Error('Effect loop did not settle');}
 async settle(options){return this.work.settle(()=>this.idle(),options);}
 async advance(seconds){this.adapters.time+=seconds;this.clock.increment(seconds*1000);await this.idle()}
 async state(session){const s=this.actors.get(session)?.getSnapshot();if(!s || s.status!=='active')throw Error('Actor ended');return {value:s.value}}
 async inspect(){return Array.from(this.actors,([session,actor])=>{const s=actor.getSnapshot();return {session,chart:actor.logic.id.replace('chart-',''),parent:s.context.parent?.getSnapshot()?.context?.session || null,state:s.value,profiles:Array.from(s.context.scope.appliedProfiles || [])}})}
 async close(){this.work.close();for(const session of this.actors.keys())this.stop(session)}
}
