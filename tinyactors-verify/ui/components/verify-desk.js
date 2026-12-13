import { present } from '../lib/presentation.js';
import { action, clock, escape as h, human, monitors, participants, waterfall } from '../lib/domain.js';
import { things } from '../lib/values.js';
import { CONDITION } from '../lib/colors.js';

const icon = name => `<verify-icon name="${h(name)}"></verify-icon>`;
const button = (cmd, text, symbol, id = '', style = '') =>
  `<button data-cmd="${cmd}" data-id="${h(id)}" class="${style}">${symbol ? icon(symbol) : ''}${h(text)}</button>`;
const option = (id, name) => `<option value="${h(id)}">${h(name)}</option>`;
const views = [['overview','layout-dashboard'], ['waterfall','chart-no-axes-gantt'], ['engine','orbit']];
const sources = { simulation: 'Simulation', fuzz: 'Fuzzer', live: 'Live', drive: 'Drive' };
const outcomes = { refuse: 'Refuse request', lose: 'Lose reply after execution', drop: 'Drop request', late: 'Delay reply', duplicate: 'Duplicate request', hold: 'Hold reply', clear: 'Clear intervention' };
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));

class VerifyDesk extends HTMLElement {
  view = 'overview';
  follow = true;
  async attach(app) {
    this.app = app;
    const s = this.s = app.store;
    this.app.dataset.mode = s.mode;
    const available = await fetch('/api/sources').then(r => r.json()).catch(() => []);
    const modes = available.length ? ['simulation', ...available] : [s.mode];
    this.innerHTML = `<header><strong>${icon('orbit')} Verify</strong>
      <nav>${views.map(([v,i]) => button('view',human(v),i,v)).join('')}</nav>
      <span class="stream"></span><select aria-label="Data source" class="source">${modes.map(m => option(m,sources[m])).join('')}</select></header>
      <section class="tools"><b>${h(human(s.name))}</b><span class="time"></span><span class="controls"></span></section>
      <main></main><dialog></dialog><output role="status" hidden></output>`;
    this.main = this.querySelector('main');
    this.main.addEventListener('scroll', () => app.canvas.invalidateProjection(), true);
    new ResizeObserver(() => app.canvas.invalidateProjection()).observe(this.main);
    this.dialog = this.querySelector('dialog');
    const source = this.querySelector('.source');
    source.value = s.mode;
    source.onchange = () => { location.search = source.value === 'simulation' ? '' : '?source=' + source.value; };
    this.addEventListener('click', e => {
      const b = e.target.closest('[data-cmd]');
      if (b?.dataset.cmd === 'remove') return b.closest('fieldset').remove();
      if (b && !this.busy) this.act(b.dataset.cmd,b.dataset.id).catch(error => this.notify(error.message));
    });
    this.addEventListener('change', e => {
      if (e.target.id === 'route') this.route(e.target.value);
      if (e.target.id === 'focus') { this.focusLane = e.target.value; this.render(); }
    });
    s.addEventListener('world', () => {
      this.start = this.focusLane = null;
      this.controls();
      this.dialog.close();
      this.render();
    });
    for (const event of ['actor','ended','data','step','observation','finding','choice','chosen','link','command','connection','clock']) {
      s.addEventListener(event, () => {
        if (event !== 'clock') this.dirty = true;
        this.timer ??= setTimeout(() => {
          this.timer = null;
          this.controls();
          if (this.dirty && !this.main.querySelector('select:focus')) this.render();
        }, 240);
      });
    }
    if (s.mode === 'live') {
      const poll = async () => {
        const health = await fetch((available.includes('live') ? '/live' : '') + '/api/health').then(r => r.json()).catch(() => null);
        this.spans = health?.spans;
        this.controls();
      };
      poll();
      setInterval(poll,5000);
    }
    this.show('overview');
  }

