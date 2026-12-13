import { iconSVG } from '../lib/icons.js';

// <verify-icon name="wifi-off">: one Lucide icon, inline, in currentColor.
class VerifyIcon extends HTMLElement {
  static observedAttributes = ['name'];
  attributeChangedCallback() {
    const name = this.getAttribute('name');
    iconSVG(name).then((svg) => { if (this.getAttribute('name') === name) this.innerHTML = svg; });
  }
}
customElements.define('verify-icon', VerifyIcon);
