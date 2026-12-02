// The staged lab (build/site-lab, staged by node site/stage-lab.mjs) in Chromium:
// every scenario runs to its end with the engine in its Worker, the page
// logs no console error, no task on the main thread takes longer than 50 ms
// while a scenario runs, and <scxml-view> shows a party's active states after
// a named step, and the page is ready to step within ten seconds. With LAB_SCREENSHOTS=dir it also saves the page in light,
// dark and at phone width.
import assert from 'node:assert/strict';
import {createServer} from 'node:http';
import {execFileSync} from 'node:child_process';
import {existsSync,mkdirSync,readFileSync,statSync} from 'node:fs';
import {extname,join,resolve} from 'node:path';
import {chromium} from '@playwright/test';

// The build the site and the artifact publish, staged afresh unless LAB_STAGED=1 says it is.
if(process.env.LAB_STAGED!=='1')execFileSync(process.execPath,['site/stage-lab.mjs'],{stdio:'inherit'});
const root=resolve('build/site-lab');
if(!existsSync(join(root,'lab.html')))throw Error('build/site-lab is missing: run node site/stage-lab.mjs');
const types={'.html':'text/html; charset=utf-8','.js':'text/javascript','.mjs':'text/javascript','.css':'text/css','.wasm':'application/wasm','.woff2':'font/woff2','.svg':'image/svg+xml','.txt':'text/plain'};
// The page as the site serves it: wrapped in a document, with the lab's policy.
const csp="default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; font-src 'self'; connect-src 'self'; object-src 'none'; base-uri 'self'; script-src 'self' 'unsafe-eval' 'wasm-unsafe-eval'; worker-src 'self' blob:";
const server=createServer((req,res)=>{
  const path=decodeURIComponent(new URL(req.url,'http://lab').pathname);
  if(path==='/'||path==='/lab.html'){res.writeHead(200,{'content-type':types['.html'],'content-security-policy':csp});return res.end('<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">'+readFileSync(join(root,'lab.html'),'utf8')+'</html>')}
  if(path==="/favicon.ico"){res.writeHead(204);return res.end()}
  const file=resolve(root,'.'+path);
  if(!file.startsWith(root)||!existsSync(file)||!statSync(file).isFile()){res.writeHead(404);return res.end()}
  res.writeHead(200,{'content-type':types[extname(file)]||'application/octet-stream','content-security-policy':csp});res.end(readFileSync(file));
});
await new Promise(done=>server.listen(0,'127.0.0.1',done));
const base='http://127.0.0.1:'+server.address().port+'/';
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM_BIN||'/opt/pw-browsers/chromium',args:['--no-sandbox']});
const shots=process.env.LAB_SCREENSHOTS;if(shots)mkdirSync(shots,{recursive:true});
const results=[];

async function open({width=1440,height=1000,scheme='light'}={}) {
  const context=await browser.newContext({viewport:{width,height},colorScheme:scheme,reducedMotion:'no-preference'});
  const page=await context.newPage();
  const errors=[];
  page.on('console',message=>{if(message.type()==='error')errors.push(message.text())});
  page.on('pageerror',error=>errors.push(String(error)));
  await page.addInitScript(()=>{
    // Every long task of the main thread, from the first load on.
    window.longTasks=[];window.measuring=false;
    new PerformanceObserver(list=>{for(const entry of list.getEntries())window.longTasks.push({duration:entry.duration,start:entry.startTime,during:window.measuring})}).observe({type:'longtask',buffered:true});
  });
  const started=Date.now();
  await page.goto(base);
  await page.waitForFunction(()=>window.labState?.scenarios?.length>0&&document.body.dataset.state==='idle',null,{timeout:600000});
  return {context,page,errors,startup:Date.now()-started};
}
const select=async(page,file)=>{
  await page.selectOption('#scenario',file);
  await page.waitForFunction(f=>window.labState.scenario?.file===f&&document.body.dataset.state==='idle',file,{timeout:600000});
};
const runToEnd=async page=>{
  await page.evaluate(()=>{window.measuring=true});
  await page.click('#run');
  await page.waitForFunction(()=>['done'].includes(document.body.dataset.state)||/did not hold/.test(document.getElementById('now-step').textContent),null,{timeout:900000});
  await page.evaluate(()=>{window.measuring=false});
};

