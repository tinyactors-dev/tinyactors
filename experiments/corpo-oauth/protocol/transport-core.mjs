// The HTTP boundary's parsers, free of Node: the server and the lab share them.
import{endpoints}from'./parameters.generated.mjs';
export function parameters(entries,endpoint=null) {
  const out=Object.create(null),seen=new Set(),known=endpoint?endpoints[endpoint]:null;
  for(const [key,value]of entries){
    if(known&&!Object.hasOwn(known,key))continue;
    const repeated=known?.[key]?.repeat===true;
    if(seen.has(key)&&!repeated)throw Error('Duplicate parameter');seen.add(key);if(value==='')continue;
    if(repeated&&out[key]!==undefined)out[key]=Array.isArray(out[key])?[...out[key],value]:[out[key],value];else out[key]=value;
  }
  if(Array.isArray(out.resource)){const values=[...new Set(out.resource)];out.resource=values.length===1?values[0]:values}
  return out;
}
export function bearerToken(header) {
  const match=typeof header==='string' && /^Bearer +(.+)$/i.exec(header);
  return match?match[1]:'';
}
export function credentials(header,body) {
  if(header===undefined)return {authMethod:body.client_secret===undefined?null:'client_secret_post'};
  if(body.client_secret!==undefined)throw Error('Multiple client authentication mechanisms');
  const scheme=/^([!#$%&'*+.^_`|~0-9A-Za-z-]+)(?: +(.+))?$/.exec(header);
  if(!scheme)throw Error('Malformed Authorization header');
  if(scheme[1].toLowerCase()!=='basic'){
    const token="[!#$%&'*+.^_`|~0-9A-Za-z-]+";
    const quoted='"(?:[\\t\\x20\\x21\\x23-\\x5b\\x5d-\\x7e\\x80-\\xff]|\\\\[\\t\\x20-\\x7e\\x80-\\xff])*"';
    const parameter=token+'[ \\t]*=[ \\t]*(?:'+token+'|'+quoted+')';
    if(scheme[2]!==undefined && !/^[A-Za-z0-9\-._~+/]+=*$/.test(scheme[2]) && !new RegExp('^'+parameter+'(?:[ \\t]*,[ \\t]*'+parameter+')*$').test(scheme[2]))throw Error('Malformed Authorization credentials');
    // Only the validated scheme name crosses the I/O boundary; unsupported credentials are discarded.
    return {authMethod:'unsupported',authScheme:scheme[1]};
  }
  if(scheme[2]===undefined || !/^[A-Za-z0-9+/]+={0,2}$/.test(scheme[2]))throw Error('Invalid Basic authentication');
  const decoded=new TextDecoder('utf8',{fatal:true}).decode(Uint8Array.from(atob(scheme[2]),c=>c.charCodeAt(0)));
  const split=decoded.indexOf(':');if(split<0)throw Error('Invalid Basic authentication');
  const decode=s=>decodeURIComponent(s.replaceAll('+',' '));const client_id=decode(decoded.slice(0,split));
  if(body.client_id!==undefined && body.client_id!==client_id)throw Error('Conflicting client identifiers');
  return {authMethod:'client_secret_basic',client_id,client_secret:decode(decoded.slice(split+1))};
}
// General JSON parser with duplicate member rejection. OAuth metadata must not
// silently acquire a different meaning between validators and consumers.
export function strictJSON(text) {
  let n=0;
  const ws=()=>{while(/[ \r\n\t]/.test(text[n] || '\0'))n++};
  function string(){const start=n++;while(n<text.length){if(text[n]==='\\'){n+=2;continue}if(text[n++]==='"')return JSON.parse(text.slice(start,n))}throw Error('Invalid JSON string')}
  function value(depth=0){
    if(depth>64)throw Error('JSON nesting too deep');ws();const c=text[n];
    if(c==='"')return string();
    if(c==='{') {n++;ws();const out=Object.create(null);if(text[n]==='}'){n++;return out}for(;;){ws();if(text[n]!=='"')throw Error('Invalid JSON key');const key=string();if(Object.hasOwn(out,key))throw Error('Duplicate JSON member');ws();if(text[n++]!==':')throw Error('Invalid JSON object');out[key]=value(depth+1);ws();const end=text[n++];if(end==='}')return out;if(end!==',')throw Error('Invalid JSON object')}}
    if(c==='['){n++;ws();const out=[];if(text[n]===']'){n++;return out}for(;;){out.push(value(depth+1));ws();const end=text[n++];if(end===']')return out;if(end!==',')throw Error('Invalid JSON array')}}
    const m=/^(?:true|false|null|-?(?:0|[1-9]\d*)(?:\.\d+)?(?:[eE][+-]?\d+)?)/.exec(text.slice(n));if(!m)throw Error('Invalid JSON value');n+=m[0].length;const result=JSON.parse(m[0]);if(typeof result==='number' && !Number.isFinite(result))throw Error('Invalid JSON number');return result;
  }
  const result=value();ws();if(n!==text.length)throw Error('Trailing JSON input');return result;
}

export function formParameters(text,endpoint=null) {decodeURIComponent(text.replaceAll('+',' '));return parameters(new URLSearchParams(text),endpoint);}