  notify(message) {
    const out = this.querySelector('output');
    out.textContent = message;
    out.hidden = false;
    clearTimeout(this.hide);
    this.hide = setTimeout(() => out.hidden = true, 5000);
  }

  show(view) {
    this.view = this.app.dataset.view = view;
    this.app.canvas.project(view === 'engine' ? null : this.main);
    for (const b of this.querySelectorAll('nav button')) b.setAttribute('aria-pressed', String(b.dataset.id === view));
    this.main.scrollTop = 0;
    this.controls();
    this.render();
  }

  controls() {
    const s = this.s, running = s.clock.running;
    const status = this.querySelector('.stream');
    status.textContent = s.online ? 'Connected' : 'Connecting';
    status.classList.toggle('ok',s.online);
    this.querySelector('.time').textContent = clock(s.clock.now) + (s.mode === 'live' ? '  ·  Read only  ·  ' + (this.spans ?? '—') + ' spans' :
      (running ? '  ·  ' + s.clock.speed + '×' : '  ·  Paused') + (s.mode === 'fuzz' ? '  ·  Seed ' + s.seed + '  ·  Episode ' + s.episodes : ''));
    const active = [...s.links.values()].filter(l => l.condition !== 'up' || s.actors.get(l.actor)?.variables?.once);
    let controls = '';
    if (s.mode === 'simulation') controls += button('reset','Reset','rotate-ccw') +
      button('faults','Faults' + (active.length ? ' · ' + active.length : ''),'zap','',active.length ? 'warn' : '') +
      button('actions',s.choices.size ? 'Answer · ' + s.choices.size : 'Act','hand','','primary');
    if (s.mode === 'fuzz') controls += button('seed','Next seed','shuffle') + (s.findings.length ? button('keep','Keep finding','save') : '');
    if (['fuzz','simulation'].includes(s.mode)) {
      if (!running && s.mode === 'simulation') controls += button('step','Step','step-forward');
      if (s.mode !== 'fuzz' || s.clock.now < 600000) controls += button(running ? 'pause' : 'play',running ? 'Pause' : s.mode === 'fuzz' ? 'Run fuzzer' : 'Run',running ? 'pause' : 'play');
    }
    const bar = this.querySelector('.controls');
    if (this.lastControls !== controls) { bar.innerHTML = controls; this.lastControls = controls; }
  }

  render() {
    this.dirty = false;
    if (this.view === 'engine') return;
    const old = this.main.querySelector('.trace');
    const top = old?.scrollTop || 0, left = old?.scrollLeft || 0;
    const html = this.view === 'overview' ? this.overview() : this.diagram();
    if (html === this.html && this.lastView === this.view) return;
    this.html = html;
    this.lastView = this.view;
    this.main.innerHTML = html;
    this.app.canvas.invalidateProjection();
    const trace = this.main.querySelector('.trace');
    if (trace) {
      trace.scrollLeft = left;
      trace.scrollTop = this.follow ? trace.scrollHeight : top;
      trace.onscroll = () => {
        if (this.follow && trace.scrollHeight - trace.clientHeight - trace.scrollTop > 12) {
          this.follow = false;
          this.querySelector('[data-cmd=follow]').textContent = 'Follow latest';
        }
      };
    }
  }

