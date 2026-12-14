import { fieldTree } from '../lib/schema-fields.js';
import { schemaEditor } from '../lib/schema-editor.js';
import { controls as shortcuts, receipt, taskFor } from '../lib/driver-controls.js';
import { formatted, describe } from '../lib/orbit-help.js';
import { orbitChart } from '../lib/orbit-chart.js';
import { galaxies, identity } from '../lib/galaxies.js';
import { present } from '../lib/presentation.js';
import { action, clock, eventName, escape as h, human, monitors, waterfall } from '../lib/domain.js';
import { things } from '../lib/values.js';
import { CONDITION } from '../lib/colors.js';

const icon = name => `<verify-icon name="${h(name)}"></verify-icon>`;
const button = (cmd, text, symbol, id = '', style = '') =>
  `<button data-cmd="${cmd}" data-id="${h(id)}" class="${style}">${symbol ? icon(symbol) : ''}${h(text)}</button>`;
function pager(page, pages, id) {
  if (pages <= 1) return '';
  const control = (cmd, arrow, disabled) => `<button data-cmd="${cmd}" data-id="${h(id)}" aria-label="${human(cmd)} page" ${disabled?'disabled':''}>${icon('chevron-'+arrow)}</button>`;
  return '<div class="pages">'+control('previous','left',page===0)+control('next','right',page>=pages-1)+'</div>';
}
const option = (id, name) => `<option value="${h(id)}">${h(name)}</option>`;
const sources = { simulation: 'Simulation', fuzz: 'Fuzzer', live: 'Live', drive: 'Drive' };
const wait = ms => new Promise(resolve => setTimeout(resolve, ms));

