import{startServer}from'./server.mjs';
const modernOrigin=process.env.PUBLIC_ORIGIN,oidcOrigin=process.env.OIDC_PUBLIC_ORIGIN;
if(process.env.NODE_ENV==='production'&&(!modernOrigin||!oidcOrigin||modernOrigin===oidcOrigin))throw Error('Two distinct HTTPS issuer origins are required');
const accountDatabase=process.env.ACCOUNT_DATABASE||'corpo-accounts.sqlite',actorRuntime=process.env.ACTOR_RUNTIME||'tinyactors',liveGoogle=process.env.LIVE_GOOGLE==='1';
const specs=[{authorizationProfile:'oauth21',port:Number(process.env.PORT||8787),origin:modernOrigin,database:'corpo-oauth21.sqlite',keyDirectory:'.keys/oauth21'},{authorizationProfile:'oidc-dynamic',port:Number(process.env.OIDC_PORT||8788),origin:oidcOrigin,database:'corpo-oidc.sqlite',keyDirectory:'.keys/oidc'}];
const apps=[];try{for(const spec of specs)apps.push(await startServer({...spec,accountDatabase,actorRuntime,liveGoogle}));}catch(e){await Promise.all(apps.map(app=>app.close()));throw e}
for(let i=0;i<apps.length;i++)console.log(specs[i].authorizationProfile+' issuer: '+apps[i].origin+'; shared corpo account store');
async function close(){await Promise.all(apps.map(app=>app.close()));process.exit(0)}process.once('SIGINT',close);process.once('SIGTERM',close);
