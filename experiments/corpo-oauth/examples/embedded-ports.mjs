// Lower-level embedding. The caller owns HTTP routing, browser binding and replies.
import {EmbeddedHost,providerConfig} from '../provider.mjs';
export function createProtocolRuntime({issuer,profile='oauth21',processors,configuration={}}){
  if(!processors||typeof processors.perform!=='function')throw Error('Provide the I/O processor contract');
  const publicIssuer=new URL(issuer);
  if(publicIssuer.protocol!=='https:'||publicIssuer.origin!==issuer)throw Error('Issuer must be an exact HTTPS origin');
  if((!configuration.authenticationProcessor||configuration.authenticationProcessor==='google')&&!configuration.googleClientId)throw Error('Supply the registered upstream Google client ID or a trusted authentication provider');
  const cfg={...providerConfig(issuer,Math.floor(Date.now()/1000),profile),...configuration};
  // This initial trusted host snapshot is not a replacement for chart clock reads.
  // Configuration never comes from untrusted endpoint parameters.
  if(cfg.issuer!==issuer||cfg.profile!==profile)throw Error('Configuration cannot replace issuer/profile');
  const host=new EmbeddedHost(processors,{realClock:true});
  return {
    host,configuration:cfg,
    start(chart,normalizedRequest){return host.spawn(chart,{cfg:{...cfg},req:normalizedRequest});},
    send(actor,event,data){return host.send(actor,event,data);},
    idle(){return host.idle();},
    settle(options){return host.settle(options);},
    stop(actor){return host.stop(actor);},
    close(){return host.close();},
  };
}
