// An attested client instance with a DPoP key in the lab
// (draft-ietf-oauth-attestation-based-client-auth-12, RFC 9449): an agent on a
// device whose platform holds the Client Instance Key and a Client Attester, a
// lab site of its own, that vouches for the key of each device it knows. The
// instance-client chart runs on the device's host; it registers at the issuer
// for attest_jwt_client_auth (or its DPoP combined mode) with DPoP-bound access
// tokens.
import {clientHost} from './agents.mjs';
import {importKeyPair,signJWT} from './crypto.mjs';
import {unsafeFixtureKeys} from '../testing/unsafe-fixture-keys.mjs';

/** A Client Attester at origin, signing with fixture key keyName: POST {client_id,
    audience} from a device it knows answers {attestation}, a Client Attestation of
    the device's current instance key. Its iat is rounded down to the hour and its
    exp a day later, so attestations issued in the same hour share no telling
    values (draft 12.5). devices maps a party's name to its processors. */
export async function clientAttester(world,origin,{keyName='self-issued',kid='attester-1'}={}) {
  const key=await importKeyPair(unsafeFixtureKeys[keyName]),devices=new Map(),issued=[];
  world.site(origin,async request=>{
    const device=devices.get(request.from),body=request.body?JSON.parse(request.body):{};
    // A device may hold a key for each server it talks to (draft 12.5): the attestation is of that key.
    let audience='';try{audience=new URL(body.audience).origin}catch{}
    const instanceKey=device?.instanceKeys?.get(audience)||device?.instanceKey;
    if(request.method!=='POST'||!instanceKey||typeof body.client_id!=='string')return{status:400,headers:{'Content-Type':'application/json'},body:JSON.stringify({error:'unknown_device'})};
    const iat=Math.floor(world.now()/3600)*3600;
    const attestation=await signJWT(key.privateKey,{alg:'RS256',typ:'oauth-client-attestation+jwt',kid},{iss:origin,sub:body.client_id,iat,exp:iat+86400,cnf:{jwk:instanceKey.jwk}});
    issued.push({device:request.from,audience:body.audience,attestation});
    return{status:200,headers:{'Content-Type':'application/json','Cache-Control':'no-store'},body:JSON.stringify({attestation})};
  });
  return{origin,jwks:{keys:[{...key.jwk,kid,use:'sig'}]},trust:{iss:origin,jwks:{keys:[{...key.jwk,kid,use:'sig'}]}},devices,issued};
}

/** A client instance at name, attested by attester, that wants a DPoP-bound access
    token of issuer's resource. combined: register for attest_jwt_client_auth_dpop
    (the DPoP proof is the attestation's proof of possession). */
export async function instanceClient(world,name,{issuer,attester,resource=issuer+'/mcp',combined=false,keyName='google',grant='client_credentials'}={}) {
  const origin='https://'+name+'.devices.lab';
  const base=await clientHost(world,origin);
  base.processors.instanceKey=await importKeyPair(unsafeFixtureKeys[keyName]);base.processors.instanceKeys=new Map();
  attester.devices.set(origin,base.processors);
  // The instance's client at one server: registered there, an instance-client actor for it.
  const at=async(issuer,{resource=issuer+'/mcp',combined=false,keyName=null,grant='client_credentials'}={})=>{
    if(keyName)base.processors.instanceKeys.set(new URL(issuer).origin,await importKeyPair(unsafeFixtureKeys[keyName]));
    const grantTypes=grant==='device'?['urn:ietf:params:oauth:grant-type:device_code','refresh_token']:['client_credentials'];
    const registered=await world.fetch(issuer+'/register',{method:'POST',from:origin,json:{client_name:'Ledger agent '+name,grant_types:grantTypes,token_endpoint_auth_method:combined?'attest_jwt_client_auth_dpop':'attest_jwt_client_auth',dpop_bound_access_tokens:true,scope:'mcp:read'}});
    const clientId=registered.status===201?registered.body.client_id:'unregistered';
    const actor=await base.host.spawn('instance-client',{cfg:{issuer,clientId,resource,attester:attester.origin+'/attestations',combined,grant}});await base.host.idle();
    return{issuer,registered,clientId,actor,
      connect:()=>base.answer(actor,'connect',{}),
      poll:()=>base.answer(actor,'poll',{}),
      refresh:()=>base.answer(actor,'refresh',{}),
      call:()=>base.answer(actor,'call',{}),
      status:()=>base.answer(actor,'status',{})};
  };
  const first=await at(issuer,{resource,combined,grant});
  return{...first,origin,host:base.host,processors:base.processors,at,
    /** The platform replaces the instance key (draft 12.3), for one server or the default. */
    rotate:async(keyName,server=null)=>{const key=await importKeyPair(unsafeFixtureKeys[keyName]);if(server)base.processors.instanceKeys.set(new URL(server).origin,key);else base.processors.instanceKey=key},
    requests:()=>world.events.filter(e=>e.kind==='request'&&e.from===origin)};
}
