// Final integration check: the diagram reader must never execute OAuth charts.
import assert from 'node:assert/strict';
import http from 'node:http';
import {readFile,stat} from 'node:fs/promises';
import {writeFileSync} from 'node:fs';
import {resolve,extname} from 'node:path';
import {execFileSync} from 'node:child_process';
import {chromium} from '@playwright/test';
const root=resolve('inspector'),network=[];
const server=http.createServer(async(req,res)=>{try{
 if(req.method!=='GET'){res.writeHead(405);return res.end();}
 const path=resolve(root,'.'+new URL(req.url,'http://localhost').pathname);
 if(!path.startsWith(root+'/')||!(await stat(path)).isFile())throw Error('Not found');
 res.setHeader('Content-Type',({'.html':'text/html','.js':'text/javascript','.css':'text/css','.xml':'application/xml','.scxml':'application/xml','.svg':'image/svg+xml'})[extname(path)]||'application/octet-stream');
 res.setHeader('Content-Security-Policy',"default-src 'self'; img-src 'self' data:; object-src 'none'; frame-ancestors 'none'");
 res.end(await readFile(path));
 }catch{res.writeHead(404);res.end('Not found');}});
await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
const origin='http://127.0.0.1:'+server.address().port;
let browser;
try{
 browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM_BIN||'/usr/bin/chromium',args:['--no-sandbox']});
 const page=await browser.newPage();
 await page.route('**/*',route=>{const url=new URL(route.request().url());network.push({url:url.href,method:route.request().method()});return url.origin===origin?route.continue():route.abort();});
 await page.goto(origin+'/index.html#view=chart&chart=token');
 for(const chart of ['token','authorize','register']){
  await page.evaluate(chart=>{location.hash='view=chart&chart='+chart;},chart);
  await page.waitForFunction(chart=>document.querySelector('#resource .resource-toolbar .mono')?.textContent==='charts/'+chart+'.scxml',chart);
  const reader=page.locator('corpo-chart-inspection[data-ready="true"]');await reader.waitFor({timeout:15000});
  const snapshot=await reader.evaluate(element=>{
   const view=element.querySelector('scxml-view'),session=view.session;
   let blocked=false;try{session.start();}catch{blocked=true;}
   return {blocked,status:session.status,autostart:view.autostart,interactive:view.interactive,
    actions:session.model.root.element.querySelectorAll('script,data,datamodel,onentry,onexit,invoke,send,assign,[src]').length};
  });
  assert.deepEqual(snapshot,{blocked:true,status:'idle',autostart:false,interactive:false,actions:0});
  // The first state name a person can click: on a dense chart the layout may draw a transition label over one.
  const names=page.locator('scxml-view [part~="state-name"]');let clicked=false;
  for(let i=0;i<Math.min(await names.count(),12)&&!clicked;i++){try{await names.nth(i).click({timeout:3000});clicked=true}catch{}}
  assert.ok(clicked,'a state name of '+chart+' can be clicked');
  await page.waitForFunction(()=>new URLSearchParams(location.hash.slice(1)).has('state'));
  await page.locator('corpo-chart-inspection[data-ready="true"]').waitFor();
  const collapses=page.locator('scxml-view [part~="collapse"]');let collapsed=await collapses.count()===0;
  for(let i=0;i<Math.min(await collapses.count(),12)&&!collapsed;i++){try{await collapses.nth(i).click({timeout:3000});collapsed=true}catch{}}
  assert.ok(collapsed,'a collapse control of '+chart+' can be clicked');
  assert.equal(await page.locator('scxml-view').evaluate(view=>view.session.status),'idle');
 }
 assert.equal(network.some(r=>r.method!=='GET'||new URL(r.url).origin!==origin),false);
 assert.equal(network.some(r=>/datamodel-(quickjs|trusted)|\.wasm(?:\?|$)/.test(r.url)),false);
 assert.equal(network.some(r=>/^\/(authorize|token|register|userinfo|mcp|login)(?:\/|$)/.test(new URL(r.url).pathname)),false);
 const fingerprint=execFileSync('python3',['fingerprint.py'],{encoding:'utf8'}).trim();
 writeFileSync('evidence/inspector-diagrams.xml','<t:results xmlns:t="urn:corpo:tests" fingerprint="'+fingerprint+'"><t:result scenario="inspector-inert-diagrams" engine="chromium" status="passed" assertions="3"><t:check>Diagram sessions remain idle and execution is blocked</t:check><t:check>Canonical state names remain navigable</t:check><t:check>Only local read-only assets are requested</t:check></t:result></t:results>');
 console.log('Interactive inspector: inert sessions, canonical state navigation, folding, local assets and no OAuth execution passed');
}finally{await browser?.close();server.closeAllConnections();await new Promise(resolve=>server.close(resolve));}
