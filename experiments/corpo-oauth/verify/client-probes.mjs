// The client verifier's probes and network (verify/contracts/processors.xml):
//
//   Listeners            the listener probe (verify/probes.mjs), re-exported.
//   testPKI              the certificates (a test CA and its refusals).
//   networkFetch         how a client binding reaches the listeners: real
//                        HTTPS, the host names routed to the listeners.
//
// Nothing here judges: the charts do. Nothing here imports the provider.
import https from 'node:https';
import http from 'node:http';
import {execFileSync} from 'node:child_process';
import {mkdtempSync,readFileSync,writeFileSync,rmSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';
import {randomBytes} from 'node:crypto';

/** A test PKI made with openssl: a CA the clients under test trust, a
    certificate from it for the verifier's host name, one for another host,
    and a self-signed one for the verifier's host that no client should trust. */
export function testPKI(host='verifier.test') {
  const dir=mkdtempSync(join(tmpdir(),'verify-client-pki-'));
  const run=args=>execFileSync('openssl',args,{stdio:'ignore'});
  const file=name=>join(dir,name);
  run(['req','-x509','-newkey','rsa:2048','-nodes','-keyout',file('ca.key'),'-out',file('ca.pem'),'-days','2','-subj','/CN=Verifier Test CA','-addext','basicConstraints=critical,CA:TRUE','-addext','keyUsage=critical,keyCertSign,cRLSign']);
  const leaf=(name,san,signed)=>{
    run(['req','-newkey','rsa:2048','-nodes','-keyout',file(name+'.key'),'-out',file(name+'.csr'),'-subj','/CN='+san.split(',')[0].replace(/^DNS:/,'')]);
    writeFileSync(file(name+'.ext'),'subjectAltName='+san+'\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n');
    if(signed)run(['x509','-req','-in',file(name+'.csr'),'-CA',file('ca.pem'),'-CAkey',file('ca.key'),'-CAcreateserial','-out',file(name+'.pem'),'-days','2','-extfile',file(name+'.ext')]);
    else run(['x509','-req','-in',file(name+'.csr'),'-signkey',file(name+'.key'),'-out',file(name+'.pem'),'-days','2','-extfile',file(name+'.ext')]);
    return{key:readFileSync(file(name+'.key')),cert:readFileSync(file(name+'.pem'))};
  };
  const pki={host,ca:readFileSync(file('ca.pem')),
    // It also serves the client's own sites, where the verifier reads what a
    // client publishes (a Client ID Metadata Document): *.client.lab.
    trusted:leaf('trusted','DNS:'+host+',DNS:*.'+host+',DNS:*.client.lab,IP:127.0.0.1',true),
    'wrong-host':leaf('wrong','DNS:other.test',true),
    untrusted:leaf('untrusted','DNS:'+host+',DNS:*.'+host+',IP:127.0.0.1',false)};
  rmSync(dir,{recursive:true,force:true});
  return pki;
}

export {Listeners} from './probes.mjs';

/** One request over the real network to a listener, as a client's TLS stack
    makes it: the host name a listener answers for is routed to its address
    (the clients' DNS), and the certificate chain and host name are checked
    against the test CA, unless verify is false (a broken client). A refused
    handshake throws an Error whose tls says why. */
export function networkFetch(listeners,{ca,verify=true}) {
  return (url,{method='GET',headers={},body=''}={})=>new Promise((resolve,reject)=>{
    const target=new URL(url);const route=listeners.route(target.hostname,target.port);
    if(!route)return reject(Object.assign(Error('No route to '+target.host),{network:'unreachable'}));
    const options={host:route.address,port:route.port,method,path:target.pathname+target.search,headers:{...headers,host:target.host}};
    const transport=target.protocol==='http:'?http:https;
    if(target.protocol==='https:')Object.assign(options,{servername:target.hostname,ca,rejectUnauthorized:verify,minVersion:'TLSv1.2',agent:false});
    else options.agent=false;
    const request=transport.request(options,response=>{
      const chunks=[];response.on('data',c=>chunks.push(c));
      response.on('end',()=>resolve({status:response.statusCode,headers:Object.fromEntries(Object.entries(response.headers).map(([k,v])=>[k,Array.isArray(v)?v.join(', '):v])),body:Buffer.concat(chunks).toString('utf8')}));
    });
    request.on('error',error=>{const tls=/CERT|SELF_SIGNED|UNABLE_TO|ALTNAME|ERR_TLS|SSL/i.test(String(error.code)+error.message);reject(Object.assign(Error((tls?'TLS: ':'')+(error.code||error.message)),tls?{tls:String(error.code||error.message)}:{network:String(error.code||error.message)}))});
    request.setTimeout(15000,()=>request.destroy(Object.assign(Error('timeout'),{code:'ETIMEDOUT'})));
    request.end(body||undefined);
  });
}
