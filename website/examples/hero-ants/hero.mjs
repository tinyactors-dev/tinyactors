// The home page's picture: ten ants on a field, drawn as the presence ants
// are (presence/layer.mjs, the design system's rigged ant), each an actor
// running the presence ants' chart (visitor.scxml) on @tinyactors/wasm in
// this tab, with the presence world as their I/O processor (colony.mjs).
// No server, no country, no flag. The field runs only while it is on the
// screen and its tab is shown; under prefers-reduced-motion it shows one
// still frame, a few seconds in. It takes no focus and has no controls;
// the page's description is its caption.
import * as tinyactors from '@tinyactors/wasm';
import { createWorld } from '/assets/presence/world.mjs';
import { createLayer } from '/assets/presence/layer.mjs';
import { createColony, STEP } from './colony.mjs';

const STILL = 2;          // simulated seconds before reduced motion's still frame: the ants under way, not yet crowding the food
const FIELD = 2000;       // ms between redraws of the shared trail, as the server sends it
const ALPHA = 0.85;       // the ants nearly solid: they are the picture, not a background

export async function mount(root) {
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const description = root.querySelector('.playground__description');
  description?.classList.remove('playground__description--quiet');
  description?.classList.add('hero-ants__caption');
  const canvas = document.createElement('canvas');
  canvas.className = 'hero-ants__ants';
  const stage = document.createElement('div');
  stage.className = 'hero-ants__stage';
  stage.setAttribute('aria-hidden', 'true');
  stage.append(canvas);
  root.classList.add('hero-ants');
  root.prepend(stage);

  const [chart, svgText] = await Promise.all([
    fetch('/assets/presence/visitor.scxml').then((response) => response.text()),
    fetch('/assets/brand/ant.svg').then((response) => response.text()),
  ]);
  // The field's time, between two steps of the clock: the layer draws each
  // ant where its trip is now.
  let steppedAt = performance.now(), colony = null, welcomed = false;
  const now = () => colony.now() + Math.min(STEP, performance.now() - steppedAt);
  const length = Math.max(22, Math.min(32, stage.clientWidth / 18)); // an ant's body, px
  const layer = createLayer({ svgText, canvas, length, alpha: ALPHA, now });
  colony = createColony(tinyactors, { createWorld, chart, emit: (to, message) => { if (welcomed && to === null) layer.apply(message); } });
  if (reduced) await colony.run(STILL);
  layer.welcome({ now: colony.now(), you: 0, ants: colony.world.snapshot(), field: colony.world.field('') });
  welcomed = true;
  stage.classList.add('hero-ants__stage--live');
  layer.show();

  if (reduced) { layer.pause(true); layer.paint(); return; }

  // Runs only while the field is on the screen and its tab is shown.
  let seen = false, ticking = 0, fielded = 0;
  async function step() {
    await colony.step();
    steppedAt = performance.now();
    if (steppedAt - fielded > FIELD) { fielded = steppedAt; layer.field(colony.world.field('')); }
  }
  function update() {
    const running = seen && document.visibilityState === 'visible';
    layer.pause(!running);
    if (running && !ticking) { steppedAt = performance.now(); ticking = setInterval(step, STEP); }
    else if (!running && ticking) { clearInterval(ticking); ticking = 0; }
  }
  new IntersectionObserver(([entry]) => { seen = entry.isIntersecting; update(); }).observe(stage);
  document.addEventListener('visibilitychange', update);
}
