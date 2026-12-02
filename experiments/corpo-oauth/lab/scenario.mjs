// Lab scenarios: XML documents (lab/scenarios/*.xml, schemas/lab-scenario.xsd)
// naming a cast and the steps of a story. The same runner replays them in the
// lab's page and in Node's tests (lab-scenarios-test.mjs), where each <expect>
// is an assertion: a scenario in the lab is one the tests have proven.
//
//   <scenario xmlns="urn:corpo:lab" title="...">
//     <description>...</description>
//     <person name="alice" label="Alice and her browser" about="..." trusts="..."/>
//     <client origin="https://notes.example" issuer="https://auth.notes.example" name="Notes"
//       label="Notes, a web app (an OAuth client)" about="..." trusts="..." charts="oauth-client"/>
//     <provider origin="https://auth.notes.example" profile="oauth21" upstream="https://accounts.google.example"
//       name="..." label="..." about="..." trusts="..." charts="authorize token ..."/>
//     <agent origin="https://agent.example" name="Agent" cimd="false" server="https://auth.notes.example"/>
//     <steps>
//       <open person="alice" url="https://notes.example/login" say="..." spec="RFC 7636, section 4.3" href="..."/>
//       <press person="alice" button="Allow"/>
//       <advance seconds="301"/>
//       <expect person="alice" status="200" origin="https://notes.example" text="signedIn"/>
//     </steps>
//   </scenario>
//
// The cast's label, about, trusts and charts are what the lab page shows of
// each party before anything runs (the lab tests check that every chart a
// party spawns is listed); a step's spec and href name the specification
// section it shows. Every provider of a scenario serves its own sign-in page
// (origin/sign-in), so the wire shows only the parties of the cast.
import {mcpAgent} from './agents.mjs';

/** A small XML reader for these documents: elements, attributes and text. */
export function parseXML(xml) {
  const root={name:'#document',attributes:{},children:[],text:''},stack=[root];
  const decode=s=>s.replace(/&(#x[0-9a-f]+|#\d+|amp|lt|gt|quot|apos);/gi,(_,e)=>e[0]==='#'?String.fromCodePoint(e[1].toLowerCase()==='x'?parseInt(e.slice(2),16):parseInt(e.slice(1),10)):({amp:'&',lt:'<',gt:'>',quot:'"',apos:"'"})[e]);
  for(const match of xml.matchAll(/<!--[\s\S]*?-->|<\?[\s\S]*?\?>|<([^>]+)>|([^<]+)/g)){
    if(match[2]!==undefined){stack.at(-1).text+=decode(match[2]);continue}
    if(!match[1])continue;const token=match[1].trim();
    if(token[0]==='/'){const name=token.slice(1).trim();if(stack.pop().name!==name)throw Error('Unbalanced element '+name);continue}
    const name=/^[^\s/]+/.exec(token)[0].replace(/^[^:]+:/,'');
    const attributes=Object.fromEntries([...token.slice(name.length).matchAll(/([^\s=]+)\s*=\s*(?:"([^"]*)"|'([^']*)')/g)].filter(m=>!m[1].startsWith('xmlns')).map(m=>[m[1],decode(m[2]??m[3])]));
    const node={name,attributes,children:[],text:''};stack.at(-1).children.push(node);if(!token.endsWith('/'))stack.push(node);
  }
  if(stack.length!==1)throw Error('Unclosed element '+stack.at(-1).name);
  return root.children[0];
}

/** {title, description, cast:[...], steps:[...]} from a scenario's XML. */
export function readScenario(xml) {
  const root=parseXML(xml);if(root.name!=='scenario')throw Error('Not a lab scenario');
  const cast=root.children.filter(n=>['provider','client','agent','person'].includes(n.name)).map(n=>({kind:n.name,...n.attributes}));
  const steps=(root.children.find(n=>n.name==='steps')?.children||[]).map(n=>({kind:n.name,...n.attributes}));
  return {title:root.attributes.title,description:(root.children.find(n=>n.name==='description')?.text||'').trim().replace(/\s+/g,' '),cast,steps};
}

/** The relationships between the cast, as arrows {from, to, label}: a person
    uses each application, an application is a client of its authorization
    server, a provider signs its users in with its upstream. A party is named
    by its origin, a person by name. */
export function relationships(scenario) {
  const links=[];
  for(const member of scenario.cast){
    if(member.kind==='person')for(const app of scenario.cast.filter(m=>m.kind==='client'||m.kind==='agent'))links.push({from:member.name,to:app.origin,label:'uses'});
    if(member.kind==='client')links.push({from:member.origin,to:member.issuer,label:'is an OAuth client of'});
    if(member.kind==='agent'&&member.server)links.push({from:member.origin,to:member.server,label:'is an MCP client of'});
    if(member.kind==='provider'&&member.upstream)links.push({from:member.origin,to:member.upstream,label:'signs users in with'});
  }
  return links;
}

/** Builds the cast in a world: providers first, each after its upstream,
    then the applications and the people (the document lists the cast in the
    order a reader meets it). */
export async function setUp(world,scenario) {
  const built=new Set(),providers=scenario.cast.filter(m=>m.kind==='provider');
  while(built.size<providers.length){
    const next=providers.find(m=>!built.has(m)&&(!m.upstream||[...built].some(b=>b.origin===m.upstream)||!providers.some(p=>p.origin===m.upstream)));
    if(!next)throw Error('The providers\' upstreams form a cycle');
    await world.provider(next.origin,{profile:next.profile||'oauth21',upstream:next.upstream||null,ownSignIn:true});built.add(next);
  }
  for(const member of scenario.cast){
    if(member.kind==='client')await world.client(member.origin,{issuer:member.issuer,name:member.name||member.origin,confidential:member.confidential==='true',scope:member.scope||'mcp:read'});
    else if(member.kind==='agent')world.agents=(world.agents||new Map()).set(member.origin,await mcpAgent(world,member.origin,{kind:'web',name:member.name||member.origin,cimd:member.cimd==='true'}));
    else if(member.kind==='person')world.browser(member.name);
  }
}

/** Runs one step; an <expect> that does not hold throws with what was seen. */
export async function runStep(world,step) {
  const browser=step.person&&world.browsers.get(step.person);
  if(step.person&&!browser)throw Error('No person '+step.person);
  if(step.say)world.trace({kind:'say',text:step.say,person:step.person});
  if(step.kind==='open')return browser.open(step.url);
  if(step.kind==='press')return browser.submit(step.button);
  if(step.kind==='advance')return world.advance(Number(step.seconds));
  if(step.kind==='expect'){
    const page=browser.page,problems=[];
    if(step.status&&String(page?.status)!==step.status)problems.push('status '+page?.status+', expected '+step.status);
    if(step.origin&&new URL(page?.url||'about:blank').origin!==step.origin)problems.push('at '+page?.url+', expected '+step.origin);
    if(step.text&&!(typeof page?.body==='string'?page.body:JSON.stringify(page?.body)).includes(step.text))problems.push('no "'+step.text+'" on the page');
    world.trace({kind:'expect',person:step.person,ok:!problems.length,problems});
    if(problems.length)throw Error(step.person+': '+problems.join('; '));
    return page;
  }
  throw Error('Unknown step '+step.kind);
}
