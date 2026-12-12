import { createServer } from 'node:http'
import { gzipSync } from 'node:zlib'
import { execFile, spawn } from 'node:child_process'
import { createInterface } from 'node:readline'
import { once } from 'node:events'
import { promisify } from 'node:util'
import { readFileSync as read, readdirSync as list } from 'node:fs'
import { resolve, relative, dirname, basename } from 'node:path'
import { marked } from 'marked'
import hljs from 'highlight.js'

const desk=resolve(process.env.VERIFY_DATA || './desk-data','desk.json')
process.chdir(import.meta.dirname)
const root=resolve('../book'), repo='https://github.com/tinyactors-dev/tinyactors/tree/main/'
const html=s=>String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;')
const pageMap=new Map(), routes=new Map(), names=new Map()
const order=['tutorial','guides','concepts','reference','examples/superstack']
const index=read(root+'/README.md','utf8')
const route=file=>file==='README.md'?'/':file==='../README.md'?'/about':file==='examples/superstack/README.md'?'/lab/notes':file==='examples/support/README.md'?'/support-lab/notes':'/'+file.replace(/\.md$/,'')
for(const file of ['README.md','../README.md',...[...order,'examples/support'].flatMap(folder=>list(root+'/'+folder).filter(f=>f!=='web.mjs'&&/\.(md|mjs|scxml)$/.test(f)).map(f=>folder+'/'+f))]){
  const raw=read(resolve(root,file),'utf8')
  names.set(file,file.endsWith('.md')?raw.split('\n')[0].slice(2):basename(file))
  pageMap.set(file,raw)
}
function link(file,href){
  if(href.startsWith('https://ta-verify.exe.xyz/'))return href.slice('https://ta-verify.exe.xyz'.length)
  if(/^(https?:|#)/.test(href))return href
  const [path,anchor]=href.split('#'), abs=resolve(root,dirname(file),path), dest=relative(root,abs)
  return (pageMap.has(dest)?route(dest):repo+relative(resolve('../..'),abs))+(anchor?'#'+anchor:'')
}
function render(file){
  const raw=pageMap.get(file)
  if(!file.endsWith('.md'))return `<a href="${file.startsWith('examples/superstack/')?'/lab/notes':'/support-lab/notes'}">← Lab files</a><h1>${basename(file)}</h1><pre><code>${hljs.highlight(raw,{language:file.endsWith('.mjs')?'js':'xml'}).value}</code></pre>`
  const r=new marked.Renderer()
  r.link=function({tokens,href}){return `<a href="${html(link(file,href))}">${this.parser.parseInline(tokens)}</a>`}
  r.heading=function({tokens,depth,text}){return `<h${depth} id="${text.toLowerCase().replace(/[^a-z0-9 ]/g,'').replace(/ +/g,'-')}">${this.parser.parseInline(tokens)}</h${depth}>`}
  r.code=function({text,lang}){
    if(lang==='mermaid')return '<pre class="mermaid">'+html(text)+'</pre>'
    return `<pre><code>${lang&&hljs.getLanguage(lang)?hljs.highlight(text,{language:lang}).value:html(text)}</code></pre>`
  }
  const table=r.table
  r.table=function(token){return '<div class="table">'+table.call(this,token)+'</div>'}
  return marked.parse(raw,{renderer:r})
}
const logo=`<a class="brand" href="/"><svg width="32" height="32" viewBox="0 0 32 32" fill="none" stroke="currentColor" stroke-width="2.3"><rect x="2" y="2" width="28" height="28" rx="8"/><path d="M9 10h6v11h8M15 16l7-6"/><circle cx="9" cy="10" r="2"/><circle cx="23" cy="21" r="2"/><circle cx="23" cy="9" r="2"/></svg>TinyActors <b>Verify</b></a>`
function page(file,body){
  const live=file==='live', lab=file==='lab'||file==='postpone', support=file==='support-lab'||file.startsWith('examples/support/')||file==='reference/support.md'||live, home=file==='README.md', title=live?'Live support desk':file==='postpone'?'Postponing a post':lab?'Superstack lab':file==='support-lab'?'Support lab':names.get(file)
  const groups=order.map((folder,i)=>{
    const pages=[...pageMap.keys()].filter(f=>f.startsWith(folder+'/')&&f!=='reference/support.md').sort((a,b)=>i===0?a.localeCompare(b):index.indexOf(a)-index.indexOf(b))
    return `<details ${file.startsWith(folder+'/')||home&&i===0||lab&&i===4?'open':''}><summary>${['Tutorial','Guides','Concepts','Reference','Lab files'][i]}</summary>${pages.map(f=>`<a href="${route(f)}" ${f===file?'aria-current="page"':''}>${html(names.get(f))}</a>`).join('')}</details>`
  }).join('')
  const chapter=file.startsWith('tutorial/')?Number(basename(file).slice(0,2)):0
  const related=({1:'size=3',4:'size=3',5:'size=3',6:'policy=stop',7:'policy=expire',8:'policy=stable',10:'policy=rotate',11:'policy=expire&amp;recover=11'})[chapter]
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>${html(title)} · TinyActors Verify</title><link rel="stylesheet" href="/style.css"><link rel="icon" href="data:,"><script defer src="/client.js"></script></head>
  <body class="${live?'watch':''}"><header><div><button id="menu" aria-label="Contents" aria-controls="nav" aria-expanded="false">☰</button>${logo}<a class="top" href="/">Book</a>${support?'<a class="action" href="/live">Live desk</a><a class="labLink" href="/support-lab">Support lab</a>':'<a class="action" href="/lab">Superstack lab</a>'}</div></header>
  <div class="layout"><aside id="nav"><a class="toc" href="/">Table of contents</a>${groups}<a class="toc" href="/about">About this edition</a></aside>
  <main><div class="eyebrow">${lab?'Interactive · Private installation':home?'The book &nbsp; / &nbsp; Superstack edition':chapter?'Tutorial &nbsp; / &nbsp; Chapter '+chapter+' of 15':support?'Support desk':file.includes('examples/')?'Superstack lab':file.startsWith('..')?'Project':file.split('/')[0]}</div>
  ${home?'<div class="edition"><a href="/lab?size=3">Compare two inboxes</a> or start with the story below.</div>':(file.startsWith('reference/')||file.startsWith('guides/'))&&!support?'<div class="edition">The Verify API and commands describe the planned toolkit. You can <a href="/lab">try the Superstack model</a> in your browser.</div>':''}
  ${related?'<a class="related" href="/lab?'+related+'">Try this experiment →</a>':''}
  ${chapter>=13?'<a class="related" href="/postpone'+(chapter===15?'?case=running-old':'')+'">Run the postponement check →</a>':''}
  ${body}
  <footer>${support?'Support desk':'Superstack edition'} &nbsp; · &nbsp; <a href="/about">Implementation status</a> &nbsp; · &nbsp; <a href="${repo}tinyactors-verify">Source</a></footer></main></div></body></html>`
}
for(const file of pageMap.keys())routes.set(route(file),page(file,render(file)))
routes.set('/lab',page('lab',read('mail.html','utf8')))
routes.set('/postpone',page('postpone',read('postpone.html','utf8')))
routes.set('/support-lab',page('support-lab',read('lab.html','utf8')))
routes.set('/live',page('live',read('live.html','utf8')))
for(const name of ['editor','visitor','audit']){
  const file=name+'.scxml'
  names.set(file,file)
  pageMap.set(file,read(file,'utf8'))
  routes.set('/'+file,page(file,render(file)))
}
const assets=new Map([['/style.css','style.css'],['/client.js','client.js'],['/live.js','live.js'],['/mail.js','mail.js'],['/model.js','../book/examples/superstack/mail.mjs'],['/mermaid.js','node_modules/mermaid/dist/mermaid.min.js']].map(([url,path])=>[url,read(path)]))
assets.set('/postpone.js',read('postpone.js'))
let running=0
const run=promisify(execFile)
createServer(async(req,res)=>{
 const url=new URL(req.url,'http://localhost')
 const path=url.pathname==='/lab'&&url.searchParams.has('case')?'/support-lab':url.pathname
 res.setHeader('X-Content-Type-Options','nosniff')
 res.setHeader('Content-Security-Policy',"default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; frame-ancestors 'none'; base-uri 'none'; form-action 'self'")
 res.setHeader('Cache-Control','private, no-cache')
 const send=(status,data,type='text/plain')=>{res.writeHead(status,{'Content-Type':type+'; charset=utf-8'});res.end(data)}
 if(req.method==='POST'&&path.startsWith('/run/')){
   const id=path.slice(5)
   if(['running','running-old','postpone','accounts','stale'].includes(id)){
     if(req.headers['x-verify-lab']!=='1')return send(400,'Invalid experiment')
     if(running>=2)return send(429,'Two experiments are running. Try again shortly.')
     running++
     try{
       if(id==='running'||id==='running-old'){
         const file=id==='running'?process.env.SUPERSTACK_CONFIG:process.env.SUPERSTACK_OLD_CONFIG
         if(!file)return send(503,'No running test installation configured.')
         // Let the client finish cleanup even if the browser disconnects.
         const child=spawn(process.execPath,['../book/examples/superstack/verify.mjs','--config',file,'--events'],{
           env:{PATH:'/usr/bin:/bin',NODE_NO_WARNINGS:'1'},stdio:['ignore','pipe','ignore'],timeout:30000
         })
         res.writeHead(200,{'Content-Type':'application/x-ndjson','Cache-Control':'no-store','X-Accel-Buffering':'no'})
         await Promise.all([
           once(child,'close'),
           (async()=>{
             for await(const line of createInterface({input:child.stdout})){
               if(!res.destroyed)res.write(line+'\n')
             }
           })()
         ])
         res.end()
         return
       }
       const script=id==='postpone'?'embargo.mjs':'verify.mjs'
       const args=['../book/examples/superstack/'+script]
       if(id==='stale')args.push('--stale')
       // No user-supplied endpoint, configuration file, flags or credentials.
       const result=await run(process.execPath,args,{timeout:30000,env:{PATH:'/usr/bin:/bin',NODE_NO_WARNINGS:'1'}})
         .catch(error=>{
           if([1,3].includes(error.code) && error.stdout)return error
           throw error
         })
       send(200,JSON.stringify(JSON.parse(result.stdout)),'application/json')
     }catch{if(res.headersSent)res.end();else send(500,'Could not finish the test.')}
     finally{running--}
     return
   }
   const args=id==='matrix'?['--matrix']:/^[0-7]$/.test(id)?[id]:/^(accept|rename)-(link|describe)-(live|restart|rebuild)-(pass|unavailable)$/.test(id)?['variant',id.replaceAll('-',' ')]:null
   if(!args||req.headers['x-verify-lab']!=='1')return send(400,'Invalid experiment')
   if(running>=2)return send(429,'Two experiments are running. Try again shortly.')
   running++
   try{
     const {stdout}=await run(process.execPath,['../book/examples/support/lab.mjs','--web',...args],{timeout:60000,env:{PATH:'/usr/bin:/bin',NODE_NO_WARNINGS:'1'}})
     const rows=stdout.trim().split('\n').map(line=>JSON.parse(line))
     if(rows.length!==(id==='matrix'?24:1))throw Error('Incomplete experiment')
     send(200,JSON.stringify(rows),'application/json')
   }catch(e){console.error(e.message);send(500,'Experiment did not complete. Try again.')}
   finally{running--}
   return
 }
 if(!['GET','HEAD'].includes(req.method))return send(405,'Unsupported method')
 if(path==='/desk.json'){
   res.setHeader('Cache-Control','no-store')
   try{
     const state=JSON.parse(read(desk,'utf8'))
     delete state.commits
     state.age=Date.now()-state.updated
     if(req.headers['x-desk-update']===String(state.updated)){
       return send(200,JSON.stringify({age:state.age,updated:state.updated}),'application/json')
     }
     if(req.headers['accept-encoding']?.includes('gzip')){
       res.setHeader('Content-Encoding','gzip')
       return send(200,gzipSync(JSON.stringify(state)),'application/json')
     }
     return send(200,JSON.stringify(state),'application/json')
   }catch{return send(503,'Waiting for desk worker')}
 }
 if(assets.has(path))return send(200,assets.get(path),path.endsWith('.js')?'text/javascript':'text/css')
 if(routes.has(path))return send(200,routes.get(path),'text/html')
 send(404,'Page not found')
}).listen(Number(process.env.PORT||8000),process.env.BIND_ADDRESS||'127.0.0.1')
