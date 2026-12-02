// The lab's engine in a module Worker: every party's tinyactors host
// (@tinyactors/wasm), the simulated network and clock, and the scenario
// stepper (lab/engine.mjs) run here, off the page's main thread. The page
// posts commands and receives events, both messages of contracts/lab-page.xsd.
// The charts come compiled (lab-image.txt, the image in base64, made by
// site/stage-lab.mjs);
// without that file the engine compiles them, which takes most of a minute.
import * as tinyactors from '../vendor/tinyactors-wasm/index.mjs';
import {LAB_SOURCES} from '../sources.mjs';
import {LabEngine} from './engine.mjs';

// Commands that come while the image loads wait for the engine.
const early=[];let engine=null;
addEventListener('message',event=>engine?engine.command(event.data):early.push(event.data));
const fromBase64=text=>{const bytes=atob(text.trim());const image=new Uint8Array(bytes.length);for(let i=0;i<bytes.length;i++)image[i]=bytes.charCodeAt(i);return image};
const image=await fetch(new URL('../lab-image.txt',import.meta.url)).then(response=>response.ok?response.text():undefined).then(text=>text&&fromBase64(text)).catch(()=>undefined);
engine=new LabEngine({tinyactors,sources:LAB_SOURCES,image,post:message=>postMessage(message)});
engine.queue=engine.ready().catch(error=>engine.emit('failure',{message:'The engine could not start: '+String(error?.message||error)}));
for(const command of early.splice(0))engine.command(command);
