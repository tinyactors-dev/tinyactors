import http from 'node:http';
import {readFile,stat} from 'node:fs/promises';
import {watch} from 'node:fs';
import {resolve,extname,dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawn} from 'node:child_process';
import {randomBytes} from 'node:crypto';
import {startServer} from './server.mjs';
const root=dirname(fileURLToPath(import.meta.url)), dir=resolve(root,'inspector');
const key=randomBytes(32).toString('base64url');
const provider=await startServer({port:Number(process.env.PORT||8787),origin:process.env.PUBLIC_ORIGIN,liveGoogle:process.env.LIVE_GOOGLE==='1',database:process.env.DATABASE||'corpo.sqlite',keyDirectory:'.keys',actorRuntime:process.env.ACTOR_RUNTIME||'tinyactors',inspectorKey:key});
const peers=new Set();let busy=false,dirty=false,timer;
function rebuild(){if(busy){dirty=true;return}busy=true;const p=spawn('python3',['build-progress.py'],{cwd:root,stdio:['ignore','inherit','inherit']});p.on('exit',code=>{busy=false;if(!code)for(const res of peers)res.write('data: registry\n\n');if(dirty){dirty=false;rebuild()}})}
const watchers=['claims','scenarios','charts','evidence','protocol'].map(name=>watch(resolve(root,name),()=>{clearTimeout(timer);timer=setTimeout(rebuild,150)}));
const port=Number(process.env.INSPECTOR_PORT||8790);
const server=http.createServer(async(req,res)=>{try{
 if(!['127.0.0.1:'+port,'localhost:'+port].includes(req.headers.host))throw Error('Invalid host');
 if(!['GET','HEAD'].includes(req.method)){res.writeHead(405);return res.end()}
 if(req.headers.origin && !['http://127.0.0.1:'+port,'http://localhost:'+port].includes(req.headers.origin)){res.writeHead(403);return res.end()}
 const url=new URL(req.url,'http://127.0.0.1:'+port);
 res.setHeader('Cache-Control','no-store');res.setHeader('X-Content-Type-Options','nosniff');res.setHeader('Content-Security-Policy',"default-src 'self'; img-src 'self' data:; object-src 'none'; frame-ancestors 'none'");
 if(url.pathname==='/events'){res.writeHead(200,{'Content-Type':'text/event-stream'});res.write('data: connected\n\n');peers.add(res);req.on('close',()=>peers.delete(res));return}
 if(url.pathname==='/runtime.xml'){const r=await fetch('http://127.0.0.1:'+provider.server.address().port+'/inspect/runtime.xml',{headers:{Authorization:'Bearer '+key}});res.writeHead(r.status,{'Content-Type':'application/xml'});return res.end(await r.text())}
 const path=resolve(dir,'.'+decodeURIComponent(url.pathname==='/'?'/index.html':url.pathname));if(!path.startsWith(dir+'/'))throw Error('Invalid path');
 const data=await readFile(path);res.writeHead(200,{'Content-Type':({'.html':'text/html','.js':'text/javascript','.css':'text/css','.xml':'application/xml','.scxml':'application/xml','.svg':'image/svg+xml'})[extname(path)]||'application/octet-stream'});res.end(req.method==='HEAD'?undefined:data);
 }catch{res.writeHead(404);res.end('Not found')}});
await new Promise(r=>server.listen(port,'127.0.0.1',r));rebuild();console.log('Provider '+provider.origin+'; live inspector http://127.0.0.1:'+port);
async function close(){watchers.forEach(w=>w.close());clearTimeout(timer);for(const res of peers)res.end();await new Promise(r=>server.close(r));await provider.close()}
process.once('SIGINT',async()=>{await close();process.exit(0)});process.once('SIGTERM',async()=>{await close();process.exit(0)});
