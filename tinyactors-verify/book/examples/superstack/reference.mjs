// Standalone, loopback-only Superstack reference service for the book.
// Accounts and their captured deliveries live outside the reader and source tree.
import { createServer } from 'node:http'
import { DatabaseSync } from 'node:sqlite'
import { randomBytes, randomUUID, createHash } from 'node:crypto'
import { mkdtempSync, readFileSync, writeFileSync, statSync } from 'node:fs'
import { join } from 'node:path'
import { tmpdir } from 'node:os'

process.umask(0o077)
const instance=randomBytes(4).toString('hex')
const started=Date.now()
const stale=process.argv.includes('--stale')
const dir=process.env.SUPERSTACK_TEST_DIR||mkdtempSync(join(tmpdir(),'superstack-'))
if(statSync(dir).mode & 0o077)throw Error('Use a private directory')
const path=join(dir,'accounts.json')
const db=new DatabaseSync(join(dir,'superstack.sqlite'))
const hash=token=>createHash('sha256').update(token).digest('hex')
db.exec(`
  PRAGMA foreign_keys=ON;
  CREATE TABLE IF NOT EXISTS account (name TEXT PRIMARY KEY, role TEXT, digest TEXT UNIQUE);
  CREATE TABLE IF NOT EXISTS publication (id TEXT PRIMARY KEY, owner TEXT REFERENCES account);
  CREATE TABLE IF NOT EXISTS member (pub TEXT REFERENCES publication ON DELETE CASCADE,
    name TEXT REFERENCES account, PRIMARY KEY(pub,name));
  CREATE TABLE IF NOT EXISTS post (id TEXT PRIMARY KEY, pub TEXT UNIQUE REFERENCES publication ON DELETE CASCADE,
    title TEXT, due INTEGER, version INTEGER, released INTEGER);
  CREATE TABLE IF NOT EXISTS job (post TEXT REFERENCES post ON DELETE CASCADE,
    due INTEGER, version INTEGER, PRIMARY KEY(post,version));
  CREATE TABLE IF NOT EXISTS delivery (id TEXT PRIMARY KEY, post TEXT REFERENCES post ON DELETE CASCADE,
    name TEXT, channel TEXT, at INTEGER, title TEXT);
`)
const sql=query=>db.prepare(query)
const accounts={}
if(!sql('SELECT name FROM account LIMIT 1').get()){
  for(const name of ['Alice','Charlie','Dana','Eli']){
    const token=randomBytes(32).toString('hex')
    sql('INSERT INTO account VALUES (?,?,?)').run(name,name==='Alice'?'author':'subscriber',hash(token))
    accounts[name]=token
  }
}else Object.assign(accounts,JSON.parse(readFileSync(path)).accounts)
function atomic(fn){
  db.exec('BEGIN IMMEDIATE')
  try{
    const result=fn()
    db.exec('COMMIT')
    return result
  }catch(error){db.exec('ROLLBACK');throw error}
}
function publishDue(){
  const now=Date.now()
  const jobs=sql('SELECT * FROM job WHERE due<=? ORDER BY due').all(now)
  for(const job of jobs)atomic(()=>{
    const post=sql('SELECT * FROM post WHERE id=?').get(job.post)
    sql('DELETE FROM job WHERE post=? AND version=?').run(job.post,job.version)
    if(!post || post.released)return
    const obsolete=post.version!==job.version
    if(obsolete && !stale)return
    // Failure control: an obsolete email worker trusts its own saved schedule.
    // The normal path checks the schedule and publishes in the same transaction.
    const outputs=obsolete?['email']:['email','web','rss','push','preview']
    if(!obsolete)sql('UPDATE post SET released=1 WHERE id=?').run(post.id)
    for(const {name} of sql('SELECT name FROM member WHERE pub=?').all(post.pub)){
      for(const channel of outputs){
        sql('INSERT INTO delivery VALUES (?,?,?,?,?,?)').run(randomUUID(),post.id,name,channel,now,post.title)
      }
    }
  })
}
const timer=setInterval(publishDue,25)
const server=createServer(async(req,res)=>{
  const send=(status,data={})=>{
    res.writeHead(status,{'Content-Type':'application/json','Cache-Control':'no-store'})
    res.end(JSON.stringify(data))
  }
  try{
    const token=req.headers.authorization?.match(/^Bearer (.+)$/)?.[1]
    const user=token&&sql('SELECT name,role FROM account WHERE digest=?').get(hash(token))
    if(!user)return send(401)
    let raw=''
    for await(const chunk of req){raw+=chunk;if(raw.length>2048)return send(413)}
    const body=JSON.parse(raw||'{}')
    const method=req.method
    const author=user.role==='author'
    if(req.url==='/me' && method==='GET')return send(200,{...user,tenant:'book-test',delivery:'capture',instance,started,now:Date.now()})
    if(req.url==='/publications' && method==='POST'){
      if(!author)return send(403)
      const id=randomUUID()
      sql('INSERT INTO publication VALUES (?,?)').run(id,user.name)
      return send(201,{id})
    }
    const route=req.url.match(/^\/publications\/([a-f0-9-]+)(?:\/(membership|schedule|postpone|observations))?$/)
    if(!route)return send(404)
    const [,pub,action]=route
    const publication=sql('SELECT owner FROM publication WHERE id=?').get(pub)
    if(!publication)return send(404)
    if(!author && action==='membership' && method==='PUT' && typeof body.active==='boolean'){
      sql(body.active?'INSERT OR IGNORE INTO member VALUES (?,?)':'DELETE FROM member WHERE pub=? AND name=?').run(pub,user.name)
      return send(200,{active:body.active,at:Date.now()})
    }
    if(!author && action==='observations' && method==='GET'){
      const entries=sql(`SELECT d.* FROM delivery d JOIN post p ON p.id=d.post
        WHERE p.pub=? AND d.name=? ORDER BY d.at,d.rowid`).all(pub,user.name)
      return send(200,{reader:user.name,entries,through:Date.now(),complete:true})
    }
    if(!author || publication.owner!==user.name)return send(403)
    if(!action && method==='DELETE'){
      sql('DELETE FROM publication WHERE id=?').run(pub)
      return send(200,{removed:true})
    }
    if(method!=='POST'||!Number.isSafeInteger(body.due)||body.due<=Date.now())return send(400)
    if(action==='schedule' && typeof body.title==='string'){
      const post=randomUUID()
      atomic(()=>{
        sql('INSERT INTO post VALUES (?,?,?,?,1,0)').run(post,pub,body.title,body.due)
        sql('INSERT INTO job VALUES (?,?,1)').run(post,body.due)
      })
      return send(201,{post,due:body.due})
    }
    if(action==='postpone'){
      const confirmed=atomic(()=>{
        const prior=sql('SELECT * FROM post WHERE id=? AND pub=?').get(body.post,pub)
        if(!prior || prior.released || prior.due<=Date.now() || body.due<=prior.due)return false
        sql('UPDATE post SET due=?,version=version+1 WHERE id=?').run(body.due,prior.id)
        sql('INSERT INTO job VALUES (?,?,?)').run(prior.id,body.due,prior.version+1)
        return true
      })
      return send(200,confirmed?{decision:'confirmed',due:body.due}:{decision:'refused'})
    }
    return send(400)
  }catch{send(400)}
})
server.listen(0,'127.0.0.1',()=>{
  const url='http://127.0.0.1:'+server.address().port
  writeFileSync(path,JSON.stringify({url,tenant:'book-test',accounts}),{mode:0o600})
  if(process.send)process.send({ready:true})
  else console.log('Test accounts ready. In a second terminal run\nnode verify.mjs --config '+path)
})
function stop(){
  clearInterval(timer)
  server.close(()=>{db.close();process.exit(0)})
  server.closeAllConnections()
}
process.on('SIGTERM',stop)
process.on('SIGINT',stop)
if(process.send)process.on('disconnect',stop)
