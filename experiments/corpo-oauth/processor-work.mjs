// External work is not the actor mailbox. Track it separately so a processor
// promise cannot prevent timers, cancellation or mailbox quiescence.
export class ProcessorWork {
  constructor(adapters,{maxPending=1024,maxPendingPerActor=64}={}){this.maxPending=maxPending;this.maxPendingPerActor=maxPendingPerActor;this.adapters=adapters;this.pending=new Set();this.version=0;this.closed=false;this.errors=[];}
  start(effect,deliver){
    if(this.closed)return;
    const terminal=effect.type==='urn:corpo:http'&&['http.response','http.expired'].includes(effect.event);
    const sameClass=[...this.pending].filter(task=>task.terminal===terminal);
    // Reserve a separate bounded lane for terminal responses so overload in
    // an external backend cannot prevent the chart returning its failure.
    if(sameClass.length>=this.maxPending||sameClass.filter(task=>task.session===String(effect.session)).length>=this.maxPendingPerActor){
      this.version++;
      Promise.resolve().then(()=>deliver(['error.communication',{reason:'primitive_failed'}])).catch(error=>{if(!this.closed)this.errors.push(error);});
      return;
    }
    const task={session:String(effect.session),terminal,active:true,controller:new AbortController()};
    this.pending.add(task);this.version++;
    let result;
    try{result=this.adapters.perform(effect.type,effect.event,effect.data,effect.session,{signal:task.controller.signal,sendid:effect.sendid});}catch(error){result=Promise.reject(error);}
    task.work=Promise.resolve(result).then(result=>{if(task.active&&!this.closed&&result)return deliver(result);}).catch(error=>{
      if(!task.active||this.closed)return;
      this.adapters.onFailure?.({type:effect.type,event:effect.event,session:task.session});
      return deliver(['error.communication',{reason:'primitive_failed'}]);
    }).catch(error=>{if(task.active&&!this.closed)this.errors.push(error);}).finally(()=>{this.pending.delete(task);this.version++;});
  }
  release(task){if(!task.active)return;task.active=false;task.controller.abort(Error('Actor operation cancelled'));this.pending.delete(task);this.version++;}
  cancel(session){for(const task of this.pending)if(task.session===String(session)&&!task.terminal)this.release(task);}
  async prune(alive){
    const sessions=new Set([...this.pending].filter(task=>!task.terminal).map(task=>task.session));
    for(const session of sessions)if(!await alive(session))this.cancel(session);
  }
  async checkpoint(){await Promise.resolve();if(this.pending.size)await new Promise(resolve=>(globalThis.setImmediate??(fn=>setTimeout(fn,0)))(resolve));}
  check(){if(this.errors.length)throw this.errors.shift();}
  async settle(drain,{timeoutMs=15000}={}){
    if(!Number.isFinite(timeoutMs)||timeoutMs<=0)throw Error('Invalid processor completion timeout');
    let timer;
    const deadline=new Promise((_,reject)=>{timer=setTimeout(()=>reject(Error('External processor completion deadline exceeded')),timeoutMs);});
    try{
      for(;;){await drain();this.check();if(!this.pending.size)return;await Promise.race([deadline,...[...this.pending].map(task=>task.work)]);}
    }finally{clearTimeout(timer);}
  }
  close(){this.closed=true;for(const task of this.pending)this.release(task);}
}
export function stale(error){return error?.code===-32001&&error?.reason==='stale'||error?.status==='TA_ERROR_STALE'||error?.code==='TA_ERROR_STALE'||error?.rpcError?.code===-32001&&error.rpcError.data?.status==='TA_ERROR_STALE';}
