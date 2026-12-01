// Run behind an HTTPS terminator; never exposes fixture authentication.
import {startServer} from '../provider.mjs';
const required=name=>{const value=process.env[name];if(!value)throw Error(name+' is required');return value;};
if(process.env.NODE_ENV!=='production')throw Error('Set NODE_ENV=production');
if(process.env.AUTHORIZATION_PROFILE&&process.env.AUTHORIZATION_PROFILE!=='oauth21')throw Error('Use production-authentication.mjs with a trusted freshness-capable broker for Dynamic OIDC');
required('GOOGLE_CLIENT_ID');required('GOOGLE_CLIENT_SECRET');
const app=await startServer({
  port:Number(process.env.PORT||8787),origin:required('PUBLIC_ORIGIN'),
  liveGoogle:true,actorRuntime:'tinyactors',
  authorizationProfile:'oauth21',
  database:required('DATABASE'),keyDirectory:required('KEY_DIRECTORY'),
});
console.log('OAuth provider ready for trusted HTTPS proxy: '+app.origin);
let closing=false;
async function close(){if(closing)return;closing=true;await app.close();}
for(const signal of ['SIGINT','SIGTERM'])process.once(signal,()=>{void close().then(()=>{process.exitCode=0;},error=>{console.error(error.message);process.exitCode=1;});});
export {app};
