import './verify-icon.js';

// <verify-body kind="star|planet|moon" icon="…">: one body in the sky: a
// part (star), an actor (planet) or a state (moon). The canvas places it;
// it shows its icon when it is big enough, flares when it takes a step, and
// rings while a promise it keeps is broken. Its colour is --body.
class VerifyBody extends HTMLElement {
  static observedAttributes = ['icon'];
  connectedCallback() {
    if (this.firstChild) return;
    this.innerHTML = '<div class="halo"></div><div class="disc"><verify-icon></verify-icon></div><div class="pulse"></div>';
    this.icon = this.querySelector('verify-icon');
    this.attributeChangedCallback();
  }
  attributeChangedCallback() { this.icon?.setAttribute('name', this.getAttribute('icon') ?? ''); }

  place(x, y, r) {
    this.style.transform = `translate(${x.toFixed(1)}px, ${y.toFixed(1)}px)`;
    const size = Math.round(r * 2);
    if (size !== this.size) {
      this.size = size;
      this.style.setProperty('--size', `${size}px`);
      this.toggleAttribute('small', size < 20);
      this.toggleAttribute('tiny', size < 7);
    }
  }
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
