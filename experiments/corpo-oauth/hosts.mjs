import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { readFileSync, readdirSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { compileCharts, Host, SimulatedClock } from '@tinyactors/node';
import {ProcessorWork,stale} from './processor-work.mjs';
const root=fileURLToPath(new URL('.',import.meta.url));
export const charts=readdirSync(root+'charts').filter(n=>n.endsWith('.scxml')).map(name=>({name,text:readFileSync(root+'charts/'+name,'utf8')}));
const types=['urn:corpo:authentication','urn:corpo:http','urn:corpo:crypto','urn:corpo:store','urn:corpo:clock','urn:corpo:audit'];
export class CLIHost {
  constructor(adapters,{binary=process.env.TINYACTORS_BIN || 'tinyactors'}={}) {
    this.adapters=adapters;this.seq=0;this.pending=new Map();this.effects=[];this.transcript=[];this.stderr='';this.work=new ProcessorWork(adapters);this.stopped=new Set();this.closed=false;this.draining=null;this.exited=false;
    this.child=spawn(binary,['run','--system','corpo','--wall-start',String(1795680000n*1000000000n),...types.flatMap(t=>['--io-processor',t]),...charts.map(c=>root+'charts/'+c.name)],{stdio:['pipe','pipe','pipe']});
    this.child.stderr.on('data',d=>this.stderr+=d);
    this.child.on('error',e=>{for(const p of this.pending.values()) p.reject(e);this.pending.clear()});
    this.child.on('exit',code=>{this.exited=true;for(const p of this.pending.values()) p.reject(Error(`CLI exited ${code}: ${this.stderr}`));this.pending.clear()});
    createInterface({input:this.child.stdout}).on('line',line=>{
      const message=JSON.parse(line);this.transcript.push({direction:'out',message});
      if(message.method==='effect.send')this.effects.push(message.params);
      else if(message.id!==undefined){const p=this.pending.get(message.id);this.pending.delete(message.id);if(message.error){const error=Error(JSON.stringify(message.error));error.rpcError=message.error;p?.reject(error)}else p?.resolve(message.result)}
      else if(message.method==='effect.error')this.stderr+=JSON.stringify(message);
    });
  }
  call(method,params={}) {
    if(this.closed)return Promise.reject(Error('Host closed'));const id=++this.seq;const message={jsonrpc:'2.0',id,method,params};this.transcript.push({direction:'in',message});
    return new Promise((resolve,reject)=>{this.pending.set(id,{resolve,reject});this.child.stdin.write(JSON.stringify(message)+'\n')});
  }
  async spawn(chart,params){return (await this.call('run.spawn',{chart,params})).session}
  async send(target,event,data){await this.call('run.send',{target,event,data})}
  async idle(){
    if(this.closed)return;
    if(this.draining)return this.draining;
    this.draining=(async()=>{
      for(let i=0;i<500;i++){
        const version=this.work.version;
        await this.call('run.turn');
        for(const e of this.effects.splice(0))if(!this.stopped.has(String(e.session)))this.work.start(e,async result=>{
          if(this.closed||this.stopped.has(String(e.session)))return;
          try{await this.call('run.send',{target:e.session,event:result[0],data:result[1],sendid:e.sendid,origintype:e.type});}
          catch(error){if(!stale(error))throw error;}
          this.queuePump();
        });
        await this.work.checkpoint();this.work.check();
        if(!this.effects.length&&this.work.version===version){
          await this.work.prune(async session=>{try{await this.call('actor.state',{session:Number(session)});return true;}catch(error){if(stale(error))return false;throw error;}});
          // Pruning itself performs asynchronous RPCs: replies/effects may arrive
          // while those state reads are pending. Recheck the mailbox barrier.
          await this.work.checkpoint();this.work.check();
          if(!this.effects.length&&this.work.version===version)return;
        }
      }
      throw Error('Effect loop exceeded 500 turns');
    })();
    try{return await this.draining;}finally{this.draining=null;}
  }
  queuePump(){
    this.needsPump=true;if(this.pumpQueued||this.closed)return;this.pumpQueued=true;
    queueMicrotask(async()=>{try{while(this.needsPump&&!this.closed){this.needsPump=false;if(this.draining)await this.draining;if(!this.closed)await this.idle();}}catch(error){this.work.errors.push(error);}finally{this.pumpQueued=false;}});
  }
  async settle(options){return this.work.settle(()=>this.idle(),options);}
  async advance(seconds){this.adapters.time+=seconds;await this.call('run.advanceTime',{by:`${seconds}s`});await this.idle();}
  async state(session){return this.call('actor.state',{session});}
  async stop(session){
    if(this.closed)return;const cancelled=new Set([Number(session)]),parents=new Map();let cursor=0;
    do{const page=await this.call('actor.list',{cursor,limit:512});cursor=page.cursor;for(const id of page.sessions){try{const info=await this.call('actor.get',{session:id});parents.set(Number(id),Number(info.parent));}catch(error){if(!stale(error))throw error;}}}while(cursor!==null);
    for(let changed=true;changed;){changed=false;for(const[id,parent]of parents)if(cancelled.has(parent)&&!cancelled.has(id)){cancelled.add(id);changed=true;}}
    for(const id of cancelled){this.stopped.add(String(id));this.work.cancel(id);}
    this.effects=this.effects.filter(effect=>!cancelled.has(Number(effect.session)));
    try{await this.call('run.terminate',{target:session});}catch(error){if(!stale(error))throw error;}
    await this.idle();for(const id of cancelled)this.stopped.delete(String(id));
  }
  async close(){
    if(this.closed)return;this.work.close();this.closed=true;
    this.child.stdin.end();if(!this.exited)await new Promise(resolve=>this.child.once('exit',resolve));
    if(this.stderr)throw Error(this.stderr);
  }
}

export class EmbeddedHost {
  constructor(adapters,{realClock=false}={}) {
    this.adapters=adapters;this.work=new ProcessorWork(adapters);this.closed=false;this.draining=null;
    const fast=globalThis[Symbol.for('corpo.fast-tests')];this.fast=fast;
    const pooled=!realClock&&fast?.hostPool?.pop();
    if(pooled){this.host=pooled.host;this.clock=pooled.clock;this.owner=pooled.owner;this.owner.current=this;return;}
    this.clock=realClock?null:new SimulatedClock();this.owner={current:this};
    let compiled;
    if(fast?.compiledImage)compiled=fast.compiledImage;
    else{const result=compileCharts(charts,{resolver:(base,source)=>readFileSync(new URL(source,new URL('charts/',import.meta.url)),'utf8')});if(fast){fast.compiledImage=result.image;result.close();compiled=fast.compiledImage;}else compiled=result;}
    const owner=this.owner;
    this.host=new Host(compiled,{system:'corpo',datamodel:fast?'native':'quickjs',...(this.clock?{clock:this.clock}:{}),
      onDone(actor){owner.current.work.cancel(actor.id);},
      ioProcessors:Object.fromEntries(types.map(type=>[type,{receive(send){
        const current=owner.current;
        current.work.start({type,event:send.event,data:structuredClone(send.data),session:send.session,sendid:send.sendid},result=>{if(!current.closed){try{send.answer(result[0],result[1]);}catch(error){if(!stale(error))throw error;}}});
        // The binding snapshots a Send only for a promise-returning handler.
        // A resolved acknowledgement preserves answer() after this callback;
        // the external operation itself remains separately tracked.
        return Promise.resolve();
      }}]))});
    compiled.close?.();
  }
  async spawn(chart,params){if(this.closed)throw Error('Host closed');return Number(this.host.spawn(chart,{params}).id);}
  async send(target,event,data){if(this.closed)throw Error('Host closed');this.host.send(BigInt(target),event,data);}
  async idle(){
    if(this.closed)return;if(this.draining)return this.draining;
    this.draining=(async()=>{for(let i=0;i<500;i++){
      const version=this.work.version;await this.host.idle();await this.work.checkpoint();await this.host.idle();this.work.check();
      if(this.work.version===version){await this.work.prune(async session=>{try{await this.host.actorState({session:Number(session)});return true;}catch(error){if(stale(error))return false;throw error;}});return;}
    }throw Error('Effect loop exceeded 500 turns');})();
    try{return await this.draining;}finally{this.draining=null;}
  }
  async settle(options){return this.work.settle(()=>this.idle(),options);}
  async advance(seconds){this.adapters.time+=seconds;this.clock.increment(seconds*1000);await this.idle();}
  async state(session){return this.host.actorState({session});}
  async stop(session){if(this.closed)return;this.work.cancel(session);try{this.host.terminate(BigInt(session));}catch(error){if(!stale(error))throw error;}await this.idle();}
  async inspect(){const result=[];for(const actor of await this.host.actors()){const session=Number(actor.id);try{const info=await this.host.actorGet({session}),state=await this.host.actorState({session}),ctx=await this.host.actorContext({session});result.push({session,chart:info.chart,parent:info.parent,state:state.value,profiles:Array.from(ctx.variables.appliedProfiles || [])});}catch{}}return result;}
  async close(){
    if(this.closed)return;this.work.close();
    if(this.fast){for(const actor of await this.host.actors()){try{this.host.terminate(actor.id);}catch(error){if(!stale(error))throw error;}}await this.host.idle();(this.fast.hostPool??=[]).push({host:this.host,clock:this.clock,owner:this.owner});}
    else this.host.close();
    this.closed=true;
  }
}