try{
  const {context,page,errors,startup}=await open();
  assert.equal(await page.evaluate(()=>window.labEngine),'worker','the engine runs in a Worker');
  // The charts arrive compiled (lab-image.txt): compiling them in the page took most of a minute.
  console.log('lab in Chromium: ready to step '+startup+' ms after the page was opened');
  assert.ok(startup<10000,'the lab took '+startup+' ms to be ready');
  const files=await page.evaluate(()=>window.labState.scenarios.map(s=>s.file));
  assert.ok(files.includes('upstream-login.xml')&&files.length>=3,files.join());
  for(const file of files){
    await select(page,file);
    // The cast is on the page before anything runs.
    const cards=await page.$$eval('#cast .card h3',nodes=>nodes.map(n=>n.textContent));
    assert.ok(cards.length>=3,file+': the cast is shown: '+cards.join(' | '));
    await page.evaluate(()=>{window.longTasks=[]});
    await runToEnd(page);
    const status=await page.evaluate(()=>({step:document.getElementById('now-step').textContent,progress:document.getElementById('progress').textContent,messages:window.labState.messages,tasks:window.longTasks.filter(t=>t.during).map(t=>Math.round(t.duration))}));
    assert.doesNotMatch(status.step,/did not hold/,file+': '+status.step);
    const longest=Math.max(0,...status.tasks);
    results.push({file,steps:status.progress,messages:status.messages,longTasks:status.tasks.length,longest});
    console.log(file+': '+status.progress+', '+status.messages+' messages on the wire, long tasks while running: '+(status.tasks.length?status.tasks.join(', ')+' ms':'none'));
    assert.ok(longest<=50,file+': a main-thread task took '+longest+' ms while the scenario ran');
    if(file==='upstream-login.xml'){
      // After the last step, Notes' oauth-client actor has signed Alice out; the view
      // shows the chart the story followed, its active state boxes marked.
      await page.click('#parties button[data-party="https://notes.example"]');
      await page.waitForFunction(()=>document.getElementById('chart-name').textContent.includes('oauth-client.scxml'),null,{timeout:30000});
      const shown=await page.evaluate(()=>{const view=document.querySelector('#views scxml-view.on');const active=[...view.shadowRoot.querySelectorAll('[part~=active]')].map(n=>n.getAttribute('aria-label')||n.textContent.trim());return{active,states:document.getElementById('chart-state').textContent,ids:view.session?.activeStateIds?.()}});
      console.log('upstream-login: Notes\' oauth-client in '+shown.states+'; the view marks '+shown.active.length+' active boxes ('+shown.ids.join(', ')+')');
      assert.ok(shown.active.length>0,'the view marks active states');
      for(const id of shown.states.replace(/ · ended$/,'').split(', '))assert.ok(shown.ids.includes(id),'the view\'s session holds '+id);
      if(shots)await page.screenshot({path:join(shots,'lab-light.png'),fullPage:true});
    }
  }
  assert.deepEqual(errors,[],'no console error');
  await context.close();

  // A named step: after step 3 of the main scenario (Alice signs in at Google),
  // Google's authorize actor waits for her consent, and the view shows it.
  {
    const {context,page,errors}=await open({scheme:'dark'});
    await select(page,'upstream-login.xml');
    await page.uncheck('#follow');
    for(let i=0;i<3;i++){await page.click('#step');await page.waitForFunction(n=>window.labState.progress.next===n&&!window.labState.progress.busy,i+1,{timeout:300000})}
    await page.click('#parties button[data-party="https://accounts.google.example"]');
    await page.waitForFunction(()=>(window.labState.configurations.get('https://accounts.google.example')||[]).some(a=>a.chart==='authorize'),null,{timeout:60000});
    await page.click('#actors button:has(.actor-chart:text-is("authorize"))');
    await page.waitForFunction(()=>document.getElementById('chart-name').textContent.includes('authorize.scxml'),null,{timeout:30000});
    const shown=await page.evaluate(()=>({states:document.getElementById('chart-state').textContent,ids:document.querySelector('#views scxml-view.on').session.activeStateIds(),boxes:[...document.querySelector('#views scxml-view.on').shadowRoot.querySelectorAll('[part~=active]')].length}));
    console.log('upstream-login, after step 3: Google\'s authorize actor in '+shown.states+'; '+shown.boxes+' active boxes drawn');
    assert.match(shown.states,/consent/i,'Google asks for consent after step 3: '+shown.states);
    assert.ok(shown.boxes>0);
    if(shots)await page.screenshot({path:join(shots,'lab-dark.png'),fullPage:true});
    assert.deepEqual(errors,[],'no console error');
    await context.close();
  }
  if(shots){
    const {context,page,errors}=await open({width:390,height:844});
    await select(page,'upstream-login.xml');
    for(let i=0;i<5;i++){await page.click('#step');await page.waitForFunction(n=>window.labState.progress.next===n&&!window.labState.progress.busy,i+1,{timeout:300000})}
    await page.screenshot({path:join(shots,'lab-phone.png'),fullPage:true});
    const overflow=await page.evaluate(()=>document.documentElement.scrollWidth-document.documentElement.clientWidth);
    assert.ok(overflow<=0,'no sideways scroll at phone width: '+overflow);
    assert.deepEqual(errors,[],'no console error');
    await context.close();
  }
  console.log('lab in Chromium: '+results.length+' scenarios to their end, the longest main-thread task while running '+Math.max(...results.map(r=>r.longest))+' ms');
}finally{await browser.close();server.close()}
