import { deploymentScene } from '../deployment.mjs';
import { antScene, capacityScene, playInView, propertyScene, reconnectScene } from '../scenes.mjs';

const factories = { ant: antScene, capacity: capacityScene, property: propertyScene, reconnect: reconnectScene, deployment: deploymentScene };
const titles = { ant: 'Follow one ant', capacity: 'Actors in one process', property: 'Property testing', reconnect: 'WebSocket reconnect', deployment: 'Deploy application logic' };

function asset(name) {
  return new URL(`../${name}`, import.meta.url);
}

async function data(name, format = 'json') {
  const response = await fetch(asset(name));
  if (!response.ok) throw new Error(`Could not load ${name}`);
  return response[format]();
}

async function sharedOptions(scene, options) {
  if (scene === 'ant') return { src: review ? '/assets/videos/homepage-anthill.mp4' : asset('anthill-embed.mp4'), poster: asset('anthill-embed.jpg'), aspect: '1280 / 556' };
  if (scene === 'capacity' && options?.benchmark) {
    return { memoryBenchmark: { ...await data(options.benchmark), href: asset(options.benchmark) }, reviewIcons: review && !film };
  }
  if (scene === 'property') return { recording: await data('property-capture.json') };
  if (scene === 'reconnect') {
    const [trace, chartText] = await Promise.all([data('capture.json'), data('connection.scxml', 'text')]);
    return { trace, chartText };
  }
  return {};
}

const design = document.body.dataset.design;
const { default: recipe } = await import(`./${design}.mjs`);
const film = new URLSearchParams(location.search).has('film');
const review = document.body.hasAttribute('data-motion-review');
const { controls } = review ? await import('./gallery.mjs') : {};
const style = document.createElement('style');
style.textContent = recipe.css;
document.head.append(style);
const components = [];
for (const { scene, target, position = 'beforeend', className = '', options, study } of recipe.placements) {
  const anchor = document.querySelector(target);
  if (!anchor) throw new Error(`${design} could not place ${scene} at ${target}`);
  const wrapper = document.createElement('div');
  wrapper.className = `prototype-motion ${className}`.trim();
  wrapper.dataset.scene = scene;
  anchor.insertAdjacentElement(position, wrapper);
  let player;
  if (scene === 'ant' && options?.live && !film) {
    wrapper.setAttribute('aria-label', 'Live Anthill');
    let backdrop;
    try {
      const { mount } = await import('/examples/anthill/page.mjs');
      if (options.backdrop) {
        backdrop = document.createElement('div');
        backdrop.className = options.backdrop;
        backdrop.setAttribute('aria-hidden', 'true');
        wrapper.closest('.hero').prepend(backdrop);
      }
      await mount(wrapper, {
        compact: true, fixedPopulation: 20, initialRest: 0, followOffset: 0,
        followZoom: backdrop ? 9 : 6, stageTarget: backdrop,
      });
    } catch (error) {
      backdrop?.remove();
      const message = document.createElement('p');
      message.setAttribute('role', 'status');
      message.textContent = 'The live Anthill could not start.';
      wrapper.replaceChildren(message);
      console.error(error);
    }
  } else {
    player = factories[scene](wrapper, { ...await sharedOptions(scene, options), ...options, manual: film || review });
    if (review && !film) controls(wrapper, scene, titles[scene], player);
    else if (!film && scene !== 'ant') playInView(wrapper, player);
    if (player.iconPicker) wrapper.append(player.iconPicker);
  }
  components.push({ scene, title: titles[scene], wrapper, player, study });
}
window.motionPrototype = { components, summary: recipe.summary };