  actor(a) {
    const s = this.s, p = s.part(a.group), driver = p.kind === 'driver';
    const fields = p.meta['v:highlight']?.split(/\s+/);
    const values = things(a.variables,p.meta).filter(t => fields ? fields.includes(t.name) :
      t.kind === 'collection' && t.items.length && !/^(queue|early|pending|params)$/.test(t.name)).slice(0,4);
    const detail = values.map(t => {
      const value = t.kind === 'value' ? t.text : t.items.slice(0,4).map(i => [i.key,i.mark].join(' ').trim()).join(', ') + (t.items.length > 4 ? ' +' + (t.items.length - 4) : '');
      return `<small>${h(human(t.name))} <b>${h(value || '0')}</b></small>`;
    }).join('');
    const held = s.taken.has(a.id);
    const label = s.mode === 'live' ? a.name || a.chart + ' ' + a.id.split('/').at(-1) : a.name?.split('.').at(-1) || a.chart;
    const state = a.configuration.filter(x => x !== a.chart).join(' · ') || a.configuration.at(-1);
    const last = a.last?.event;
    const recent = last?.name === 'chosen' ? action(last.data?.value) : last?.name;
    return `<div class="participant ${driver ? 'driver' : ''}">
      <button class="person" data-cmd="inspect" data-id="${h(a.id)}"><span class="planet" data-body="${h(a.id)}"></span>
      <span>${h(human(label))}</span><em>${h(state || 'active')}</em></button>
      ${driver && s.mode === 'simulation' ? button('actions',held ? 'Answer' : 'Act','hand',a.id) : ''}
      <div class="fields">${detail}</div>${recent ? `<small class="recent">${h(recent)}</small>` : ''}</div>`;
  }

  overview() {
    const s = this.s, groups = participants(s), checks = monitors(s);
    const broken = checks.filter(m => m.findings.length).length;
    const history = s.stepList.filter(x => s.part(s.actors.get(x.actor)?.group)?.kind === 'application');
    const buckets = Array(36).fill(0);
    const end = history.at(-1)?.at ?? 0;
    for (const step of history) {
      const i = 35 - Math.floor((end - step.at) / 5000);
      if (i >= 0 && i < 36) buckets[i]++;
    }
    const chart = buckets.map(n => `<i title="${n} steps" style="height:${Math.max(5,n*100/Math.max(...buckets,1))}%"></i>`).join('');
    const findings = s.findings.slice(-4).reverse().map((f,i) => button('finding',f.message || f.promise,'triangle-alert',s.findings.length-i-1,'danger')).join('');
    const choices = s.mode === 'fuzz' ? [...s.actors.values()].find(a => a.chart === 'chooser')?.variables?.made || [] : [];
    const changes = [...s.links.values()].filter(l => l.condition !== 'up' || s.actors.get(l.actor)?.variables?.once).map(l => {
      const once = s.actors.get(l.actor)?.variables?.once;
      return `<span class="warn">${h(l.id)} · ${h(once ? 'next ' + (once.event || 'request') + ' → ' + once.outcome : l.condition)}</span>`;
    }).join('');
    return `<div class="summary"><div><span class="eyebrow">${s.mode === 'live' ? 'Production' : s.mode === 'fuzz' ? 'Seeded exploration' : 'Current state'}</span>
      <h1>${h(human(s.name))} <span>/ Overview</span></h1></div>
      <div class="metric"><div class="spark">${chart}</div><small>Application steps · 5s bins</small></div>
      <div class="metric"><strong>${s.observations.length}</strong><small>Recent observations</small></div>
      <div class="metric"><strong class="${s.findings.length ? 'danger' : ''}">${s.findings.length}</strong><small>Findings</small></div></div>
      ${s.mode === 'fuzz' ? `<div class="decisions"><b>${choices.length} choices</b>${choices.slice(-4).reverse().map(c => `<span>${h(c.question)} → ${h(action(c.value))}</span>`).join('')}</div>` : ''}
      <div class="notices">${findings}${[...s.actors.values()].filter(a => a.variables?.denyNext).map(a => `<span class="warn">${h(a.name)} · Deny next sign-in</span>`).join('')}${changes}</div>
      <div class="workspace"><section><h2>Participants <span>${groups.reduce((n,[,a]) => n+a.length,0)}</span></h2>
      <div class="clusters">${groups.map(([label,actors]) => `<article>
        <h3>${icon(s.look(s.part(actors[0].group)).icon)} ${h(human(label))}<span>${actors.length}</span></h3>
        ${actors.map(a => this.actor(a)).join('')}</article>`).join('') ||
        '<p>Waiting for application activity. Live actors appear when their traces arrive.</p>'}</div></section>
      <aside><h2>Promises <span>${broken ? broken + ' broken' : checks.length + ' monitors'}</span></h2>
      <article class="checks">${checks.map(m => `<div class="${m.findings.length ? 'bad' : m.actor ? 'watching' : ''}">
        <i></i><span>${h(m.label)}</span><b>${m.findings.length}</b></div>`).join('')}
        <footer>● Watching &nbsp; · &nbsp; Counts show findings</footer></article>
        <h2>Recent activity</h2>${s.observations.slice(-6).reverse().map(o =>
          `<div class="activity"><time>${clock(o.at)}</time>${h(human(o.kind))} · ${h(o.key)}</div>`).join('') || '<p>No observations yet.</p>'}</aside></div>`;
  }

