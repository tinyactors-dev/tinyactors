import {Adapters as NodeAdapters} from './adapters.mjs';
// Public composition points. Protocol decisions remain in canonical charts.
export {EmbeddedHost,CLIHost,charts} from './hosts.mjs';
export {XStateHost} from './xstate-runtime.mjs';
export {Adapters,config as providerConfig} from './adapters.mjs';
export {authorizationProfile} from './profile-config.mjs';
export {startServer} from './server.mjs';

// Safe Node-service defaults; custom processors must obey the same contracts.
export function createNodeProcessors(options={}){
  if(!options.database||options.database===':memory:'||!options.keyDirectory)throw Error('Durable database and key directory are required');
  if(options.liveGoogle===false)throw Error('Production processors cannot enable fixture Google authentication');
  return new NodeAdapters({...options,liveGoogle:true,record:false,now:options.now||(()=>Math.floor(Date.now()/1000))});
}
