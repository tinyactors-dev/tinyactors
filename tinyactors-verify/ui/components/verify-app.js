import './verify-desk.js';
import './verify-canvas.js';
import './verify-icon.js';
import './verify-palette.js';
import './verify-timeline.js';
import './verify-actions.js';
import './verify-inspector.js';
import './verify-story.js';
import './verify-chart.js';
import { forgetCharts } from '../lib/charts.js';
import { Store } from '../lib/store.js';
import { Theater } from '../lib/theater.js';
import { CONDITION } from '../lib/colors.js';

const duration = (ms) => (ms < 60_000 ? `${(ms / 1000).toFixed(1)} s` : `${Math.floor(ms / 60_000)} min ${Math.round((ms % 60_000) / 1000)} s`);

// <verify-app>: the whole picture, put together: the canvas, the timeline
// and the command palette, over one store (the server's world and stream)
// and one theater (when the picture shows each step).
class VerifyApp extends HTMLElement {
  async connectedCallback() {
    this.innerHTML = `<verify-desk></verify-desk><verify-canvas></verify-canvas>
      <div class="corner"><button type="button" class="home" title="Whole world (Esc)" aria-label="Whole world"><verify-icon name="orbit"></verify-icon></button><span class="online" title="Stream"></span><button type="button" class="clock" title="Time"><verify-icon name="clock"></verify-icon><span></span></button><button type="button" class="chart" title="Its chart (C)" aria-label="Its chart" hidden><verify-icon name="workflow"></verify-icon></button></div>
      <verify-timeline></verify-timeline><verify-story></verify-story><verify-inspector></verify-inspector><verify-chart></verify-chart><verify-actions></verify-actions><verify-palette></verify-palette>`;
    const canvas = this.querySelector('verify-canvas');
    const palette = this.querySelector('verify-palette');
    const timeline = this.querySelector('verify-timeline');
    const store = new Store();
    const theater = new Theater(store);
    const actions = this.querySelector('verify-actions');
    const inspector = this.querySelector('verify-inspector');
    const story = this.querySelector('verify-story');
    const chart = this.querySelector('verify-chart');
    Object.assign(this, { store, theater, canvas, palette, timeline, actions, inspector, story, chart });
    chart.bind(store, theater);
    window.verify = this; // for the console, and for screenshots

    store.addEventListener('world', () => forgetCharts());
    await store.load().catch((error) => { console.error('verify: /api/world', error); });
    document.title = `Verify · ${store.name}`;
    canvas.attach(store, theater);
    timeline.attach(store, theater);
    const desk = this.querySelector('verify-desk');
    desk.attach(this);
    store.connect();
    store.addEventListener('connection', (e) => this.querySelector('.online').toggleAttribute('on', e.detail));

    // actions on the things themselves: a link's conditions around its badge, a person's buttons beside them
    canvas.addEventListener('link', async (e) => {
      if (store.mode === 'live' || store.mode === 'fuzz') return;
      const { link, x, y } = e.detail;
      const current = store.links.get(link)?.condition;
      const commands = (await store.commands()).filter((c) => c.name === 'link.condition' && c.args?.link === link);
      const up = { name: 'link.condition', args: { link, condition: current }, icon: CONDITION[current]?.icon, title: current };
      this.actions.open({ x, y, ring: true, items: [up, ...commands].map((c) => ({ icon: c.icon, label: c.args.condition, on: c.args.condition === current, run: () => this.#act(c) })) });
    });
    canvas.addEventListener('driver', async (e) => {
      if (store.mode === 'live' || store.mode === 'fuzz') return;
      const { actor, x, y } = e.detail;
      if (store.mode === 'simulation') return desk.act('actions',actor).catch(error => desk.notify(error.message));
      const all = await store.commands();
      // what a person can do as this driver: answer its open question (its chart's own choices, publish orders),
      // then take it over or let it go. The raw events its chart accepts stay in the palette: sent bare, without
      // the data its chart expects, they break it. One it acts for with no question yet: time runs until it asks.
      const mine = (c) => String(c.target ?? c.args?.actor) === String(actor) || (c.name === 'choice.answer' && String(store.choices.get(c.args?.id)?.actor) === String(actor));
      const order = { 'choice.answer': 0, 'driver.take': 1, 'driver.release': 2 };
      const items = all.filter((c) => c.name in order && mine(c)).sort((a, b) => order[a.name] - order[b.name])
        .map((c) => ({ icon: c.icon ?? 'hand', label: c.title.slice(c.title.indexOf(': ') + 2), run: () => this.#act(c) }));
      const asks = () => [...store.choices.values()].some((c) => String(c.actor) === String(actor));
      if (store.taken.has(String(actor)) && !asks()) items.unshift({ icon: 'fast-forward', label: 'until it asks', run: async () => {
        for (let i = 0; i < 400 && !asks(); i++) {
          if (!(await store.run('clock.next', {}).catch(() => undefined))?.ok) break;
          await new Promise((resolve) => setTimeout(resolve, 60)); // the stream brings the question just after the answer
        }
      } });
      const who = store.actors.get(actor);
      const head = { icon: store.look(store.part(who?.group)).icon, label: who?.name ?? who?.chart, on: true, run: () => canvas.goToActor(actor) };
      this.actions.open({ x, y, items: [head, ...(items.length ? items : [{ icon: 'hourglass', label: 'nothing to do now', run: () => {} }])] });
    });
    // a question for a driver a person acts for: its answers open beside it, and the clock waits
    store.addEventListener('choice', (e) => {
      if (desk.view !== 'engine' || desk.dialog?.open) return;
      const q = e.detail;
      if (!store.taken?.has(String(q.actor)) || this.actions.isOpen) return;
      const p = canvas.scene.pos.get(q.actor) ?? canvas.scene.layout.of.get(store.actors.get(q.actor)?.group);
      if (!p) return;
      const [px, py] = canvas.camera.toScreen(p.x, p.y);
      canvas.dispatchEvent(new CustomEvent('driver', { detail: { actor: q.actor, x: px, y: py } }));
    });
    canvas.addEventListener('data', (e) => { const a = store.actors.get(e.detail.actor); if (a) { if (store.mode === 'live') desk.inspect(a); else this.inspector.show(a); } });
    store.addEventListener('data', (e) => { if (this.inspector.isOpen && this.inspector.actor?.id === e.detail.actor) this.inspector.show(this.inspector.actor); });
    this.querySelector('.clock').addEventListener('click', async (e) => {
      const r = e.currentTarget.getBoundingClientRect();
      const commands = (await store.commands()).filter((c) => c.group === 'time');
      this.actions.open({ x: r.right - 16, y: r.bottom + 60, items: commands.map((c) => ({ icon: c.icon, label: c.title, run: () => time(c) })) });
    });
    const clock = () => { this.querySelector('.clock span').textContent = duration(store.clock.now); this.querySelector('.clock').toggleAttribute('running', !!store.clock.running); };
    store.addEventListener('clock', clock); store.addEventListener('step', clock); store.addEventListener('world', clock); clock();
    canvas.addEventListener('choice', (e) => this.openPalette({ choice: e.detail.choice }));
    canvas.addEventListener('path', (e) => timeline.showPath(e.detail));
    timeline.addEventListener('choice', () => {
      const q = [...store.choices.values()].at(-1);
      if (q) { canvas.goToActor(q.actor, { open: false }); this.openPalette({ choice: q.id }); }
    });
    timeline.addEventListener('actor', (e) => canvas.goToActor(e.detail.actor));
    timeline.addEventListener('palette', () => this.openPalette());
    // time: a step is one turn of the host, played a step at a time; the next step waits until it is played
    const time = async (command) => {
      if (command.name === 'clock.step') {
        if (theater.playing) return;
        theater.stepping();
        timeline.toggleAttribute('stepping', true);
      }
      await store.run(command.name, command.args).catch((error) => console.error('verify:', error));
      timeline.refresh();
    };
    timeline.addEventListener('time', (e) => time(e.detail.command));
    theater.addEventListener('played', () => { timeline.removeAttribute('stepping'); timeline.refresh(); });
    // a finding: its cause, the path the server computed, lit across the picture (again: off)
    // a finding: the run's own, or else the world's kept one replayed; its cause told step by step
    timeline.addEventListener('findings', () => this.openFinding());
    story.addEventListener('step', (e) => { canvas.tellStep(e.detail.step, e.detail.actor); chart.tell(store.steps.get(e.detail.step) ?? [...(story.story?.rows ?? []), story.story?.decisive].find((r) => r?.step === e.detail.step)); });
    // from a person's choice in the story: act in their place from here on
    story.addEventListener('take', async (e) => {
      const take = (await store.commands()).find((c) => c.name === 'driver.take' && String(c.args?.actor) === String(e.detail.actor));
      if (take) await this.#act(take);
      story.close();
      canvas.goToActor(e.detail.actor, { open: false });
    });
    story.addEventListener('close', () => canvas.showPath(undefined));
    canvas.addEventListener('path', (e) => { if (!e.detail) story.close(); });
    palette.addEventListener('run', (e) => this.#ran(e.detail.command));
    this.querySelector('.home').addEventListener('click', () => canvas.up());
    // the chart of the actor in focus: the C key, or this button (a phone has no keys)
    const openChart = () => { chart.toggle(canvas.selected ?? canvas.path?.now ?? canvas.focus); if (chart.isOpen) canvas.aside(chart.actor, chart.getBoundingClientRect()); };
    const chartButton = this.querySelector('.corner .chart');
    chartButton.addEventListener('click', openChart);
    canvas.addEventListener('select', (e) => { chartButton.hidden = !e.detail.actor; });

    addEventListener('keydown', (e) => {
      if (desk.view !== 'engine' || desk.dialog?.open) return;
      if ((e.key === 'k' && (e.metaKey || e.ctrlKey)) || (e.key === '/' && !palette.isOpen && document.activeElement?.tagName !== 'INPUT')) {
        e.preventDefault();
        palette.isOpen ? palette.close() : this.openPalette();
      } else if (e.key === 'Escape' && !palette.isOpen) canvas.up();
      // C: the chart of the actor in focus (selected, else the one the story tells, else the one zoomed to)
      else if ((e.key === 'c' || e.key === 'C') && !e.metaKey && !e.ctrlKey && !e.altKey && !palette.isOpen && !['INPUT', 'TEXTAREA'].includes(document.activeElement?.tagName)) {
        openChart();
      }
    });
  }

  // A command run from a thing on the canvas: the beckoning stops, and the picture follows what it acted on.
  async #act(command) {
    this.canvas.acted = true;
    await this.store.run(command.name, command.args).catch((error) => console.error('verify:', error));
    if (command.name === 'driver.take') this.store.taken.add(String(command.args.actor));
    if (command.name === 'driver.release') this.store.taken.delete(String(command.args.actor));
    this.#ran(command);
  }

  // The run's latest finding, or the world's first kept one, replayed to it; told step by step. Again: off.
  async openFinding() {
    const { store, canvas, story } = this;
    if (story.isOpen) return story.close();
    if (!store.findings.length && store.kept.length && store.mode === 'simulation') {
      // replaying a kept finding takes seconds: the button says so while it does
      const button = this.querySelector('verify-timeline .findings');
      if (button?.hasAttribute('busy')) return;
      button?.setAttribute('busy', '');
      try {
        await store.replayFinding(store.kept[0].id);
        await new Promise((resolve) => setTimeout(resolve, 400)); // the picture lays the new world out
      } catch (error) {
        this.querySelector('verify-desk').notify(error.message);
        return;
      } finally {
        button?.removeAttribute('busy');
      }
    }
    const f = await store.finding();
    if (!f) return;
    canvas.showPath(f);
    story.tell(f, store);
  }

  // From a link's badge: its faults first. From a question: only its answers.
  openPalette({ link, choice } = {}) {
    const { store, canvas } = this;
    if (store.mode === 'live') return;
    const linkActor = link && store.links.get(link)?.actor;
    const only = choice && ((c) => c.name === 'choice.answer' && c.args?.id === choice);
    this.palette.open({ store, targets: [linkActor, canvas.selected, canvas.focus], only });
  }

  // After a command: the picture goes to what it acted on, if that is off screen.
  #ran(command) {
    const { canvas, store } = this;
    if (!command.target) return;
    const link = [...store.links.values()].find((l) => l.actor === command.target);
    const at = link ? canvas.scene.layout.links.get(link.id) : canvas.scene.pos.get(command.target);
    if (!at) return;
    const [x, y] = canvas.camera.toScreen(at.x, at.y);
    if (x < 60 || y < 60 || x > canvas.camera.w - 60 || y > canvas.camera.h - 140) canvas.camera.flyTo({ x: at.x, y: at.y }, canvas.camera.s, 800);
  }
}
customElements.define('verify-app', VerifyApp);