  diagram() {
    const rows = waterfall(this.s,{ all: this.all, start: this.start });
    const names = list => [...new Set(list.flatMap(r => [r.from,r.to]))];
    const selected = this.focusLane ? rows.filter(r => [r.from,r.to].includes(this.focusLane)) : rows;
    const visible = selected.slice(-250);
    const lanes = names(visible);
    const byLane = new Map(visible.map(r => [r.to,r.step.actor]));
    const origin = selected[0]?.step.at || 0;
    const lane = name => 95 + lanes.indexOf(name) * 176 + 88;
    return `<div class="filters"><h2>Waterfall <span>${visible.length} / ${selected.length}</span></h2>
      <select id="focus" aria-label="Focus participant">${option('','All participants')}${names(rows).map(n =>
        `<option ${this.focusLane === n ? 'selected' : ''}>${h(n)}</option>`).join('')}</select>
      ${button('all',this.all ? 'Hide internals' : 'Show internals','layers')}
      ${this.start ? button('history','Earlier steps','history') : ''}
      ${button('follow',this.follow ? 'Following' : 'Follow latest','arrow-down')}</div>
      <div class="trace">${visible.length ? `<div style="width:${95+176*lanes.length}px">
      <div class="lanes"><span>Elapsed</span>${lanes.map(n => byLane.has(n) ? `<button data-cmd="inspect" data-id="${h(byLane.get(n))}" title="${h(n)}"><span class="planet" data-body="${h(byLane.get(n))}"></span><span>${h(n)}</span></button>` : `<b>${h(n)}</b>`).join('')}</div>
      ${visible.map(({step,from,to,label,fault,parent}) => {
        const x = lane(from), y = lane(to);
        const elapsed = step.at - origin;
        return `<button class="moment ${fault ? 'fault' : ''}" data-cmd="detail" data-id="${h(step.id)}">
          <time>${elapsed < 1000 ? elapsed+' ms' : (elapsed/1000).toFixed(2)+' s'}</time>
          <i style="left:${Math.min(x,y)}px;width:${Math.max(1,Math.abs(x-y))}px" class="${x === y ? 'self' : x < y ? 'right' : 'left'}"></i>
          <span style="left:${(x+y)/2}px" title="${h(label)}">${h(label)}</span>
          <small style="left:${y}px">${h(step.entered?.at(-1) || (parent && step.at > parent.at ? '+' + (step.at-parent.at) + ' ms' : ''))}</small></button>`;
      }).join('')}</div>` : '<p>Waiting for events. Run the clock or choose an action to see its effects.</p>'}</div>`;
  }

  panel(title,body) {
    this.dialog.innerHTML = `<div class="panelHead"><h2>${h(title)}</h2>${button('close','Close','x')}</div>${body}`;
    if (!this.dialog.open) this.dialog.showModal();
  }

  async run(name,args = {}) {
    const r = await this.s.run(name,args);
    if (!r.ok) throw new Error(r.error || 'Command failed');
    this.controls();
    return r;
  }

