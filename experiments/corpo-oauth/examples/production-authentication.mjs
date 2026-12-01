// Compose with your existing trusted authentication broker; this is not a fixture.
import {startServer} from '../provider.mjs';

export async function startWithAuthenticationBroker({origin,database,keyDirectory,broker,
  authenticationIssuer=origin,port=8787,introspectionClientIds=[]}){
  if(process.env.NODE_ENV!=='production')throw Error('Set NODE_ENV=production');
  if(!broker||typeof broker.begin!=='function'||typeof broker.finish!=='function')throw Error('Supply a trusted broker with begin and finish');
  const issuer=new URL(origin);
  if(issuer.protocol!=='https:'||issuer.origin!==origin)throw Error('Supply an exact public HTTPS origin');
  if(!database||database===':memory:'||!keyDirectory)throw Error('Supply durable database and key directory');
  return startServer({origin,database,keyDirectory,port,authorizationProfile:'oidc-dynamic',
    authenticationIssuer,introspectionClientIds,
    authenticationProcessorImpl:{
      async start(request,{signal}){
        // Persist the opaque state with the request's browser/flow binding,
        // callbackUri, prompt and freshness requirements. Return promptly:
        // {state:request.state,redirect_uri:'https://your-broker/...'}.
        // begin must implement prompt=none without displaying an interaction UI.
        return broker.begin(request,{signal});
      },
      async complete({state,callback},{signal}){
        // Atomically consume the matching transaction and authenticate the
        // broker response. Browser callback fields are not identity evidence.
        // Return {ok:true,issuer,subject,auth_time,reauthenticated} only from
        // trusted authentication evidence, or {ok:false,error:'...'}.
        return broker.finish({state,callback},{signal});
      },
    },
  });
}
