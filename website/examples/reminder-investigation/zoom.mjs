const places = {
  system: { label: 'System' },
  server: { label: 'Monitor', parent: 'system' },
  scheduler: { label: 'Scheduler', parent: 'system' },
  browser: { label: 'Staff browser', parent: 'system' },
  inbox: { label: 'Mail inbox', parent: 'system' },
  monitor: { label: 'Report workflow', parent: 'server' },
  worker: { label: 'Report worker', parent: 'server' },
  recipients: { label: 'Recipient records', parent: 'server' },
  delivery: { label: 'Delivery rule', parent: 'server' },
  property: { label: 'Property check', parent: 'inbox' },
};

export function mountZoom(stage) {
  const path = stage.querySelector('.reminder-zoom__path');
  const rooms = new Map(Array.from(stage.querySelectorAll('[data-view]')).map(room => [room.dataset.view, room]));
  const movable = ['browser', 'inbox'].map(id => {
    const card = stage.querySelector(`[data-node="${id}"]`);
    const home = document.createComment(id);
    card.before(home);
    return { id, card, home };
  });
  const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)');
  let active;
  let animation;

  function navigate(id, trigger, focus = true) {
    if (active === id) return;
    animation?.cancel();
    const origin = trigger?.closest('.reminder-canvas__node') ?? trigger;
    const start = origin?.getBoundingClientRect();
    for (const [view, room] of rooms) room.hidden = view !== id;
    for (const { id: cardID, card, home } of movable) {
      if (id === cardID) rooms.get(id).prepend(card);
      else home.after(card);
    }
    active = id;

    const trail = [];
    for (let next = id; next; next = places[next].parent) trail.unshift(next);
    path.replaceChildren(...trail.flatMap((view, index) => {
      const current = view === active;
      const crumb = document.createElement(current ? 'span' : 'button');
      crumb.textContent = places[view].label;
      if (current) {
        crumb.setAttribute('aria-current', 'location');
        crumb.tabIndex = -1;
      } else {
        crumb.type = 'button';
        crumb.dataset.openView = view;
      }
      if (index === 0) return [crumb];
      const separator = document.createElement('span');
      separator.className = 'reminder-zoom__separator';
      separator.setAttribute('aria-hidden', 'true');
      separator.textContent = '›';
      return [separator, crumb];
    }));

    const room = rooms.get(id);
    if (start && !reducedMotion.matches) {
      const end = room.getBoundingClientRect();
      const bounds = stage.getBoundingClientRect();
      const withinStage = start.x >= bounds.x && start.y >= end.y;
      const scale = withinStage ? Math.max(0.55, Math.min(1, start.width / end.width)) : 1.025;
      const x = withinStage ? Math.max(0, start.x - end.x) : 0;
      const y = withinStage ? Math.max(0, (start.y - end.y) * 0.35) : 0;
      animation = room.animate([
        { transformOrigin: 'top left', transform: `translate(${x}px, ${y}px) scale(${scale})`, opacity: 0.6 },
        { transformOrigin: 'top left', transform: 'none', opacity: 1 },
      ], { duration: 220, easing: 'ease-out' });
    }
    if (focus) path.lastElementChild.focus();
  }

  stage.addEventListener('click', event => {
    const button = event.target.closest('[data-open-view]');
    if (button) navigate(button.dataset.openView, button);
  });
  stage.addEventListener('keydown', event => {
    if (event.key === 'Escape' && active !== 'system') {
      event.preventDefault();
      navigate(places[active].parent);
    }
  });
  navigate('system', null, false);
  return navigate;
}