  async actions(id) {
    const s = this.s;
    this.commands = await s.commands();
    const choices = this.commands.filter(c => c.name === 'choice.answer');
    const actors = [...s.actors.values()].filter(a => a.ended == null);
    const drivers = actors.filter(a => s.part(a.group)?.kind === 'driver' && (!id || id === a.id));
    const services = actors.filter(a => s.part(a.group)?.kind === 'processor' && a.variables?.chooser);
    const row = a => {
      const taken = s.taken.has(a.id);
      const driver = s.part(a.group).kind === 'driver';
      const answers = choices.filter(c => s.choices.get(c.args.id)?.actor === a.id);
      const events = this.commands.filter(c => c.name === 'driver.send' && c.args.actor === a.id && !/\.(due|timeout)$/.test(c.args.event));
      return `<section class="actRow"><h3>${h(a.name || a.chart)} <span>${h(a.configuration.at(-1))}</span></h3>
        ${answers.length ? `<p>${h(s.choices.get(answers[0].args.id).question)}</p>` : ''}
        ${answers.map(c => button('choose',human(action(c.args.value)),null,this.commands.indexOf(c),'primary')).join('')}
        ${driver && !answers.length && a.variables?.chooser ? button('ask','Choose next action','hand',a.id) : ''}
        ${!driver && !taken ? button('take','Choose next reply','hand',a.id) : ''}
        ${taken ? button('release','Return control','undo-2',a.id) : ''}
        ${events.length && !answers.length ? `<details ${a.variables?.chooser ? '' : 'open'}><summary>Accepted events</summary>
          ${events.map(c => button('event',human(c.args.event),null,this.commands.indexOf(c))).join('')}</details>` : ''}</section>`;
    };
    this.panel('Act in the simulation',`<p>Choose next action advances time to the participant’s next question. Other drivers keep acting.</p>
      ${drivers.map(row).join('')}${!id && services.length ? '<h2>Service replies</h2>' + services.map(row).join('') : ''}`);
  }

  route(id) {
    const s = this.s, l = s.links.get(id);
    if (!l) return;
    const processor = s.part(l.to);
    const once = s.actors.get(l.actor)?.variables?.once;
    this.dialog.querySelector('.settings').innerHTML = `
      <p>${h(l.from || 'Any caller')} → ${h(l.to)} · ${h(l.condition)}</p>
      ${l.chart === 'link' ? `<h3>Next matching request</h3>
      ${once ? `<p class="warn">${h(once.event || 'Any event')} → ${h(once.outcome)}</p>` : ''}
      <label>Event <input list="requests" id="eventName" placeholder="Any event" value="${h(once?.event)}"></label><datalist id="requests"></datalist>
      <label>Outcome <select id="outcome">${Object.entries(outcomes).map(([k,v]) => option(k,v)).join('')}</select></label>
      ${button('arm','Apply once','zap',id,'primary')}` : ''}
      <h3>Persistent condition</h3>${Object.keys(CONDITION).map(c => button('condition',human(c),CONDITION[c].icon,c,c === l.condition ? 'primary' : '')).join('')}`;
    // The far end's event names are suggestions. The actual request can
    // also have a dynamically computed name.
    if (processor?.chart) s.chartSource(processor.chart).then(source => {
      if (this.dialog.querySelector('#route')?.value !== id) return;
      const xml = new DOMParser().parseFromString(source,'application/xml');
      const events = new Set([...xml.querySelectorAll('transition[event]')].flatMap(t => t.getAttribute('event').split(/\s+/)));
      const list = this.dialog.querySelector('#requests');
      if (list) list.innerHTML = [...events].filter(e => !e.includes('*')).map(e => option(e,e)).join('');
    }).catch(() => {});
  }

