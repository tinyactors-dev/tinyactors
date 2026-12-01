// A browser-based application in the lab whose tokens live in a service worker
// (OAuth 2.1 7.6): the browser's script contexts for one origin (the window and
// the service worker, each an actor: charts/spa-window.scxml and
// charts/spa-service-worker.scxml), the storage partitions a browser gives them,
// postMessage between them, and a script injected into the window (cross-site
// scripting), which runs with exactly the window's reach.
//
// Storage, as browsers partition it for one origin:
//   local, session     localStorage, sessionStorage: the window's (not workers')
//   indexeddb, cache   IndexedDB, CacheStorage: persistent, shared by the window
//                      and the origin's workers
//   window-memory      the window's script heap (its chart's variables)
//   worker-memory      the service worker's global scope: no window script
//                      reaches it, and it ends with the worker
import {clientHost} from './agents.mjs';

const REACH={window:['local','session','indexeddb','cache','window-memory'],worker:['indexeddb','cache','worker-memory']};
export const PERSISTENT_SHARED=['indexeddb','cache'];

export class BrowserStorage {
  constructor(){this.areas=Object.fromEntries(['local','session','indexeddb','cache','window-memory','worker-memory'].map(area=>[area,new Map()]))}
  /** What a context may do: the areas within its reach, nothing else (a SecurityError). */
  access(context,{op,area,key,value}) {
    if(!REACH[context]?.includes(area))return{ok:false,error:'SecurityError'};
    const store=this.areas[area];
    if(op==='put'){store.set(key,structuredClone(value));return{ok:true}}
    if(op==='get')return store.has(key)?{ok:true,value:structuredClone(store.get(key))}:{ok:true};
    if(op==='delete'){store.delete(key);return{ok:true}}
    return{ok:false,error:'NotSupportedError'};
  }
  /** The browser restarts: memory is gone, persistent storage stays. */
  restart(){for(const area of ['session','window-memory','worker-memory'])this.areas[area].clear()}
}

/** A single-page application at origin, signing people in at issuer for its
    resource. options.image runs another compiled image (a mutant). */
export async function singlePageApp(world,origin,{issuer,resource=issuer+'/mcp',scope='mcp:read',name='Notes SPA'}={}) {
  const storage=new BrowserStorage(),contexts=new Map(),actors={};let host=null;
  const deliveries=[];
  const platform={async perform(event,d,session) {
    const context=contexts.get(String(session));
    if(!context)throw Error('No browser context for session '+session);
    if(event==='storage')return['storage.ok',storage.access(context,d)];
    if(event==='post-message'){
      // window.postMessage / client.postMessage: same origin, delivered as an event.
      const to=d.to==='worker'?actors.worker:d.to==='window'?actors.window:null;
      if(to===null)return['post-message.ok',{delivered:false}];
      deliveries.push({from:context,to:d.to,message:structuredClone(d.message)});
      queueMicrotask(()=>host.send(to,'message',{source:context,origin,message:structuredClone(d.message)}).then(()=>host.settle({timeoutMs:30000})).catch(()=>{}));
      return['post-message.ok',{delivered:true}];
    }
    throw Error('Unsupported browser request '+event);
  }};
  const registered=await world.fetch(issuer+'/register',{method:'POST',from:origin,json:{client_name:name,redirect_uris:[origin+'/callback'],token_endpoint_auth_method:'none',grant_types:['authorization_code','refresh_token'],application_type:'web',scope}});
  if(registered.status!==201)throw Error('The SPA could not register: '+JSON.stringify(registered.body));
  const base=await clientHost(world,origin,{platform});host=base.host;
  const cfg={issuer,clientId:registered.body.client_id,redirectUri:origin+'/callback',resource,scope};
  actors.worker=await host.spawn('spa-service-worker',{cfg});contexts.set(String(actors.worker),'worker');
  actors.window=await host.spawn('spa-window',{cfg});contexts.set(String(actors.window),'window');
  await host.idle();
  const page=response=>({status:response.status,headers:{...response.headers,...(typeof response.body==='object'?{'Content-Type':'application/json'}:{})},body:typeof response.body==='object'?JSON.stringify(response.body):response.body});
  world.site(origin,async request=>{
    const path=request.url.pathname;
    if(path==='/')return{status:200,headers:{'Content-Type':'text/html'},body:'<!doctype html><title>'+name+'</title><script src="/app.js"></script>'};
    if(path==='/login')return page(await base.answer(actors.window,'login',{}));
    // A navigation inside the worker's scope is a fetch event of the worker.
    if(path==='/callback')return page(await base.answer(actors.worker,'fetch',{params:Object.fromEntries(request.url.searchParams)}));
    if(path==='/call')return page(await base.answer(actors.window,'call',{}));
    return{status:404,headers:{},body:'Not found'};
  });
  const spa={origin,cfg,host,storage,actors,deliveries,registered,
    /** Everything a script injected into the window can see and do: the window's
        storage areas, its script heap (the window chart's variables), the
        messages the worker sent it, and postMessage to the worker. */
    async inject() {
      const context=await host.host.actorContext({session:actors.window});
      const readable=Object.fromEntries(REACH.window.filter(area=>area!=='window-memory').map(area=>[area,Object.fromEntries(storage.areas[area])]));
      return{
        storage:readable,
        heap:structuredClone(context.variables),
        received:deliveries.filter(d=>d.to==='window').map(d=>d.message),
        denied:REACH.worker.filter(area=>!REACH.window.includes(area)).map(area=>[area,storage.access('window',{op:'get',area,key:'tokens'})]),
        async postMessage(message){const before=deliveries.length;await host.send(actors.worker,'message',{source:'window',origin,message});await host.settle({timeoutMs:30000});return deliveries.slice(before).filter(d=>d.to==='window').map(d=>d.message)},
      };
    },
    /** The browser restarts: the worker's memory ends with it. */
    restart(){storage.restart()},
  };
  return spa;
}
/** Whether any of text's secrets appears in what the injected script reached. */
export function exposes(reached,secrets){const seen=JSON.stringify({storage:reached.storage,heap:reached.heap,received:reached.received});return secrets.filter(Boolean).some(secret=>seen.includes(secret))}
