// Entrance and scroll-triggered animation for <progress> and <comparison> bars.
// Progressive enhancement: without JS or under prefers-reduced-motion, bars
// render immediately at their final widths and numbers with zero layout shift.

const REDUCED = matchMedia('(prefers-reduced-motion: reduce)').matches;
const FIGURES = [...document.querySelectorAll('.progress, .comparison')];
const PROOF_PANELS = [...document.querySelectorAll('.proof-panel')];
const RAIL = document.querySelector('.zine-rail');

if (!REDUCED && FIGURES.length) setup(FIGURES);
if (!REDUCED && PROOF_PANELS.length) setupProofPanels(PROOF_PANELS);
if (RAIL) setupRailSpy(RAIL);

function setupRailSpy(rail) {
  const links = [...rail.querySelectorAll('.zine-rail__link[data-rail-target]')];
  const targets = links
    .map((link) => ({ link, el: document.querySelector(`#${CSS.escape(link.dataset.railTarget)}`) }))
    .filter((item) => item.el);
  if (!targets.length || !('IntersectionObserver' in window)) return;

  function setActive(id) {
    for (const { link } of targets) {
      link.classList.toggle('is-active', link.dataset.railTarget === id);
    }
  }

  const observer = new IntersectionObserver(
    (entries) => {
      const visible = entries
        .filter((e) => e.isIntersecting)
        .sort((a, b) => a.boundingClientRect.top - b.boundingClientRect.top);
      if (visible.length) setActive(visible[0].target.id);
    },
    { rootMargin: '-18% 0px -62% 0px', threshold: 0 },
  );
  for (const { el } of targets) observer.observe(el);
}

function setupProofPanels(panels) {
  function preparePanel(panel) {
    const rows = [...panel.querySelectorAll('.proof-row')];
    rows.forEach((row, i) => row.style.setProperty('--bar-delay', `${i * 75}ms`));
    panel.dataset.barsAnimate = 'pending';
  }

  function revealPanel(panel) {
    panel.dataset.barsAnimate = 'pending';
    void panel.offsetWidth;
    requestAnimationFrame(() => {
      requestAnimationFrame(() => {
        panel.dataset.barsAnimate = 'visible';
      });
    });
  }

  for (const panel of panels) {
    preparePanel(panel);
    if (!panel.hidden) revealPanel(panel);
    panel.addEventListener('ta-panel-shown', () => revealPanel(panel));
    const replay = panel.querySelector('.proof-card__replay');
    if (replay) replay.addEventListener('click', () => revealPanel(panel));
  }
}

function easeOutExpo(t) {
  return t >= 1 ? 1 : 1 - Math.pow(2, -9 * t);
}

function parsePercent(text) {
  const m = text.trim().match(/^(\d+(?:\.\d+)?)%$/);
  if (!m) return null;
  const decimals = m[1].includes('.') ? m[1].split('.')[1].length : 0;
  return { target: parseFloat(m[1]), decimals, original: text };
}

function parseCount(text) {
  const m = text.trim().match(/^([\d,]+)(\s+of\s+.+)$/);
  if (!m) return null;
  const target = parseInt(m[1].replace(/,/g, ''), 10);
  if (Number.isNaN(target)) return null;
  return { target, suffix: m[2], original: text };
}

function animateProgress(figure) {
  const rows = [...figure.querySelectorAll('.progress__row')];
  const tasks = [];

  for (let i = 0; i < rows.length; i++) {
    const row = rows[i];
    const isLead = row.classList.contains('progress__row--lead');
    const delay = i * 110;
    const duration = isLead ? 880 : 720;

    const valEl = row.querySelector('.progress__value');
    const countEl = row.querySelector('.progress__count');
    const pct = valEl ? parsePercent(valEl.textContent) : null;
    const cnt = countEl ? parseCount(countEl.textContent) : null;

    if (pct) {
      valEl.textContent = `${(0).toFixed(pct.decimals)}%`;
      tasks.push({ el: valEl, kind: 'pct', ...pct, delay, duration });
    }
    if (cnt) {
      countEl.textContent = `0${cnt.suffix}`;
      tasks.push({ el: countEl, kind: 'cnt', ...cnt, delay, duration });
    }
  }

  if (!tasks.length) return;
  const start = performance.now();

  function frame(now) {
    let pending = false;
    for (const task of tasks) {
      const elapsed = now - start - task.delay;
      if (elapsed <= 0) {
        pending = true;
        continue;
      }
      const t = Math.min(1, elapsed / task.duration);
      const eased = easeOutExpo(t);
      if (t < 1) {
        pending = true;
        if (task.kind === 'pct') {
          task.el.textContent = `${(task.target * eased).toFixed(task.decimals)}%`;
        } else {
          task.el.textContent = `${Math.round(task.target * eased).toLocaleString('en-US')}${task.suffix}`;
        }
      } else {
        task.el.textContent = task.original;
      }
    }
    if (pending) requestAnimationFrame(frame);
  }

  requestAnimationFrame(frame);
}

function prepareFigure(figure) {
  const fast = Boolean(figure.closest('[data-bars-fast]'));
  if (figure.classList.contains('progress')) {
    const rows = [...figure.querySelectorAll('.progress__row')];
    rows.forEach((row, i) => {
      row.style.setProperty('--bar-delay', `${i * (fast ? 24 : 110)}ms`);
    });
  } else if (figure.classList.contains('comparison')) {
    const rows = [...figure.querySelectorAll('.comparison__row')];
    rows.forEach((row, i) => {
      row.style.setProperty('--bar-delay', `${Math.min(i * (fast ? 20 : 55), fast ? 120 : 385)}ms`);
    });
  }
  figure.dataset.barsAnimate = 'pending';
}

function revealFigure(figure) {
  if (figure.dataset.barsAnimate === 'visible') return;
  figure.dataset.barsAnimate = 'visible';
  if (figure.classList.contains('progress') && !figure.closest('[data-bars-static-numbers]')) {
    animateProgress(figure);
  }
}

function inInitialViewport(el) {
  const rect = el.getBoundingClientRect();
  return rect.top < innerHeight * 0.96 && rect.bottom > 0;
}

function setup(figures) {
  const immediate = [];
  const deferred = [];

  for (const figure of figures) {
    prepareFigure(figure);
    if (inInitialViewport(figure)) immediate.push(figure);
    else deferred.push(figure);
  }

  // Trigger initially visible bars after two frames so the visitor sees the
  // sweep from 0% rather than a skipped transition on first paint.
  if (immediate.length) {
    requestAnimationFrame(() => {
      requestAnimationFrame(() => {
        for (const figure of immediate) revealFigure(figure);
      });
    });
  }

  if (!deferred.length) return;

  if (!('IntersectionObserver' in window)) {
    for (const figure of deferred) revealFigure(figure);
    return;
  }

  const observer = new IntersectionObserver(
    (entries) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        revealFigure(entry.target);
        observer.unobserve(entry.target);
      }
    },
    { threshold: 0.08, rootMargin: '0px 0px -24px 0px' },
  );

  for (const figure of deferred) observer.observe(figure);
}
