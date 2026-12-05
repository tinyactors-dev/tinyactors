// <ta-when>: a date that reads as a person says it ("Today", "Yesterday",
// "2d ago", "3w ago"), and the date itself (2026-12-04) on a tap. The page
// renders a disabled button holding an empty relative label and the
// <time>, pressed, so a reader without scripts sees the date itself; this
// fills the label in the reader's language (Intl.RelativeTimeFormat, so the
// component writes no words of its own), shows it and makes the button
// flip between the two (aria-pressed: pressed shows the date itself).

const DAY = 86_400_000;

/** How long ago `date` (YYYY-MM-DD) was on `today`, in the largest unit
    that fits: days under a week, weeks under a month, months under a
    year, then years. A date ahead of today reads as today. */
export function ago(date, today, locale = 'en') {
  const [year, month, day] = date.split('-').map(Number);
  const then = Date.UTC(year, month - 1, day);
  const now = Date.UTC(today.getFullYear(), today.getMonth(), today.getDate());
  const days = Math.max(0, Math.round((now - then) / DAY));
  const [amount, unit] = days < 7 ? [days, 'day']
    : days < 30 ? [Math.floor(days / 7), 'week']
    : days < 365 ? [Math.floor(days / 30), 'month']
    : [Math.floor(days / 365), 'year'];
  // "Today" and "Yesterday" for days; "1w ago", not "Last wk.", beyond.
  const numeric = unit === 'day' ? 'auto' : 'always';
  const text = new Intl.RelativeTimeFormat(locale, { numeric, style: 'narrow' }).format(-amount, unit);
  return text.charAt(0).toLocaleUpperCase(locale) + text.slice(1);
}

class When extends HTMLElement {
  connectedCallback() {
    const button = this.querySelector('button');
    const time = this.querySelector('time');
    const label = this.querySelector('button > span');
    if (!button || !time || !label || this.dataset.ready) return;
    this.dataset.ready = 'true';
    label.textContent = ago(time.dateTime, new Date(), document.documentElement.lang || 'en');
    button.setAttribute('aria-pressed', 'false');
    button.disabled = false;
    button.addEventListener('click', () => {
      button.setAttribute('aria-pressed', String(button.getAttribute('aria-pressed') !== 'true'));
    });
  }
}

if (!customElements.get('ta-when')) customElements.define('ta-when', When);
