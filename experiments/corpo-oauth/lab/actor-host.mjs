// One provider's actor host in the lab: the compiled charts on a tinyactors Host
// (passed in: @tinyactors/node in Node's tests, @tinyactors/wasm in a browser),
// with the lab's processors behind its I/O processor types and the world's
// simulated clock. The loop is hosts.mjs's EmbeddedHost: run until no actor
// and no processor has work left.
import {ProcessorWork,stale} from '../processor-work.mjs';

export const processorTypes=['urn:corpo:authentication','urn:corpo:http','urn:corpo:crypto','urn:corpo:store','urn:corpo:clock','urn:corpo:audit','urn:corpo:client','urn:corpo:platform'];

export class ActorHost {
  /** {tinyactors, image, processors, system, datamodel, observe(event)} */
  constructor({tinyactors,image,processors,system,datamodel='native',observe=()=>{}}) {
    this.processors=processors;this.work=new ProcessorWork(processors);this.closed=false;this.draining=null;this.observe=observe;
    this.clock=new tinyactors.SimulatedClock();
    const self=this;
    this.host=new tinyactors.Host(image,{system,datamodel,clock:this.clock,
      onDone(actor){self.work.cancel(actor.id);self.observe({kind:'done',session:String(actor.id)})},
      ioProcessors:Object.fromEntries(processorTypes.map(type=>[type,{receive(send){
        self.work.start({type,event:send.event,data:structuredClone(send.data),session:send.session,sendid:send.sendid},result=>{
          if(!self.closed){try{send.answer(result[0],result[1])}catch(error){if(!stale(error))throw error}}
        });
        return Promise.resolve();
      }}]))});
  }
  async spawn(chart,params){if(this.closed)throw Error('Host closed');const actor=this.host.spawn(chart,{params});this.observe({kind:'spawn',chart,session:String(actor.id)});return Number(actor.id)}
  async send(target,event,data){if(this.closed)throw Error('Host closed');this.observe({kind:'input',session:String(target),event});this.host.send(BigInt(target),event,data)}
  async idle() {
    if(this.closed)return;if(this.draining)return this.draining;
    this.draining=(async()=>{for(let i=0;i<500;i++){
      const version=this.work.version;await this.host.idle();await this.work.checkpoint();await this.host.idle();this.work.check();
      if(this.work.version===version){await this.work.prune(async session=>{try{await this.host.actorState({session:Number(session)});return true}catch(error){if(stale(error))return false;throw error}});return}
    }throw Error('Effect loop exceeded 500 turns')})();
    try{return await this.draining}finally{this.draining=null}
  }
  async settle(options){return this.work.settle(()=>this.idle(),options)}
  /** Moves this host's clock; the world moves every host's together. */
  async advance(seconds){this.clock.increment(seconds*1000);await this.idle()}
  async state(session){return this.host.actorState({session})}
  async stop(session){if(this.closed)return;this.work.cancel(session);try{this.host.terminate(BigInt(session))}catch(error){if(!stale(error))throw error}await this.idle()}
  /** Every running actor: its chart, its parent and its active state configuration. */
  async inspect() {
    const result=[];
    for(const actor of await this.host.actors()){const session=Number(actor.id);try{const info=await this.host.actorGet({session}),state=await this.host.actorState({session});result.push({session,chart:info.chart,parent:info.parent,state:state.value})}catch{}}
    return result;
  }
  async close(){if(this.closed)return;this.work.close();this.host.close();this.closed=true}
}
