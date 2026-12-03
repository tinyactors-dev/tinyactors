import { capacityScene } from './capacity.mjs';
import { deploymentScene } from './deployment.mjs';
import { controls } from './playback.mjs';
import { propertyScene } from './property.mjs';
import { reconnectScene } from './scenes.mjs';

async function asset(name, format = 'json') {
  const response = await fetch(new URL(name, import.meta.url));
  if (!response.ok) throw new Error('Could not load ' + name);
  return response[format]();
}

function plate(name) {
  const wrapper = document.createElement('div');
  wrapper.className = 'homepage-motion ta-instrument field-guide-motion--' + name;
  return wrapper;
}

async function anthill() {
  const { mount } = await import('/examples/anthill/page.mjs');
  const wrapper = plate('ant');
  const backdrop = document.createElement('div');
  backdrop.className = 'field-guide-anthill-backdrop';
  backdrop.setAttribute('aria-hidden', 'true');
  document.querySelector('.hero').prepend(backdrop);
  document.querySelector('.hero__body').append(wrapper);
  try {
    await mount(wrapper, {
      compact: true, fixedPopulation: 20, initialRest: 0,
      followOffset: 0, followZoom: 9, stageTarget: backdrop,
    });
  } catch (error) {
    wrapper.remove();
    backdrop.remove();
    throw error;
  }
}

async function exhibit(name, selector, position, title, scene, options = {}, controlsAbove = false) {
  const wrapper = plate(name);
  document.querySelector(selector).insertAdjacentElement(position, wrapper);
  try {
    const player = scene(wrapper, await options);
    controls(wrapper, title, player, { controlsAbove });
    wrapper.dataset.ready = '';
  } catch (error) {
    wrapper.remove();
    throw error;
  }
}

const preview = document.body.hasAttribute('data-landing-preview');
const chart = asset('connection.scxml', 'text');
const reconnect = Promise.all([asset('capture.json'), chart])
  .then(([trace, chartText]) => ({ trace, chartText, seconds: 15 }));
const capacity = Promise.all([asset('websocket-capacity.json'), preview ? chart : null])
  .then(([benchmark, introChart]) => ({
    seconds: preview ? 36 : 24, openingSeconds: 13, fillSeconds: 9, drafting: true, introChart,
    memoryBenchmark: { ...benchmark, href: new URL('websocket-capacity.json', import.meta.url) },
  }));
const property = asset('property-capture.json').then(recording => ({
  recording, seconds: 21, bookmarks: true, explainWindow: preview,
  rule: 'Each disconnect starts a new 30-second retry window',
}));

const results = await Promise.allSettled([
  anthill(),
  exhibit('reconnect', '#use-cases .features', 'afterend', 'WebSocket reconnect', reconnectScene, reconnect, true),
  exhibit('capacity', '#capacity .section__body', 'beforeend', 'Actors in one process', capacityScene, capacity),
  exhibit('property', '#simulation .section__body', 'afterend', 'Property testing', propertyScene, property),
  exhibit('deploy', '#updates .figure__scroll', 'afterend', 'Deploy application logic', deploymentScene),
]);
for (const result of results) {
  if (result.status === 'rejected') console.error(result.reason);
}
