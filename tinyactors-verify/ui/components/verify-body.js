import './verify-icon.js';

// <verify-body kind="star|planet|question" icon="…">: one body in the sky: a
// part (star), an actor (planet) or a question for a person. The canvas places it;
// it shows its icon when it is big enough and its name under it, flares when it takes a step, and
// rings while a promise it keeps is broken. Its colour is --body.
class VerifyBody extends HTMLElement {
  static observedAttributes = ['icon'];
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = '<div class="halo"></div><div class="disc"><verify-icon></verify-icon></div><div class="pulse"></div><span class="name"></span>';
    this.icon = this.querySelector('verify-icon');
    this.attributeChangedCallback();
  }
  attributeChangedCallback() { this.icon?.setAttribute('name', this.getAttribute('icon') ?? ''); }

  place(x, y, r) {
    this.at = { x, y, r };
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`;
    const size = Math.round(r * 2);
    if (size !== this.size) {
      this.size = size;
      this.style.setProperty('--size', `${size}px`);
      this.toggleAttribute('small', size < 20);
      this.toggleAttribute('tiny', size < 7);
    }
  }
  // The name the chart or the world gives it, under the body; alpha fades it with zoom and depth.
  // The canvas's label layout (lib/labels.js) then places it, or hides it where it would cover another.
  label(text, alpha) {
    const el = this.querySelector('.name');
    if (!el) return;
    if (el.textContent !== text) { el.textContent = text; this.nameSize = undefined; }
    this.nameAlpha = alpha;
  }
  // The name's size, measured once per text and font.
  get nameBox() {
    const el = this.querySelector('.name');
    if (!this.nameSize && el && el.textContent) { const r = el.getBoundingClientRect(); if (r.width) this.nameSize = { w: r.width, h: r.height }; }
    return this.nameSize ?? { w: (el?.textContent.length ?? 0) * 7, h: 15 };
  }
  // Where the layout put it: an offset of its centre-top from the body's centre, or hidden.
  setName(dx, dy, shown) {
    const el = this.querySelector('.name');
    if (!el) return;
    const a = shown ? this.nameAlpha : 0;
    const key = `${dx.toFixed(0)},${dy.toFixed(0)},${a.toFixed(2)}`;
    if (key === this._name) return;
    this._name = key;
    el.style.setProperty('--lx', `${dx.toFixed(0)}px`);
    el.style.setProperty('--ly', `${dy.toFixed(0)}px`);
    el.style.opacity = a.toFixed(2);
    el.hidden = a < 0.02;
  }
  // How far it steps back behind the level in focus: 1 in front, 0 gone.
  set depth(d) { const v = d.toFixed(2); if (v !== this._depth) { this._depth = v; this.style.setProperty('--depth', v); } }
  set color(c) { if (c !== this._color) { this._color = c; this.style.setProperty('--body', c); } }

  // A step was taken here: a ring leaves the body (red for a failure).
  pulse(failure = false) {
    const ring = this.querySelector('.pulse');
    if (!ring) return;
    ring.classList.toggle('failure', failure);
    ring.classList.remove('go');
    void ring.offsetWidth; // restart the animation
    ring.classList.add('go');
  }
  // A promise was broken here: rings for a while.
  alarm(ms = 8000) {
    this.setAttribute('alarm', '');
    clearTimeout(this.alarmTimer);
    this.alarmTimer = setTimeout(() => this.removeAttribute('alarm'), ms);
  }
}
customElements.define('verify-body', VerifyBody);
