// The diagram is a reader, never an OAuth interpreter. All assets are local.
import './vendor/scxmljs/dist/view.js';
import {compile} from './vendor/scxmljs/dist/model.js';
import {SCXMLSession} from './vendor/scxmljs/dist/session.js';
import {VirtualClock} from './vendor/scxmljs/dist/clock.js';

const SC='http://www.w3.org/2005/07/scxml';
const STRUCTURE=new Set(['scxml','state','parallel','final','history','initial','transition']);
const ATTRIBUTES=new Set(['id','name','version','datamodel','initial','binding','type','event','target','cond']);
const disabled=()=>{throw Error('Chart execution is disabled in the standards inspector');};

// Preserve state/transition topology and guard labels. Exclude every script,
// data initializer, action, external source and invocation before compilation.
export function inspectionProjection(source){
  const projected=document.implementation.createDocument(SC,'scxml');
  function copy(node,parent){
    if(node.namespaceURI!==SC||!STRUCTURE.has(node.localName))return;
    const out=projected.createElementNS(SC,node.localName);
    for(const attribute of node.attributes)if(ATTRIBUTES.has(attribute.name))out.setAttribute(attribute.name,attribute.value);
    for(const child of node.children)copy(child,out);
    parent.append(out);
  }
  const root=projected.documentElement;
  for(const attribute of source.documentElement.attributes)if(ATTRIBUTES.has(attribute.name))root.setAttribute(attribute.name,attribute.value);
  root.setAttribute('version','1.0');
  for(const child of source.documentElement.children)copy(child,root);
  return root;
}

class InspectionSession extends SCXMLSession{
  constructor(model){
    super(model,{clock:new VirtualClock(),ioprocessors:[],invokers:{},datamodel:()=>({
      evaluate:disabled,condition:disabled,script:disabled,declareExpr:disabled,
      declareValue:disabled,assignExpr:disabled,assignValue:disabled,
      isValidLocation:()=>false,foreach:disabled,setEvent:disabled,
      snapshot:()=>({}),dispose(){},
    })});
  }
  start(){disabled();}
  send(){disabled();}
}

class CorpoChartInspection extends HTMLElement{
  generation=0;
  connectedCallback(){void this.load();}
  disconnectedCallback(){this.generation++;this.inspectionSession?.dispose();this.inspectionSession=null;}
  async load(){
    const generation=++this.generation;
    try{
      const model=await compile(inspectionProjection(this.sourceDocument),{loader:async()=>{throw Error('External chart loading is disabled');}});
      if(!this.isConnected||generation!==this.generation)return;
      const session=new InspectionSession(model);
      this.inspectionSession=session;
      const view=document.createElement('scxml-view');
      view.setAttribute('autostart','false');view.setAttribute('interactive','false');
      view.setAttribute('event-forms','off');view.setAttribute('announce','off');
      // Linting the inert projection is not linting the canonical executable.
      view.setAttribute('warnings','off');
      view.setAttribute('direction','down');view.setAttribute('max-states','150');
      view.setAttribute('fit','');view.setAttribute('aria-label','Interactive chart structure; execution disabled');
      view.addEventListener('scxml-send',event=>event.preventDefault(),{capture:true});
      view.descriptions=state=>state.id===this.selectedId?'Selected canonical state. Read its guards, actions, I/O contracts and source claims below.':'Select the state name to inspect its canonical source. Diagram execution is disabled.';
      view.session=session;
      const stateIds=new Set(Array.from(this.sourceDocument.getElementsByTagNameNS(SC,'*')).map(node=>node.getAttribute('id')).filter(Boolean));
      view.addEventListener('click',event=>{
        const path=event.composedPath();
        if(!path.some(node=>node instanceof Element&&node.getAttribute('part')?.split(/\s+/).includes('state-name')))return;
        const box=path.find(node=>node instanceof Element&&node.hasAttribute('data-state'));
        const id=box?.getAttribute('data-state');
        if(id&&stateIds.has(id))this.dispatchEvent(new CustomEvent('inspect-state',{detail:{id},bubbles:true}));
      });
      this.replaceChildren(view);this.dataset.ready='true';
      this.dispatchEvent(new CustomEvent('diagram-ready',{bubbles:true}));
    }catch(error){
      if(generation!==this.generation)return;
      this.dataset.ready='false';
      this.replaceChildren(document.createTextNode('Interactive diagram unavailable. Use the SVG and canonical state reader.'));
      this.dispatchEvent(new CustomEvent('diagram-error',{detail:{message:String(error.message||error)},bubbles:true}));
    }
  }
}
if(!customElements.get('corpo-chart-inspection'))customElements.define('corpo-chart-inspection',CorpoChartInspection);

export function createChartInspection(doc,{selectedId,onSelect}={}){
  const element=document.createElement('corpo-chart-inspection');
  element.sourceDocument=doc;element.selectedId=selectedId;
  element.addEventListener('inspect-state',event=>onSelect?.(event.detail.id));
  return element;
}