class VerifyDesk extends HTMLElement {
  view = 'overview';
  follow = true;
  pages = new Map();
  async attach(app) {
    this.app = app;
    const s = this.s = app.store;
    this.app.dataset.mode = s.mode;
    const [available,catalog] = await Promise.all([
      fetch('/api/sources').then(r => r.json()).catch(() => []),
      s.mode === 'simulation' ? fetch('/api/schemas').then(r => r.json()) : {},
    ]);
    this.help = s.presentation;
    this.catalog = catalog;
    const modes = available.length ? ['simulation', ...available] : [s.mode];
    this.innerHTML = `<header><strong>${icon('orbit')} Verify</strong>
      <div class="navigation"></div>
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
      // A second tap on the same center must not immediately zoom back out.
      if (b && this.entered && e.detail && e.timeStamp - this.entered.time < 330 &&
          Math.hypot(e.clientX-this.entered.x,e.clientY-this.entered.y) < 24) return;
      if (b?.matches('[data-cmd=system],[data-cmd=cluster]')) {
        this.entered = {time:e.timeStamp,x:e.clientX,y:e.clientY};
      }
      const first = this.tap;
      clearTimeout(first?.timer);
      this.tap = null;
      if (b?.matches('.satellite:not(.cluster)') && e.detail && !this.busy) {
        const {cmd,id} = b.dataset;
        if (first?.cmd === cmd && first.id === id) {
          this.act(cmd === 'state' ? 'deeper' : 'drill',id).catch(error => this.notify(error.message));
        } else {
          this.tap = {cmd,id,timer:setTimeout(() => {
            this.tap = null;
            this.act(cmd,id).catch(error => this.notify(error.message));
          },300)};
        }
        return;
      }
      if (b && !this.busy) this.act(b.dataset.cmd,b.dataset.id).catch(error => this.notify(error.message));
    });
    this.addEventListener('change', e => {
      if (e.target.id === 'route') this.route(e.target.value);
      if (e.target.id === 'focus') { this.focusLane = e.target.value; this.render(); }
    });
    s.addEventListener('world', () => {
      this.help = s.presentation;
      this.start = this.focusLane = this.depth = this.task = null;
      clearTimeout(this.tap?.timer);
      this.tap = null;
      this.controls();
      this.dialog.close();
      this.show(this.view);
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
    if (view !== 'overview') this.depth = null;
    if (view !== 'waterfall') this.task = null;
    this.view = this.app.dataset.view = view;
    this.app.canvas.project(view === 'engine' ? null : this.main);
    this.querySelector('.navigation').innerHTML = view === 'overview' ?
      (this.depth ? button('up','Back','arrow-left') : this.system || this.cluster ? button('home','All systems','orbit') : '') +
      button('trace','Waterfall','chart-no-axes-gantt') + button('focus','Infrastructure','network','','infra') :
      button('home','Back to space','orbit');
    this.main.scrollTop = 0;
    this.controls();
    this.render();
  }

  controls() {
    const s = this.s, running = s.clock.running;
    const status = this.querySelector('.stream');
    status.textContent = s.online ? 'Connected' : 'Connecting';
    status.classList.toggle('ok',s.online);
    this.querySelector('.time').textContent = clock(s.clock.now) + (s.mode === 'live' ? '  ·  Read only' :
      (running ? '  ·  ' + s.clock.speed + '×' : '  ·  Paused') + (s.mode === 'fuzz' ? '  ·  Seed ' + s.seed + '  ·  Episode ' + s.episodes : ''));
    const active = [...s.links.values()].filter(l => l.condition !== 'up' || s.actors.get(l.actor)?.variables?.once);
    let controls = '';
    if (s.mode === 'simulation') controls += button('reset','Reset','rotate-ccw') +
      button('faults','Faults' + (active.length ? ' · ' + active.length : ''),'zap','',active.length ? 'warn' : '') +
      button('actions',s.choices.size ? 'Answer · ' + s.choices.size : 'Actions','hand','','primary');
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
    const scroll = this.main.querySelector('.cosmos')?.scrollTop || 0;
    const aside = this.main.querySelector('.telemetry');
    const offset = aside?.scrollTop || 0;
    this.main.innerHTML = html;
    const cosmos = this.main.querySelector('.cosmos');
    if (cosmos) {
      cosmos.scrollTop = scroll;
      const hud = this.main.querySelector('.telemetry');
      hud.scrollTop = offset;
      hud.querySelector('details').ontoggle = e => {
        if (hud.isConnected) { this.expanded = e.target.open; this.app.canvas.invalidateProjection(); }
      };
    }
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

  // A system keeps its own centre even when other systems join the stream.
  orbit(system, index, single) {
    const s = this.s, selected = system.groups.find(g => g.id === this.cluster);
    const entries = selected ? selected.actors.map(a => ({label:identity(a,this.help.charts),actors:[a]})) : system.groups;
    const description = this.help.systems?.[system.id];
    const help = typeof description === 'string' && description ? `<button class="help" aria-label="Help for ${h(system.label)}" data-cmd="system-help" data-id="${h(system.id)}">${icon('circle-question-mark')}</button>` : '';
    const pages = Math.ceil(entries.length/6);
    const page = Math.min(this.pages.get(system.id) || 0,pages-1);
    const visible = entries.slice(page*6,page*6+6);
    const name = selected?.label || (system.id === ':shared' ? 'Shared' : system.label);
    const nodes = visible.map(({id,label,actors},i) => {
      const a = actors[0], p = s.part(a.group), many = actors.length > 1;
      const theta = Math.PI*2*i/visible.length - Math.PI/2 + (visible.length === 2 ? Math.PI/2 : 0);
      const state = a.configuration?.filter(v => v !== a.chart).at(-1);
      const key = p.meta?.['v:highlight']?.split(/\s+/)[0];
      const field = key && things(a.variables,p.meta).find(t => t.name === key);
      const summary = s.mode !== 'live' && field?.items?.length ? field.items.map(i => i.key).join(', ') :
        field && !field.items ? human(key) + ' ' + field.text : '';
      const sub = selected ? '#' + a.id.split('/').at(-1) : many ? actors.length + ' actors' : summary || human(state || p.kind);
      return `<button class="satellite ${many?'cluster':''}" data-cmd="${many?'cluster':'inspect'}" data-id="${h(many?id:a.id)}"
        style="left:${50+50*Math.cos(theta)}%;top:${50+50*Math.sin(theta)}%" title="${h(label+' · '+sub)}">
        <span class="planet" data-body="${h(a.id)}"></span>
        <span class="caption"><b>${h(selected ? this.help.charts?.[a.chart]?.title || human(a.chart) : label)}</b><small>${h(sub)}</small></span></button>`;
    }).join('');
    return `<section class="galaxy" style="--hue:${[176,229,36,278,332][index%5]}">
      <div class="ring"><div class="core">
      ${button(selected?'unfold':single && this.system?'home':'system',name,null,system.id)}
      ${selected?'<small>'+h(system.label)+'</small>':''}${help}</div>${nodes}</div>
      ${pager(page,pages,system.id)}
      </section>`;
  }

  async drill(actor) {
    if (!actor) return this.notify('Participant unavailable');
    const chart = await orbitChart(this.s,actor);
    if (this.s.actors.get(actor.id) !== actor) return;
    this.dialog.close();
    if (!chart.roots.length) {
      this.notify('This chart has no state map. Opening the participant.');
      return this.inspect(actor);
    }
    this.depth = {actor, chart, path:[], page:0};
    this.show('overview');
  }

  stateOrbit() {
    const {actor,chart,path,page} = this.depth;
    const parent = path.at(-1);
    const states = parent?.children ?? chart.roots;
    const active = new Set(actor.configuration);
    const lit = state => active.has(state.id) || state.children.some(lit);
    const visible = states.slice(page*6,page*6+6);
    const name = parent ? human(parent.id) : human(actor.chart);
    const nodes = visible.map((state,i) => {
      const angle = 2*Math.PI*i/visible.length + (visible.length===2 ? 0 : -Math.PI/2);
      const nested = state.children.length > 0;
      return `<button class="satellite moon" data-cmd="state" data-id="${h(state.id)}"
        style="left:${50+50*Math.cos(angle)}%;top:${50+50*Math.sin(angle)}%" title="${h(state.id)}">
        <span class="planet" data-moon="${h(state.id)}" data-owner="${h(actor.id)}" data-nested="${nested}" data-active="${lit(state)}"></span>
        <span class="caption"><b>${h(human(state.id))}</b><small>${[lit(state) && 'Active',nested && 'Substates'].filter(Boolean).join(' · ')}</small></span></button>`;
    }).join('');
    return `<section class="galaxy structure" style="--hue:176">
      <div class="ring"><div class="core">
      <button data-cmd="${parent?'state':'inspect'}" data-id="${h(parent?.id ?? actor.id)}"><span class="planet" data-body="${h(actor.id)}"></span>${h(name)}</button>
      <small>${parent?'State details':'Actor details'}</small></div>${nodes}</div>
      ${pager(page,Math.ceil(states.length/6),'')}
      </section>`;
  }

  overview() {
    const s = this.s, systems = galaxies(s), checks = monitors(s);
    const focus = systems.find(g => g.id === this.system);
    const visible = focus ? [focus] : systems;
    const findings = s.findings.slice(-4).reverse().map((f,i) => button('finding',f.message || f.promise,'triangle-alert',s.findings.length-i-1,'danger')).join('');
    const choices = s.mode === 'fuzz' ? [...s.actors.values()].find(a => a.chart === 'chooser')?.variables?.made || [] : [];
    const last = choices.at(-1);
    const alerts = [...s.actors.values()].filter(a => a.variables?.denyNext).map(a => h(a.name)+' · Deny next sign-in');
    return `<div class="universe">
      <div class="cosmos" data-count="${this.depth ? 1 : visible.length}">${this.depth ? this.stateOrbit() : visible.map(g => this.orbit(g,systems.indexOf(g),visible.length===1)).join('') ||
      '<p>Waiting for the first system to send traces…</p>'}</div>
      <aside class="telemetry">${this.depth ? this.quick(this.depth.actor,true) : ''}<details ${(this.expanded ?? (innerWidth>960)) ? 'open':''}>
        <summary>${icon('chevron-right')}Monitors${s.findings.length?' · '+s.findings.length+' findings':''}</summary>
        <div class="checks">${checks.map(m => `<div class="${m.findings.length?'bad':m.actor?'watching':''}"><i></i><span>${h(m.label)}</span><b>${m.findings.length || ''}</b></div>`).join('')}</div>
      </details>${findings}${alerts.map(t=>'<div class="warn">'+t+'</div>').join('')}
      ${last ? '<div class="decision">'+h(last.question)+icon('arrow-right')+h(action(last.value))+'</div>' : ''}
      </aside></div>`;
  }

  choiceLabel(actor,value) {
    return action(value,this.catalog.events?.[actor?.chart],this.help.charts?.[actor?.chart]?.controls);
  }

  eventLabel(actor,event) {
    return eventName(event,this.catalog.events?.[actor?.chart],this.help.charts?.[actor?.chart]?.controls);
  }

  // Always answer with the exact option supplied by the chooser. A driver's
  // offered arguments can differ from a similarly named form submission.
  answers(actor) {
    return [...this.s.choices.values()].filter(q => q.actor === actor.id).map(q =>
      `<div class="quick"><p>${h(q.question)}</p><div>${q.options.map(({value},i) =>
        button('choose',this.choiceLabel(actor,value),null,JSON.stringify([q.id,i]),'primary')).join('')}</div></div>`).join('');
  }

  async edit(command) {
    const s = this.s;
    if (s.mode !== 'simulation') return;
    const actor = s.actors.get(command?.args.actor);
    if (!actor || actor.ended != null) return this.notify('Action unavailable in the current state');
    if (s.clock.running) await this.run('clock.pause');
    const schema = this.catalog.events[actor.chart]?.[command.args.event];
    if (!schema) return this.notify('This event has no schema');
    this.panel(schema.title || human(command.args.event),'');
    const editor = schemaEditor(schema,this.catalog.documents,actor,async data => {
      if (actor !== s.actors.get(actor.id) || actor.ended != null) return {error:'The actor has left this run.'};
      if ([...s.choices.values()].some(q => q.actor === actor.id)) return {error:'Answer the pending question first.'};
      const start = s.stepList.at(-1)?.id;
      const task = taskFor(s,actor,this.help,{event:command.args.event,data});
      const result = await s.run(command.name,{...command.args,data});
      if (result.ok && editor.isConnected && this.dialog.open) {
        this.task = task;
        this.start = start;
        this.follow = true;
        this.focusLane = null;
        this.dialog.close();
        this.show('waterfall');
      }
      return result;
    });
    this.dialog.append(editor);
  }

  shortcut(item) {
    return button('shortcut',item.label,item.rule.icon,
      JSON.stringify([item.actor,item.rule.event,item.key]),'primary');
  }

  quick(actor,compact = false) {
    if (this.s.mode !== 'simulation' || actor.ended != null) return '';
    const answers = this.answers(actor);
    if (answers) return answers;
    const items = shortcuts(this.s,actor,this.help);
    const spec = this.help.charts?.[actor.chart]?.controls;
    const schema = spec?.compose && this.catalog.events?.[actor.chart]?.[spec.compose];
    const custom = schema && !schema['x-internal'] ?
      button('custom',schema.title || human(spec.compose),'square-pen',actor.id,'compose') : '';
    if (!items.length && !custom) return '';
    return `<div class="quick">${compact || !spec ? '' : '<strong>'+h(spec.title)+'</strong><p>'+h(spec.hint)+'</p>'}
      <div>${custom}${items.map(item => this.shortcut(item)).join('')}</div></div>`;
  }

  result() {
    const task = this.task;
    if (!task) return '';
    const actor = this.s.actors.get(task.actor);
    if (!actor) return '';
    const next = shortcuts(this.s,actor,this.help).find(item => item.key === task.key && item.rule.event === task.rule.next);
    const {message,record} = receipt(this.s,task);
    const nextRule = this.help.charts[actor.chart].controls.buttons.find(r => r.event === task.rule.next);
    const inFlight = nextRule?.exclude && actor.variables?.[nextRule.exclude]?.[task.key];
    const view = record ? button('record',task.rule.receipt.record.label || 'View record','file-text') : button('inspect',human(actor.name),'orbit',actor.id);
    return `<div class="receipt" role="status"><div><strong>${h(human(actor.name))} · ${h(task.label)}</strong>
      <span>${h(message)}${inFlight ? ' · '+h(nextRule.receipt?.busy || 'In progress.')+' Press Run to continue.' : ''}</span></div>
      ${next ? this.shortcut(next) : view}</div>`;
  }

  diagram() {
    const rows = waterfall(this.s, { all:this.all, start:this.start, events:this.catalog.events, charts:this.help.charts });
    const focus = String(this.focusLane ?? '');
    const names = new Map();
    for (const r of rows) {
      names.set(r.fromID, r.from);
      names.set(r.toID, r.to);
    }
    if (focus && !names.has(focus)) names.set(focus, 'Selected participant');
    const counts = new Map();
    for (const n of names.values()) counts.set(n, (counts.get(n) || 0) + 1);
    const caption = id => counts.get(names.get(id)) > 1 ? names.get(id) + ' · ' + id : names.get(id);
    const selected = focus ? rows.filter(r => r.fromID === focus || r.toID === focus) : rows;
    const visible = selected.slice(-250);
    const lanes = [...new Set(visible.flatMap(r => [r.fromID, r.toID]))];
    const origin = selected[0]?.step.at ?? 0;
    const lane = id => (lanes.indexOf(id) + 0.5) * 100 / lanes.length;
    const ms = n => n < 1000 ? n + ' ms' : (n / 1000).toFixed(2) + ' s';
    const empty = focus ? 'No recent steps for this participant. Choose another participant or show internals.'
      : this.s.mode === 'live' ? 'Waiting for live application events.'
      : this.s.mode === 'fuzz' ? 'Run the fuzzer to follow its next episode.' : 'Run the clock or choose an action to follow its effects.';
    return `<section class="waterfall">
      <div class="wf-options">${this.result()}<h2>Waterfall ${selected.length>visible.length?'<span>Latest '+visible.length+'</span>':''}</h2>
        <select id="focus" aria-label="Focus participant">${option('','All participants')}${[...names.keys()].map(id =>
          `<option value="${h(id)}" ${focus === id ? 'selected' : ''}>${h(caption(id))}</option>`).join('')}</select>
        ${button('all',this.all ? 'Hide internals' : 'Show internals','layers')}
        ${this.start ? button('history','Earlier steps','history') : ''}
        ${button('follow',this.follow ? 'Following' : 'Follow latest','arrow-down')}</div>
      <div class="trace" role="region" aria-label="Event sequence" tabindex="0">${visible.length ? `
        <div class="wf-grid" style="--columns:${lanes.length}">
          <div class="wf-lanes"><span>Elapsed</span>${lanes.map(id => `
            <button data-cmd="inspect" data-id="${h(id)}" title="${h(caption(id))}" ${this.s.actors.has(id) ? '' : 'disabled'}>
              <span class="planet" data-body="${h(id)}"></span><strong>${h(caption(id))}</strong>
            </button>`).join('')}</div>
          ${visible.map(({step,fromID,toID,label,fault,parent}) => {
            const x = lane(fromID), y = lane(toID);
            const elapsed = ms(step.at - origin);
            const delay = parent && step.at > parent.at ? '+' + ms(step.at - parent.at) : '';
            const detail = [step.entered?.at(-1), delay].filter(Boolean).join(' · ');
            const description = [elapsed, caption(fromID), label, x !== y && caption(toID), detail].filter(Boolean).join(' · ');
            return `<button class="wf-step ${fault ? 'wf-fault' : ''}" data-cmd="detail" data-id="${h(step.id)}"
                aria-label="${h(description)}" title="${h(description)}">
              <time>${elapsed}</time>
              <span class="wf-path">
                <i style="left:${Math.min(x,y)}%;width:${Math.abs(x-y)}%" class="${x === y ? 'wf-self' : x < y ? 'wf-right' : 'wf-left'}"></i>
                <span style="left:${(x+y)/2}%">${h(label)}</span>
                <small style="left:${y}%">${h(detail)}</small>
              </span>
            </button>`;
          }).join('')}
        </div>` : `<p>${empty}</p>`}</div></section>`;
  }

  panel(title,body) {
    this.dialog.scrollTop = 0;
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
    const actors = [...s.actors.values()].filter(a => a.ended == null);
    const drivers = actors.filter(a => s.part(a.group)?.kind === 'driver' && (!id || id === a.id));
    const take = new Set(this.commands.filter(c => ['processor.take','driver.take'].includes(c.name)).map(c => c.args.actor));
    const services = actors.filter(a => s.part(a.group)?.kind === 'processor' && (take.has(a.id) || s.taken.has(a.id) ||
      [...s.choices.values()].some(q => q.actor === a.id)));
    const row = a => {
      const taken = s.taken.has(a.id);
      const driver = s.part(a.group).kind === 'driver';
      const pending = [...s.choices.values()].some(q => q.actor === a.id);
      const quick = this.quick(a,true);
      const compose = this.help.charts?.[a.chart]?.controls?.compose;
      const events = this.commands.filter(c => c.name === 'driver.send' && c.args.actor === a.id && c.args.event !== compose);
      const schema = c => this.catalog?.events?.[a.chart]?.[c.args.event];
      const technical = events.filter(c => schema(c)?.['x-internal']);
      const show = c => button('event',schema(c)?.title || human(c.args.event), 'square-pen',this.commands.indexOf(c));
      return `<section class="actRow"><h3>${h(a.name || a.chart)} <span>${h(a.configuration.at(-1))}</span></h3>
        ${id && this.view === 'engine' ? button('focus','Zoom to actor','orbit',a.id) : ''}
        ${quick}
        ${!pending ? events.filter(c => !technical.includes(c)).map(show).join('') : ''}
        ${driver && !pending && (taken || take.has(a.id)) ? button('ask','Choose at next turn','hand',a.id) : ''}
        ${!driver && take.has(a.id) ? button('take','Choose next reply','hand',a.id) : ''}
        ${taken ? button('release','Return control','undo-2',a.id) : ''}
        ${technical.length && !pending ? `<details><summary>Internal events</summary>
          ${technical.map(show).join('')}</details>` : ''}</section>`;
    };
    this.panel('Simulation actions',`<p>Direct actions run now. Asking for the next turn advances time for all participants.</p>
      ${drivers.map(row).join('')}${!id && services.length ? '<h2>Service replies</h2>' + services.map(row).join('') : ''}`);
  }

  route(id) {
    const s = this.s, l = s.links.get(id);
    if (!l) return;
    const processor = s.part(l.to);
    const once = s.actors.get(l.actor)?.variables?.once;
    this.dialog.querySelector('.settings').innerHTML = `
      <p>${h(l.from || 'Any caller')} ${icon('arrow-right')} ${h(l.to)} · ${h(l.condition)}</p>
      ${l.chart === 'link' ? `<h3>Next matching request</h3>
      ${once ? `<p class="warn">${h(once.event || 'Any event')} ${icon('arrow-right')} ${h(once.outcome)}</p>` : ''}
      <div class="schema-editor fault-input"></div><datalist id="requests"></datalist>
      ${button('arm','Apply once','zap',id,'primary')}` : ''}
      <h3>Persistent condition</h3>${Object.keys(CONDITION).map(c => button('condition',human(c),CONDITION[c].icon,c,c === l.condition ? 'primary' : '')).join('')}`;
    const host = this.dialog.querySelector('.fault-input');
    if (host) {
      const schema = this.catalog.commands['link.once'];
      this.fault = fieldTree({...schema,properties:{...schema.properties,link:{const:id}}},{event:once?.event});
      host.append(this.fault.element);
      const event = host.querySelector('input');
      event.setAttribute('list','requests');
      event.id = 'eventName';
      host.querySelector('select').id = 'outcome';
    }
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
    const system = id.split('/')[0];
    const current = s.mode === 'live' && actor.ended == null && s.readableSystems.has(system);
    const events = s.stepList.filter(step => step.actor === id).slice(-6).reverse();
    const trail = events.map(step => button('detail', clock(step.at) + ' · ' + this.eventLabel(actor,step.event), 'activity', step.id)).join('');
    const config = states => states?.length ? states.map(state => `<span class="state">${h(human(state))}</span>`).join(icon('chevron-right')) : 'State not reported';
    const quick = this.quick(actor);
    this.panel(s.mode === 'live' ? identity(actor,this.help.charts) : human(actor.name || identity(actor,this.help.charts)), `
      ${quick}
      ${s.mode === 'simulation' && s.part(actor.group)?.kind === 'driver' ? button('actions',quick ? 'More actions' : 'Choose action','hand',id,quick ? '' : 'primary') : ''}
      ${s.mode === 'simulation' ? button('faults','Faults','zap',id) : ''}
      ${button('drill','Explore states','orbit',id)}${button('lane','Follow in waterfall','activity',id)}
      <section class="reading"></section>
      <h3>Recent activity</h3>${trail || '<p>No recent events in this window</p>'}`);
    // Lift the actor into the inspection HUD, retaining its place in the sky.
    const origin = this.app.canvas.bodies.get('actor:' + id)?.at;
    const portrait = document.createElement('verify-body');
    const look = s.look(s.part(actor.group));
    portrait.setAttribute('kind','planet');
    portrait.setAttribute('icon',look.icon);
    portrait.color = look.fill;
    portrait.depth = 1;
    this.dialog.querySelector('.panelHead').prepend(portrait);
    portrait.place(0,0,24);
    if (origin && !matchMedia('(prefers-reduced-motion: reduce)').matches) {
      const target = portrait.getBoundingClientRect();
      portrait.animate([
        {transform:'translate('+(origin.x-target.x)+'px,'+(origin.y-target.y)+'px) scale(.5)'},
        {transform:'translate(0,0) scale(1)'}
      ], {duration:380,easing:'ease-out'});
    }
    const reading = this.dialog.querySelector('.reading');
    const observed = `<p>Last observed · ${h(actor.chart)}</p>${config(actor.configuration)}`;
    if (!current) {
      const data = actor.variables ? present(actor.variables,meta) : '<p>No variables recorded for this participant.</p>';
      reading.innerHTML = quick ? '<details><summary>'+icon('chevron-right')+'Driver state</summary>'+observed+data+'</details>' : observed+data;
      return;
    }
    reading.innerHTML = observed + '<p role="status">Requesting current state…</p>';
    // Update the original reading only. A later tap may have opened another actor.
    fetch('/live/api/snapshot?actor=' + encodeURIComponent(id), { cache: 'no-store', signal: AbortSignal.timeout(11000) })
      .then(r => r.json()).then(result => {
        if (!reading.isConnected) return;
        if (result.actor !== id || !result.variables) throw new Error();
        reading.innerHTML = `<p>${h(human(system))} · Read at ${h(new Date(result.at).toLocaleTimeString())}</p>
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
        case 'system-help': {
          const system = galaxies(s).find(g => g.id === id);
          return this.panel(system?.label ?? human(id),'<div class="manual">'+formatted(this.help.systems?.[id])+'</div>');
        }
        case 'drill': return await this.drill(a);
        case 'up': {
          const depth = this.depth;
          if (depth.path.length) depth.page = depth.path.pop().previousPage;
          else this.depth = null;
          return this.show('overview');
        }
        case 'state':
        case 'deeper': {
          const depth = this.depth, state = depth?.chart.byID.get(id);
          if (!state) return;
          if (cmd === 'deeper' && state.children.length) {
            close();
            depth.path.push({...state,previousPage:depth.page});
            depth.page = 0;
            return this.show('overview');
          }
          const more = state.children.length && depth.path.at(-1)?.id !== id ? button('deeper','Explore substates','orbit',id) : '';
          const actor = depth.actor, help = this.help.charts?.[actor.chart];
          const canAct = s.mode === 'simulation' && s.part(actor.group)?.kind === 'driver' && !this.answers(actor);
          this.commands = canAct ? await s.commands() : [];
          const launch = event => {
            const index = this.commands.findIndex(c => c.name === 'driver.send' && c.args.actor === actor.id && c.args.event === event);
            const schema = this.catalog.events?.[actor.chart]?.[event];
            return index < 0 || !schema || schema['x-internal'] || event === help?.controls?.compose ? '' :
              button('event',schema.title || human(event),'square-pen',index);
          };
          return this.panel(human(id),this.quick(actor,true)+more+describe(state,help,launch));
        }
        case 'home':
          this.depth = null;
          this.cluster = this.system = null;
          this.pages.clear();
          return this.show('overview');
        case 'system':
        case 'cluster':
        case 'unfold':
          this.system = cmd === 'cluster' ? galaxies(s).find(g => g.groups.some(c => c.id === id))?.id : id;
          this.cluster = cmd === 'cluster' ? id : null;
          this.pages.clear();
          this.main.querySelector('.cosmos').scrollTop = 0;
          return this.show('overview');
        case 'next':
        case 'previous':
          if (this.depth) {
            this.depth.page += cmd === 'next' ? 1 : -1;
            return this.show('overview');
          }
          this.pages.set(id,Math.max(0,(this.pages.get(id)||0)+(cmd==='next'?1:-1)));
          return this.render();
        case 'trace': this.start = this.task = null; return trace();
        case 'play': return await this.run('clock.run',{speed:s.mode === 'fuzz' ? 100 : 10});
        case 'pause': return await this.run('clock.pause');
        case 'step': return await this.run('clock.step');
        case 'reset': return await this.run('rewind',{at:0,before:0});
        case 'seed': return await this.run('fuzz.next');
        case 'keep': await this.run('finding.keep'); return this.notify('Saved for regression testing');
        case 'focus': close(); this.show('engine'); if (!id) return; return requestAnimationFrame(() => this.app.canvas.goToActor(id,{open:false}));
        case 'inspect': return this.inspect(a);
        case 'lane': this.task = null; this.focusLane = a.id; this.start = null; close(); return this.show('waterfall');
        case 'finding': {
          const f = await s.finding(Number(id));
          this.show('engine');
          this.app.canvas.showPath(f);
          return this.app.story.tell(f,s);
        }
        case 'detail': {
          const step = s.steps.get(id);
          if (!step) return this.notify('Step is outside the retained history');
          return this.panel(this.eventLabel(s.actors.get(step.actor),step.event),`
            ${s.steps.has(step.cause) ? button('detail','Previous cause','corner-up-left',step.cause) : ''}
            ${s.actors.has(step.actor) ? button('focus','Zoom to actor','orbit',step.actor) : ''}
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
          const doc = this.catalog.events[s.actors.get(c.args.actor)?.chart]?.[c.args.event];
          if (doc && (doc.oneOf || doc.$ref || doc.additionalProperties || Object.keys(doc.properties ?? {}).length)) return await this.edit(c);
          await this.run(c.name,c.args);
          close();
          return this.notify(c.title);
        }
        case 'faults': {
          if (s.clock.running) await this.run('clock.pause');
          const links = [...s.links.values()];
          this.scenarios = (await s.commands()).filter(c => c.name === 'processor.send');
          this.panel('Inject a fault',`${this.scenarios.length ? '<h3>Service behavior</h3>' + this.scenarios.map((c,i) => button('scenario',c.title,null,i)).join('') : ''}<label>Connection<select id="route">${links.map(l => option(l.id,l.id)).join('')}</select></label><div class="settings"></div>`);
          const nearby = a && links.find(l=>l.from === a.group || l.to === a.group || l.id.startsWith(a.group.split('.')[0]+'.'));
          if (nearby) this.dialog.querySelector('#route').value = nearby.id;
          return this.route(nearby?.id || links[0]?.id);
        }
        case 'condition': await this.run('link.condition',{link:select('#route'),condition:id}); close(); return;
        case 'arm': {
          const fault = this.fault.read();
          await this.run('link.once',{...fault,event:fault.event?.trim() || ''});
          close();
          return this.notify(fault.outcome === null ? 'Intervention cleared' : 'Armed on ' + id);
        }
        case 'record': {
          const record = this.task && receipt(s,this.task).record;
          if (!record) return this.notify('The record is outside retained history.');
          const {record:display,match} = this.task.rule.receipt;
          const heading = (display.label || 'Record')+' · '+human(record.key);
          const markdown = record.data[display.field];
          if (display.format !== 'markdown' || typeof markdown !== 'string') return this.panel(heading,present(record.data));
          let title = markdown.match(/^title: (.+)$/m)?.[1] || human(record.key);
          if (title.startsWith('"')) { try { title = JSON.parse(title); } catch {} }
          const lines = markdown.replace(/^---\n[\s\S]*?\n---\n/,'').trim().split(/\n{2,}/);
          return this.panel(heading,`<div class="manual">
            <span class="state">${h(human(record.data[display.status]))}</span><h2>${h(title)}</h2>
            ${lines.map(line => line.startsWith('## ') ? '<h3>'+h(line.slice(3))+'</h3>' : '<p>'+h(line)+'</p>').join('')}
            <small>${match ? h(human(match))+' '+h(record.data[match])+' · ' : ''}${clock(record.at)}</small></div>`);
        }
        case 'shortcut': {
          const [actorID,event,key] = JSON.parse(id);
          if (s.mode !== 'simulation') return;
          if (s.clock.running) await this.run('clock.pause');
          const actor = s.actors.get(actorID);
          const item = shortcuts(s,actor,this.help).find(t => t.key === key && t.rule.event === event);
          if (!item) {
            if (actor) this.inspect(actor);
            return this.notify('The available actions changed. Choose again.');
          }
          const task = taskFor(s,actor,this.help,item.command.args.value ?? item.command.args);
          const start = s.stepList.at(-1)?.id;
          await this.run(item.command.name,item.command.args);
          this.task = task;
          this.start = start;
          trace();
          return;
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
        case 'custom': {
          const event = this.help.charts?.[a?.chart]?.controls?.compose;
          const command = (await s.commands()).find(c => c.name === 'driver.send' && c.args.actor === id && c.args.event === event);
          return await this.edit(command);
        }
        case 'event': return await this.edit(this.commands[id]);
        case 'choose': {
          const [question,index] = JSON.parse(id);
          const pending = s.choices.get(question);
          if (!pending?.options[index]) return this.notify('That question has already been answered.');
          const {value} = pending.options[index];
          const task = taskFor(s,s.actors.get(pending.actor),this.help,value ?? {});
          const start = s.stepList.at(-1)?.id;
          await this.run('choice.answer',{id:question,value});
          this.task = task;
          this.start = start;
          trace();
          return;
        }
      }
    } finally { this.busy = false; }
  }
}
customElements.define('verify-desk',VerifyDesk);
