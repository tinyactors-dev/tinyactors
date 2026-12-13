import '@tinyactors/scxmljs/view';
import './verify-icon.js';
import { chartModel, MirrorSession } from '../lib/charts.js';

// <verify-chart>: on request, the focused actor's whole chart, drawn by scxmljs's
// <scxml-view> as a glass overlay over the sky, its active states and the
// transitions it just took lit as the picture shows each step. It runs
// nothing: a MirrorSession replays the stream. A click on a transition's
// label runs the command that sends that event, when there is one.
//   show(store, actor)   apply(step)   hide()
class VerifyChart extends HTMLElement {
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = `<header><verify-icon class="kind"></verify-icon><span class="spacer"></span>
      <button type="button" class="close" title="Close (Esc)"><verify-icon name="x"></verify-icon></button></header>
      <scxml-view warnings="off" announce="off" direction="auto" autostart="false"></scxml-view>`;
    this.view = this.querySelector('scxml-view');
    this.querySelector('.close').addEventListener('click', () => this.hide());
    this.view.addEventListener('scxml-send', (e) => {
      e.preventDefault();
      this.dispatchEvent(new CustomEvent('send', { bubbles: true, detail: { actor: this.actor?.id, event: e.detail.name } }));
    });
    this.hidden = true;
  }

  show(store, actor) {
    if (!actor) return this.hide();
    if (this.actor?.id === actor.id && this.session) return;
    this.actor = actor;
    const look = store.look(store.part(actor.group));
    this.style.setProperty('--body', look.fill);
    this.querySelector('.kind').setAttribute('name', look.icon);
    this.querySelector('header').title = `${actor.chart} (${actor.group})`;
    const attach = (model) => {
      if (this.actor !== actor) return;
      this.session?.dispose();
      this.session = new MirrorSession(model, actor.shown ?? actor.configuration);
      this.view.session = this.session;
      this.hidden = false;
      requestAnimationFrame(() => this.classList.add('in'));
    };
    const model = chartModel(store, actor.chart, attach);
    if (model) attach(model);
  }
  apply(step) { if (step.actor === this.actor?.id) this.session?.apply(step); }
  hide() {
    this.actor = undefined;
    this.classList.remove('in');
    this.session?.dispose(); this.session = undefined;
    clearTimeout(this.hideTimer);
    this.hideTimer = setTimeout(() => { if (!this.actor) this.hidden = true; }, 250);
  }
}
customElements.define('verify-chart', VerifyChart);
