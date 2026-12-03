// The ant's host owns position and behavior. The Presence rig adds the
// planted-foot gait and joint motion at the camera's current position.
import { advance, BODY, CENTER, makeAnt } from '/assets/presence/ant.mjs';
import { pose, rig } from '/assets/presence/rig.mjs';
import { WIDTH, HEIGHT } from './world.mjs';
import { GRAIN_INK } from '/assets/presence/food.mjs';

export function followRig(text, parent) {
  const ns = 'http://www.w3.org/2000/svg';
  const picture = document.createElementNS(ns, 'svg');
  picture.setAttribute('class', 'anthill__follow-rig');
  picture.setAttribute('viewBox', `0 0 ${WIDTH} ${HEIGHT}`);
  picture.setAttribute('aria-hidden', 'true');
  const body = document.createElementNS(ns, 'g');
  const copy = document.importNode(new DOMParser().parseFromString(text, 'image/svg+xml').querySelector('#ant'), true);
  copy.removeAttribute('id');
  body.append(copy);
  picture.append(body);
  const skeleton = rig(copy);
  const food = document.createElementNS(ns, 'ellipse');
  for (const [attribute, value] of Object.entries({ cx: 512, cy: 196, rx: 30, ry: 22, fill: GRAIN_INK })) {
    food.setAttribute(attribute, value);
  }
  skeleton.head.el.append(food);
  parent.append(picture);

  let ant, slot, before;
  function hide() { picture.style.display = 'none'; ant = null; }
  hide();
  return {
    hide,
    draw(report, view, [x, y], time, size) {
      if (!report.outside) { hide(); return; }
      const [x0, y0, x1, y1, t0, t1] = report.trip;
      const distance = Math.hypot(x1 - x0, y1 - y0);
      const moving = t1 > t0 && time < t1 && distance > .5;
      const initialHeading = distance > .5 ? Math.atan2(x1 - x0, y0 - y1) * 180 / Math.PI : null;
      const scale = size / BODY;
      if (!ant || slot !== report.slot) {
        ant = makeAnt({ x, y, scale, heading: initialHeading ?? 0, seed: report.slot + 1 });
        advance(ant, 0);
        slot = report.slot;
        before = time;
      }
      const dt = Math.min(.1, Math.max(0, time - before));
      const error = initialHeading === null ? 0 : ((initialHeading - ant.heading) % 360 + 540) % 360 - 180;
      ant.target.w = Math.max(-480, Math.min(480, error * 12));
      ant.target.v = moving ? distance / (t1 - t0) : 0;
      ant.target.idle = moving ? 0 : 1;
      const startX = ant.x, startY = ant.y;
      for (let tick = 0; tick < dt;) {
        const step = Math.min(dt - tick, 1 / 120);
        tick += step;
        const portion = tick / dt;
        advance(ant, step, [startX + (x - startX) * portion, startY + (y - startY) * portion]);
      }
      before = time;
      pose(skeleton, ant.pose);
      food.setAttribute('visibility', report.value?.alive?.worker === 'carrying' ? 'visible' : 'hidden');
      const px = (x - view.left) * view.scale, py = (y - view.top) * view.scale;
      body.setAttribute('transform', `translate(${px} ${py}) rotate(${ant.heading + ant.sway}) scale(${scale * view.scale}) translate(${-CENTER[0]} ${-CENTER[1]})`);
      picture.style.display = '';
    },
  };
}
