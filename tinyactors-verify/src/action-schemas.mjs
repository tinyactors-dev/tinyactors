// Each action has a schema for its command arguments. Each driver event
// additionally has a schema for the payload the person can edit. References
// are registry-only: neither the server nor the browser follows URLs.
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';
import Ajv from 'ajv/dist/2020.js';
import formats from 'ajv-formats';
import { CONDITIONS } from './world.mjs';

const draft = 'https://json-schema.org/draft/2020-12/schema';
const base = 'https://verify.invalid/';
const read = file => JSON.parse(readFileSync(file,'utf8'));
const builtin = name => read(new URL('./schemas/'+name,import.meta.url));
const string = {type:'string',minLength:1};
const actor = {actor:string};
const object = (properties = {},required = Object.keys(properties)) =>
  ({type:'object',properties,required,additionalProperties:false});
const event = object({...actor,event:string,data:{}},['actor','event']);
const time = { type:'integer',minimum:0 };
const commands = {
  'driver.send':event, 'processor.send':event,
  'driver.take':object(actor), 'driver.release':object(actor),
  'processor.take':object(actor), 'processor.release':object(actor),
  'choice.answer':object({id:string,value:{}}),
  'link.condition':object({link:string,condition:{enum:CONDITIONS}}),
  'link.once':{...object({
    link:string,event:{type:'string','x-placeholder':'Any event'},
    outcome:{enum:['refuse','lose','drop','late','duplicate','hold',null],default:'refuse',
      'x-labels':['Refuse request','Lose reply after execution','Drop request','Delay reply','Duplicate request','Hold reply','Clear intervention']},
  },['link','outcome']),examples:[{link:'phone.http',event:'put.draft',outcome:'lose'}]},
  'clock.run':object({speed:{type:'number',exclusiveMinimum:0,default:1}},[]),
  'clock.pause':object(), 'clock.next':object(), 'clock.step':object(),
  'fuzz.next':object(), 'finding.keep':object(), 'finding.open':object({id:string}),
  rewind:object({at:time,before:time},[]),
};
const blank = {type:'object',additionalProperties:true,examples:[{}]};
const noInput = {...object(),examples:[{}]};
const bundled = new Set(['obsidian','obsidian-release','attachments','support-drive','support']);
const own = (object,key) => object && Object.hasOwn(object,key) ? object[key] : undefined;
const cache = new WeakMap();

export function actionSchemas(world) {
  if (cache.has(world)) return cache.get(world);
  const path = world.base && join(world.base,'actions.json');
  const local = path && existsSync(path) ? read(path) : {};
  const defaults = builtin('events.json');
  const demo = bundled.has(world.name) || /[\/](?:test[\/]worlds|ui[\/]examples)[\/]/.test(world.base ?? '');
  const documents = { 'shared.json':builtin('shared.json'), ...local.documents };
  const ajv = new Ajv({allErrors:true,strict:false,ownProperties:true,validateFormats:true});
  formats(ajv);
  for (const [name,schema] of Object.entries(documents)) {
    if (!/^[\w.-]+\.json$/.test(name)) throw new Error('Expected a local JSON Schema document name');
    ajv.addSchema(schema,base+name);
  }
  const checks = new Map(Object.entries(commands).map(([name,s]) => [name,ajv.compile(s)]));
  const events = Object.create(null);
  const validators = new Map();
  function register(chart,name,schema) {
    if (own(events[chart],name)) return;
    const key = base+encodeURIComponent(chart)+':'+encodeURIComponent(name)+'.schema.json';
    const doc = {$schema:draft,title:name,...schema,$id:key};
    if (doc.oneOf) doc.oneOf = doc.oneOf.filter(s => !s['x-worlds'] || s['x-worlds'].includes(world.name));
    (events[chart] ??= Object.create(null))[name] = doc;
    validators.set(doc,ajv.compile(doc));
  }
  for (const part of [...world.drivers,...world.processors]) {
    const chart = part.chart;
    const driver = world.drivers.includes(part);
    const names = world.acceptance[chart]?.transitions.flatMap(t => t.events) ?? [];
    for (const raw of names) {
      const name = raw.replace(/\.$/,'');
      if (/^(done|error)\.|\*/.test(name) || (!driver && !name.startsWith('scenario.'))) continue;
      const custom = own(own(local.events,chart),name);
      const schema = custom ?? (demo ? own(own(defaults,chart),name) : undefined);
      register(chart,name,schema ?? (driver ? blank : noInput));
    }
  }

  function payload(sim,args) {
    const chart = sim.actors.get(String(args.actor))?.chart;
    return own(events[chart],args.event);
  }
  function describe(sim,c) {
    const shape = commands[c.name];
    const properties = {...shape.properties};
    let examples = [c.args];
    if (shape === event) {
      const doc = payload(sim,c.args);
      properties.actor = {const:c.args.actor};
      properties.event = {const:c.args.event};
      properties.data = doc ? {$ref:doc.$id} : blank;
      examples = (doc?.examples ?? doc?.oneOf?.flatMap(v => v.examples ?? []) ?? [{}]).map(data => ({...c.args,data}));
    }
    if (c.name === 'choice.answer') {
      properties.id = {const:c.args.id};
      properties.value = {const:c.args.value};
    }
    const schema = {$schema:draft,title:c.title,...shape,properties};
    if (shape === event && !validators.get(payload(sim,c.args))?.({})) schema.required = [...shape.required,'data'];
    schema.examples = examples;
    return {...c,schema};
  }
  function validate(sim,name,args) {
    const check = checks.get(name);
    if (!check) return;
    if (!check(args)) return check.errors;
    if (commands[name] !== event) return;
    const doc = payload(sim,args);
    if (!doc) return [{instancePath:'/event', message:'Event is not defined for this actor'}];
    const valid = validators.get(doc);
    const data = args.data === undefined ? {} : args.data;
    if (valid(data)) {
      const properties = doc.properties ?? {};
      for (const [field,property] of Object.entries(properties)) {
        const collection = property['x-requireExisting'];
        if (!collection) continue;
        const values = sim.values.get(String(args.actor))?.variables?.[collection];
        if (own(values,data[field]) == null) return [{instancePath:'/'+field, message:'Choose an existing file from this actor’s current snapshot.'}];
      }
      return;
    }
    return valid.errors.slice(0,32);
  }
  // Automatic choices use valid examples or the empty payload. The chart
  // supplies explicit options when a value depends on live domain state.
  function candidates(chart,names) {
    return names.flatMap(event => {
      const doc = own(events[chart],event);
      if (!doc || doc['x-internal']) return [];
      const valid = validators.get(doc);
      const samples = doc.examples ?? doc.oneOf?.flatMap(v => v.examples ?? []) ?? [];
      if (!samples.length && valid({})) return [{value:event}];
      return samples.filter(data => valid(data)).map(data =>
        ({value: data && typeof data === 'object' && !Array.isArray(data) && !Object.keys(data).length ? event : {event,data}}));
    });
  }
  const registry = {catalog:{commands,events,documents},describe,validate,candidates};
  cache.set(world,registry);
  return registry;
}
