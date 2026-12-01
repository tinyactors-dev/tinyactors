// A device of the device authorization grant in the lab (RFC 8628): a television
// (lab/devices.mjs's Device, with no browser of its own in use) running the
// device-client chart on a host of its own. It registers at the issuer as a
// public client for the device grant, then shows a user code; the person enters
// it with a browser on another device (their phone) while the television polls.
import {clientHost} from './agents.mjs';
import {Device} from './devices.mjs';

export const DEVICE_GRANT='urn:ietf:params:oauth:grant-type:device_code';

/** A television at name that wants access to issuer's resource. */
export async function deviceClient(world,name,{issuer,resource=issuer+'/mcp',scope='mcp:read',clientName='Living room TV',grantTypes=[DEVICE_GRANT,'refresh_token']}={}) {
  const device=new Device(world,name),app={id:'tv.'+name,deliver:async()=>({status:404,headers:{},body:'Not a browser app'})};
  const base=await clientHost(world,'https://'+name+'.devices.lab',{platform:device.platform(app)});
  const registered=await world.fetch(issuer+'/register',{method:'POST',from:name,json:{client_name:clientName,grant_types:grantTypes,token_endpoint_auth_method:'none',scope}});
  const clientId=registered.status===201?registered.body.client_id:'unregistered';
  const actor=await base.host.spawn('device-client',{cfg:{issuer,clientId,scope,resource}});await base.host.idle();
  return {device,registered,clientId,actor,host:base.host,
    /** The screen after "Connect": the user code and where to enter it. */
    start:()=>base.answer(actor,'start',{}),
    status:()=>base.answer(actor,'status',{}),
    call:()=>base.answer(actor,'call',{}),
    /** Effects of the device's processors: its requests, as the network saw them. */
    requests:()=>world.events.filter(e=>e.kind==='request'&&e.from===base.processors.name)};
}