  inspect(actor) {
    if (!actor) return this.notify('This participant has left the run');
    const s = this.s, id = actor.id;
    const meta = s.part(actor.group)?.meta;
    const current = s.mode === 'live' && actor.ended == null && id.startsWith('support/');
    const events = s.stepList.filter(step => step.actor === id).slice(-6).reverse();
    const trail = events.map(step => button('detail', clock(step.at) + ' · ' + (step.event?.name || 'Start'), 'activity', step.id)).join('');
    const config = states => states?.length ? states.map(state => `<span class="state">${h(human(state))}</span>`).join(' → ') : 'State not reported';
    this.panel(actor.name || actor.chart + ' · ' + id.split('/').at(-1), `
      ${button('focus','Zoom to actor','orbit',id)}${button('lane','Follow in waterfall','activity',id)}
      <section class="reading"></section>
      <h3>Recent activity</h3>${trail || '<p>No recent events in this window</p>'}`);
    const reading = this.dialog.querySelector('.reading');
    const observed = `<p>Last observed · ${h(actor.chart)}</p>${config(actor.configuration)}`;
    if (!current) {
      reading.innerHTML = observed + (actor.variables ? present(actor.variables,meta) : '<p>No variables recorded for this participant.</p>');
      return;
    }
    reading.innerHTML = observed + '<p role="status">Requesting current state from Support…</p>';
    // Update the original reading only. A later tap may have opened another actor.
    fetch('/live/api/snapshot?actor=' + encodeURIComponent(id), { cache: 'no-store', signal: AbortSignal.timeout(11000) })
      .then(r => r.json()).then(result => {
        if (!reading.isConnected) return;
        if (result.actor !== id || !result.variables) throw new Error();
        reading.innerHTML = `<p>Support · Read at ${h(new Date(result.at).toLocaleTimeString())}</p>
          ${config(result.configuration)}${present(result.variables,meta)}${button('inspect','Refresh','refresh-cw',id)}`;
      }).catch(() => {
        reading.innerHTML = observed + '<p>Current reading unavailable. This actor may be private, offline or finished.</p>' + button('inspect','Try again','refresh-cw',id);
      });
  }

