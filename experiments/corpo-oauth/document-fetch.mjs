import { strictJSON } from './transport.mjs';
import ipaddr from 'ipaddr.js';
import { lookup } from 'node:dns/promises';
import { request } from 'node:https';
import { checkServerIdentity } from 'node:tls';
// RFC 9101 8 with RFC 6125: the server is identified by a DNS-ID of its
// certificate (a dNSName of its subjectAltName, a wildcard allowed); a certificate
// without one is refused, and the subject's Common Name, an SRV-ID or a URI-ID is
// never compared.
export function dnsIdentity(hostname,cert) {
  const names=String(cert?.subjectaltname||'').split(/,\s*/).filter(entry=>entry.startsWith('DNS:'));
  if(!names.length)return Object.assign(Error('The certificate of '+hostname+' has no DNS-ID'),{code:'ERR_TLS_CERT_ALTNAME_INVALID'});
  return checkServerIdentity(hostname,{...cert,subject:{},subjectaltname:names.join(', ')});
}
const cache=new Map();
export function publicAddress(address) {
  try{return ipaddr.parse(address).range()==='unicast'}catch{return false}
}

// Drops a cached document, as forget-document requests (a document the charts
// refused must not be served again from the cache).
export function forgetDocument(value,{representation='json',validationKey=''}={}) {
  const url=new URL(value);url.hash='';cache.delete(representation+':'+url.href+(validationKey?':'+validationKey:''));
}
export async function fetchDocument(value,{resolve=lookup,dial=request,timeoutMs=5000,representation='json',forceRefresh=false,maxBytes=65536,validationKey='',validate=null,signal}={}) {
  let cacheKey,pending,known,transient=false,receivedResponse=false,terminal=false,deadline,controller,onExternalAbort,onAbort;
  try{
    if(signal?.aborted || !Number.isFinite(timeoutMs) || timeoutMs<=0 || timeoutMs>60000 || !Number.isSafeInteger(maxBytes) || maxBytes<1 || maxBytes>65536 || !['json','request-object','json-array','image'].includes(representation))return {status:400,body:{}};
    const url=new URL(value);if(url.protocol!=='https:' || url.username || url.password)return {status:400,body:{}};
    const fragment=url.hash;url.hash='';cacheKey=representation+':'+url.href+(validationKey?':'+validationKey:'');
    const entry=cache.get(cacheKey);known=entry?.result?entry:entry?.lastGood;
    if(!forceRefresh&&entry?.result&&known&&known.fragment===fragment&&known.result&&known.expires>Date.now())return structuredClone(known.result);
    if(cache.size>=1000&&!cache.has(cacheKey))cache.delete(cache.keys().next().value);
    pending={fragment,expires:0,result:null,lastGood:known};cache.set(cacheKey,pending);
    // One deadline covers DNS, connection, TLS and the complete body. Parent
    // cancellation is distinct from elapsed wall-clock validity decisions.
    controller=new AbortController();
    const aborted=new Promise((_,reject)=>{onAbort=()=>reject(controller.signal.reason||Error('Document cancelled'));controller.signal.addEventListener('abort',onAbort,{once:true});});
    onExternalAbort=()=>controller.abort(signal.reason||Error('Document cancelled'));signal?.addEventListener('abort',onExternalAbort,{once:true});if(signal?.aborted)onExternalAbort();
    deadline=setTimeout(()=>controller.abort(Error('Document deadline')),timeoutMs);
    if(controller.signal.aborted)throw controller.signal.reason;
    const addresses=await Promise.race([resolve(url.hostname,{all:true,verbatim:true}),aborted]);
    if(!addresses.length||addresses.some(a=>!publicAddress(a.address)))return {status:400,body:{}};
    if(controller.signal.aborted)throw controller.signal.reason;
    const selected=addresses[0];
    const exchange=new Promise((done,reject)=>{
      const req=dial(url,{method:'GET',minVersion:'TLSv1.2',rejectUnauthorized:true,checkServerIdentity:dnsIdentity,signal:controller.signal,headers:{Accept:representation==='json'||representation==='json-array'?'application/json':representation==='image'?'image/png, image/jpeg, image/gif, image/webp':'application/oauth-authz-req+jwt, application/jwt'},lookup:(_host,options,callback)=>options.all?callback(null,[selected]):callback(null,selected.address,selected.family)},res=>{
        const chunks=[];let length=0;
        res.on('data',b=>{length+=b.length;if(length>maxBytes){terminal=true;res.destroy();reject(Error('Document too large'));}else chunks.push(b)});
        res.on('error',reject);res.on('end',()=>{try{done({status:res.statusCode,headers:res.headers,body:representation==='image'?Buffer.concat(chunks):new TextDecoder('utf8',{fatal:true}).decode(Buffer.concat(chunks))})}catch(error){terminal=true;reject(error)}});
      });
      const stop=()=>req.destroy(controller.signal.reason||Error('Document cancelled'));controller.signal.addEventListener('abort',stop,{once:true});if(controller.signal.aborted)stop();
      req.once('close',()=>controller.signal.removeEventListener('abort',stop));req.on('error',reject);req.end();
    });
    const response=await Promise.race([exchange,aborted]);receivedResponse=true;
    if(response.status!==200){transient=response.status===429||response.status>=500;return {status:400,body:{}};}
    if(!(representation==='json'||representation==='json-array'?/^application\/json(?:\s*;|$)/i:representation==='image'?/^image\/(?:png|jpeg|gif|webp)(?:\s*;|$)/i:/^(?:application\/(?:oauth-authz-req\+jwt|jwt)|text\/plain)(?:\s*;|$)/i).test(response.headers['content-type']||''))return {status:400,body:{}};
    // An image (a client's logo) crosses as its media type and base64 bytes; a
    // JSON array (a sector identifier document) is checked to be one.
    const body=representation==='json'||representation==='json-array'?strictJSON(response.body):representation==='image'?{type:response.headers['content-type'].split(';')[0].trim().toLowerCase(),data:response.body.toString('base64')}:response.body;
    if(representation==='json'&&(!body||typeof body!=='object'||Array.isArray(body))||representation==='json-array'&&!Array.isArray(body))return {status:400,body:{}};
    const result={status:200,body};
    if(controller.signal.aborted)return {status:400,body:{}};
    // Invalid metadata remains visible to the chart so an explicit identifier
    // mismatch can trigger family invalidation, but it never enters the cache.
    if(typeof validate==='function'&&!validate(body))return structuredClone(result);
    const control=response.headers['cache-control']||'',ages=[...control.matchAll(/(?:^|,)\s*(?:s-maxage|max-age)\s*=\s*"?(\d+)"?\s*(?=,|$)/gi)].map(m=>Number(m[1])),declaresAge=/(?:^|,)\s*(?:s-maxage|max-age)\s*=/i.test(control);
    const now=Date.now(),date=Date.parse(response.headers.date||''),wireAge=Number(response.headers.age||0),age=Math.max(Number.isFinite(wireAge)&&wireAge>=0?wireAge:Infinity,Number.isFinite(date)?Math.max(0,(now-date)/1000):0);
    const freshness=Math.max(0,Math.min(ages.length?Math.min(...ages):validationKey?60:0,3600)-age);
    if(!/(?:^|,)\s*(?:no-store|no-cache|private)\b/i.test(control)&&response.headers.vary!=='*'&&(!declaresAge||ages.length)&&freshness>0&&cache.get(cacheKey)===pending){pending.expires=now+freshness*1000;pending.result=result;}
    return structuredClone(result);
  }catch{transient=!terminal&&!receivedResponse;return {status:400,body:{}};}
  finally{
    clearTimeout(deadline);if(onExternalAbort)signal?.removeEventListener('abort',onExternalAbort);if(controller&&onAbort)controller.signal.removeEventListener('abort',onAbort);
    if(pending&&cache.get(cacheKey)===pending&&!pending.result){if(transient&&known?.result&&known.fragment===pending.fragment)cache.set(cacheKey,known);else cache.delete(cacheKey);}
  }
}
