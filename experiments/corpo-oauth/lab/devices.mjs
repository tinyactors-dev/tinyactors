// The platforms clients run on, simulated for the lab: a device's operating
// system with its system browser, the apps installed on it, the URI schemes and
// https links they claim, and their loopback ports. A native app's chart asks
// its platform (urn:corpo:platform) to open a request in an external user agent
// and to listen on a loopback port; the device hands a redirect back to the app
// that registered its scheme, claimed its link or listens on its port, the way
// an operating system does. Nothing here touches a real network or process.
import {Browser} from './world.mjs';

const LOOPBACK=['127.0.0.1','[::1]'];

export class Device {
  /** options: {ipv4, ipv6, inAppTabs, appLinks, localhost: the address the name localhost resolves to} */
  constructor(world,name,{ipv4=true,ipv6=true,inAppTabs=false,appLinks=true,localhost='127.0.0.1',lanAddress='192.168.1.20'}={}) {
    this.world=world;this.name=name;this.options={ipv4,ipv6,inAppTabs,appLinks,localhost,lanAddress};
    this.browser=new Browser(world,name,new Map(),this);world.browsers.set(name,this.browser);
    this.schemes=new Map();this.links=[];this.listeners=new Map();this.servers=new Map();this.nextPort=49152;
    this.opened=[];this.navigations=[];this.active=this.browser;
  }
  /** Installs an app ({id, deliver(url) -> page}). Its schemes are registered as
      asked; an https link is claimed only once the operating system has verified,
      over TLS, that the link's site lists the app (an app-links document). */
  async install(app,{schemes=[],links=[]}={}) {
    for(const scheme of schemes)this.schemes.set(scheme,app);
    for(const prefix of links){
      if(!this.options.appLinks)continue;
      const site=new URL(prefix).origin;let verified=false;
      try{const reply=await this.world.fetch(site+'/.well-known/app-links.json',{from:this.name,verify:true});verified=reply.status===200&&Array.isArray(reply.body?.apps)&&reply.body.apps.includes(app.id)}catch{}
      this.world.trace({kind:'os',device:this.name,message:(verified?'verified':'refused')+' the claim of '+app.id+' on '+prefix});
      if(verified)this.links.push({prefix,app});
    }
  }
  /** A local server an app may start as a child process (the STDIO transport). */
  localServer(command,handle){this.servers.set(command,handle)}
  /** The operating system's handling of a URL a browser on this device opens:
      an app's page, or null for the network. */
  async route(url) {
    if(!/^https?:$/.test(url.protocol)){const app=this.schemes.get(url.protocol.slice(0,-1));return app?this.deliver(app,url):null}
    if(url.protocol==='https:'){const link=this.links.find(l=>url.href.startsWith(l.prefix));return link?this.deliver(link.app,url):null}
    const host=url.hostname==='localhost'?this.options.localhost:url.hostname;
    if(!LOOPBACK.includes(host)&&!host.startsWith('127.')&&host!==this.options.lanAddress)return null;
    const listener=this.listeners.get(host+':'+url.port)||this.listeners.get('0.0.0.0:'+url.port);
    if(!listener)return{status:0,headers:{},body:'Connection refused: nothing listens on '+host+':'+url.port};
    return this.deliver(listener.app,url);
  }
  async deliver(app,url){this.world.trace({kind:'os',device:this.name,message:'hands '+url.href.split('?')[0]+' to '+app.id});return await app.deliver(url.href)||{status:200,headers:{'Content-Type':'text/plain'},body:'You can return to '+app.id}}
  /** Whether a party on the local network reaches port: only a listener bound to every interface. */
  reachableFromNetwork(port){return [...this.listeners.keys()].some(key=>key==='0.0.0.0:'+port||key===this.options.lanAddress+':'+port)}
  open(port){return [...this.listeners.keys()].filter(key=>key.endsWith(':'+port))}
  /** Waits for the browsers this device opened to land on a page. */
  async settled(){await Promise.all(this.navigations)}
  /** The platform an app's processors call. */
  platform(app) {
    const device=this;
    return {async perform(event,d) {
      if(event==='capabilities')return['capabilities.ok',{inAppTabs:device.options.inAppTabs,claimedHttps:device.links.some(l=>l.app===app),schemes:[...device.schemes].filter(([,a])=>a===app).map(([s])=>s),ipv4:device.options.ipv4,ipv6:device.options.ipv6}];
      if(event==='open'){
        // An external user agent: the system browser, or a tab of it inside the app
        // where the platform has them; both share the browser's cookies.
        if(d.mode==='in-app-tab'&&!device.options.inAppTabs)throw Error('This platform has no in-app browser tabs');
        if(!['in-app-tab','browser'].includes(d.mode))throw Error('Unknown user agent '+d.mode);
        const agent=d.mode==='in-app-tab'?new Browser(device.world,device.name+' ('+app.id+' tab)',device.browser.jar,device):device.browser;
        device.opened.push({app:app.id,url:d.url,mode:d.mode});device.active=agent;
        device.world.trace({kind:'os',device:device.name,message:app.id+' opens the '+(d.mode==='in-app-tab'?'in-app browser tab':'system browser')});
        device.navigations.push(agent.open(d.url).catch(()=>{}));
        return['open.ok',{mode:d.mode}];
      }
      if(event==='listen'){
        const port=device.nextPort++,bound=[];
        for(const address of d.addresses){
          const available=address==='0.0.0.0'||address==='127.0.0.1'&&device.options.ipv4||address==='[::1]'&&device.options.ipv6;
          if(available){device.listeners.set(address+':'+port,{app,address});bound.push(address)}
        }
        device.world.trace({kind:'os',device:device.name,message:app.id+' listens on '+(bound.join(', ')||'nothing')+' port '+port});
        return['listen.ok',{port,bound}];
      }
      if(event==='close'){for(const key of device.open(d.port))device.listeners.delete(key);device.world.trace({kind:'os',device:device.name,message:app.id+' closes port '+d.port});return['close.ok',{}]}
      if(event==='stdio'){
        const server=device.servers.get(d.command);if(!server)throw Error('No local server '+d.command);
        device.world.trace({kind:'os',device:device.name,message:app.id+' starts '+d.command+' with its environment'});
        return['stdio.ok',{message:await server({environment:structuredClone(d.environment||{}),message:structuredClone(d.message)})}];
      }
      throw Error('Unsupported platform request '+event);
    }};
  }
}