  async act(cmd,id) {
    const s = this.s, a = s.actors.get(id);
    const select = q => this.dialog.querySelector(q).value;
    const close = () => this.dialog.close();
    const trace = () => { this.follow = true; this.focusLane = null; close(); this.show('waterfall'); };
    const hold = (actor,on) => this.run(s.part(actor.group).kind + (on ? '.take' : '.release'),{actor: actor.id});
    this.busy = true;
    try {
      switch (cmd) {
        case 'close': return close();
        case 'view': return this.show(id);
        case 'play': return await this.run('clock.run',{speed:s.mode === 'fuzz' ? 100 : 10});
        case 'pause': return await this.run('clock.pause');
        case 'step': return await this.run('clock.step');
        case 'reset': return await this.run('rewind',{at:0,before:0});
        case 'seed': return await this.run('fuzz.next');
        case 'keep': await this.run('finding.keep'); return this.notify('Saved for regression testing');
        case 'focus': close(); this.show('engine'); return requestAnimationFrame(() => this.app.canvas.goToActor(id,{open:false}));
        case 'inspect': return this.inspect(a);
        case 'lane': this.focusLane = a.name || a.chart; this.start = null; close(); return this.show('waterfall');
        case 'finding': {
          const f = await s.finding(Number(id));
          this.show('engine');
          this.app.canvas.showPath(f);
          return this.app.story.tell(f,s);
        }
        case 'detail': {
          const step = s.steps.get(id);
          if (!step) return this.notify('Step is outside the retained history');
          return this.panel(step.event?.name || step.chart,`
            ${s.steps.has(step.cause) ? button('detail','Previous cause','corner-up-left',step.cause) : ''}
            ${s.actors.has(step.actor) ? button('focus','Show in engine','orbit',step.actor) : ''}
            ${s.actors.has(step.actor) ? button('inspect','Participant','scan-eye',step.actor) : ''}
            <p>${h(s.actors.get(step.actor)?.name || step.chart)} · ${clock(step.at)}</p>
            ${present({ ...step.event?.data && { input: step.event.data }, entered: step.entered, exited: step.exited,
              changes: step.assigned, sent: step.sends, transitions: step.transitions }, { 'v:highlight':'entered changes' })}`);
        }
        case 'all': this.all = !this.all; this.focusLane = null; return this.render();
        case 'history': this.start = null; return this.render();
        case 'follow': this.follow = !this.follow; return this.render();
        case 'scenario': {
          const c = this.scenarios[id];
          await this.run(c.name,c.args);
          close();
          return this.notify(c.title);
        }
        case 'faults': {
          if (s.clock.running) await this.run('clock.pause');
          const links = [...s.links.values()];
          this.scenarios = (await s.commands()).filter(c => c.name === 'processor.send');
          this.panel('Inject a fault',`${this.scenarios.length ? '<h3>Service behavior</h3>' + this.scenarios.map((c,i) => button('scenario',c.title,null,i)).join('') : ''}<label>Connection<select id="route">${links.map(l => option(l.id,l.id)).join('')}</select></label><div class="settings"></div>`);
          return this.route(links[0]?.id);
        }
        case 'condition': await this.run('link.condition',{link:select('#route'),condition:id}); close(); return;
        case 'arm': {
          const outcome = select('#outcome');
          await this.run('link.once',{link:id,event:select('#eventName').trim(),outcome:outcome === 'clear' ? null : outcome});
          close();
          return this.notify(outcome === 'clear' ? 'Intervention cleared' : 'Armed on ' + id);
        }
        case 'actions':
          if (s.clock.running) await this.run('clock.pause');
          return await this.actions(id);
        case 'take': await hold(a,true); close(); return this.notify('The clock will pause when ' + a.name + ' asks');
        case 'release': await hold(a,false); close(); return;
        case 'ask': {
          if (!s.taken.has(id)) await hold(a,true);
          this.panel(a.name,'<p>Advancing to the next question…</p>');
          const asking = () => [...s.choices.values()].some(q => q.actor === id);
          for (let i=0;i<100 && !asking() && this.dialog.open;i++) {
            await this.run('clock.next');
            await wait(32);
          }
          if (!this.dialog.open) return;
          if (!asking()) this.notify('No question yet. Continue or return control.');
          return await this.actions(id);
        }
        case 'event': {
          this.pending = this.commands[id];
          this.panel(this.pending.title,`<h3>Event fields</h3><div class="fieldsInput"></div>${button('field','Add field','plus')}${button('send','Send event','send','','primary')}`);
          return;
        }
        case 'field':
          this.dialog.querySelector('.fieldsInput').insertAdjacentHTML('beforeend', `<fieldset>
            <input aria-label="Field name" placeholder="Name"><select aria-label="Type"><option>Text</option><option>Number</option><option>Yes</option><option>No</option></select>
            <input aria-label="Value" placeholder="Value">${button('remove','Remove','x')}</fieldset>`);
          return;
        case 'choose':
        case 'send': {
          const c = cmd === 'choose' ? this.commands[id] : this.pending;
          const args = {...c.args};
          if (cmd === 'send') {
            const fields = [...this.dialog.querySelectorAll('fieldset')].map(row => {
              const [key,type,value] = [...row.querySelectorAll('input,select')].map(el => el.value);
              if (!key.trim()) throw new Error('Enter a field name');
              if (type === 'Number' && (!value.trim() || !Number.isFinite(Number(value)))) throw new Error('Enter a number');
              return [key.trim(),type === 'Number' ? Number(value) : type === 'Text' ? value : type === 'Yes'];
            });
            if (fields.length) args.data = Object.fromEntries(fields);
          }
          this.start = s.stepList.at(-1)?.id;
          await this.run(c.name,args);
          trace();
          return;
        }
      }
    } finally { this.busy = false; }
  }
}
customElements.define('verify-desk',VerifyDesk);
