// The lab's engine in a module Worker: every party's tinyactors host
// (@tinyactors/wasm), the simulated network and clock, and the scenario
// stepper (lab/engine.mjs) run here, off the page's main thread. The page
// posts commands and receives events, both messages of contracts/lab-page.xsd.
import * as tinyactors from '../vendor/tinyactors-wasm/index.mjs';
import {LAB_SOURCES} from '../sources.mjs';
import {LabEngine} from './engine.mjs';

const engine=new LabEngine({tinyactors,sources:LAB_SOURCES,post:message=>postMessage(message)});
engine.queue=engine.ready().catch(error=>engine.emit('failure',{message:'The engine could not start: '+String(error?.message||error)}));
addEventListener('message',event=>engine.command(event.data));
