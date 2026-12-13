import './verify-canvas.js';
import './verify-chart.js';
import './verify-icon.js';
import './verify-palette.js';
import './verify-timeline.js';
import { forgetCharts } from '../lib/charts.js';
import { Store } from '../lib/store.js';
import { Theater } from '../lib/theater.js';

// <verify-app>: the whole picture, put together: the canvas, the chart
// overlay of the actor in focus, the timeline and the command palette, over
// one store (the server's world and stream) and one theater (when the
// picture shows each step).
class VerifyApp extends HTMLElement {
  async connectedCallback() {
    this.innerHTML = `<verify-canvas></verify-canvas><verify-chart></verify-chart>
      <div class="corner"><button type="button" class="home" title="Whole world (Esc)"><verify-icon name="orbit"></verify-icon></button>
        <button type="button" class="open-chart" title="The whole chart (C)" hidden><verify-icon name="workflow"></verify-icon></button><span class="online" title="Stream"></span></div>
      <verify-timeline></verify-timeline><verify-palette></verify-palette>`;
    const canvas = this.querySelector('verify-canvas');
    const chart = this.querySelector('verify-chart');
    const palette = this.querySelector('verify-palette');
    const timeline = this.querySelector('verify-timeline');
    const store = new Store();
    const theater = new Theater(store);
    Object.assign(this, { store, theater, canvas, chart, palette });
    window.verify = this; // for the console, and for screenshots

    store.addEventListener('world', () => forgetCharts(), { once: false });
    await store.load().catch((error) => { console.error('verify: /api/world', error); });
    document.title = `Verify · ${store.name}`;
    canvas.attach(store, theater);
    timeline.attach(store, theater);
    store.connect();
    store.addEventListener('connection', (e) => this.querySelector('.online').toggleAttribute('on', e.detail));

    // The chart, with its names, is there when asked for: the button, or C, while an actor is in focus.
    const openChart = this.querySelector('.open-chart');
    const toggleChart = () => (chart.actor ? chart.hide() : chart.show(store, store.actors.get(canvas.focus)));
    openChart.addEventListener('click', toggleChart);
    canvas.addEventListener('focus', (e) => {
      openChart.hidden = !e.detail.actor;
      if (!e.detail.actor) chart.hide();
      else if (chart.actor) chart.show(store, store.actors.get(e.detail.actor));
    });
    canvas.addEventListener('shown', (e) => chart.apply(e.detail.step));
    canvas.addEventListener('link', (e) => this.openPalette({ link: e.detail.link }));
    canvas.addEventListener('choice', (e) => this.openPalette({ choice: e.detail.choice }));
    timeline.addEventListener('choice', () => {
      const q = [...store.choices.values()].at(-1);
      if (q) { canvas.goToActor(q.actor, 1.4); this.openPalette({ choice: q.id }); }
    });
    chart.addEventListener('send', async (e) => {
      const commands = await store.commands();
      const c = commands.find((x) => x.target === e.detail.actor && x.args?.event === e.detail.event);
      if (c) store.run(c.name, c.args);
    });
    timeline.addEventListener('actor', (e) => canvas.goToActor(e.detail.actor));
    timeline.addEventListener('palette', () => this.openPalette());
    timeline.addEventListener('findings', () => {
      const f = store.findings.at(-1);
      if (f) canvas.goToActor(f.actor, 1.6);
    });
    palette.addEventListener('run', (e) => this.#ran(e.detail.command));
    this.querySelector('.home').addEventListener('click', () => canvas.up());

    addEventListener('keydown', (e) => {
      if ((e.key === 'k' && (e.metaKey || e.ctrlKey)) || (e.key === '/' && !palette.isOpen && document.activeElement?.tagName !== 'INPUT')) {
        e.preventDefault();
        palette.isOpen ? palette.close() : this.openPalette();
      } else if (e.key === 'Escape' && !palette.isOpen) { if (chart.actor) chart.hide(); else canvas.up(); }
      else if (e.key === 'c' && !palette.isOpen && canvas.focus) toggleChart();
    });
  }

  // From a link's badge: its faults first. From a question: only its answers.
  openPalette({ link, choice } = {}) {
    const { store, canvas } = this;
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
    if (x < 60 || y < 60 || x > canvas.camera.w - 60 || y > canvas.camera.h - 120) canvas.camera.flyTo({ x: at.x, y: at.y }, canvas.camera.s, 800);
  }
}
customElements.define('verify-app', VerifyApp);
