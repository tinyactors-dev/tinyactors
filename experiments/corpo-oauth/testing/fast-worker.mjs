import {parentPort,workerData} from 'node:worker_threads';
import {registerHooks} from 'node:module';
import {fileURLToPath} from 'node:url';
import {transformFastSuite} from './fast-transform.mjs';
const context={fingerprint:workerData.fingerprint,compiledImage:new Uint8Array(workerData.image),skippedSchemaValidation:new Set(),captureWrites:true,writes:[],selection:{}};
globalThis[Symbol.for('corpo.fast-tests')]=context;
// Transform only test modules in memory. Canonical broad-verification source
// files and their assertions remain untouched; runtime/profile selections are
// the fast runner's declared scope, not fabricated passes for other engines.
const selected=new Set([...workerData.files,'exercise.mjs'].map(file=>fileURLToPath(new URL('../'+file,import.meta.url))));
registerHooks({load(url,options,nextLoad){const result=nextLoad(url,options);if(url.startsWith('file:')&&selected.has(fileURLToPath(url))){const source=typeof result.source==='string'?result.source:new TextDecoder().decode(result.source);return {...result,source:transformFastSuite(source)};}return result;}});
let sequence=0,logs=[];console.log=(...args)=>logs.push(args.join(' '));
parentPort.on('message',async job=>{
 context.writes=[];context.selection=job.selection??{};context.skippedSchemaValidation.clear();logs=[];const start=performance.now();
 try{await import(new URL('../'+job.file+'?fast-job='+(++sequence),import.meta.url));parentPort.postMessage({id:job.id,status:'passed',elapsedMs:performance.now()-start,writes:context.writes,logs,skipped:[...context.skippedSchemaValidation]});}
 catch(error){parentPort.postMessage({id:job.id,status:'failed',elapsedMs:performance.now()-start,writes:context.writes,logs,skipped:[...context.skippedSchemaValidation],error:error.stack??String(error)});}
});
parentPort.postMessage({ready:true});
