// Progressive enhancement for popover navigation menus (#float-nav-menu and
// #site-menu): closes the popover on same-page #anchor navigation, highlights
// the section currently in view as the reader scrolls, keeps aria-expanded in
// sync, and reveals the active entry when the menu opens.

const menus = [...document.querySelectorAll('#float-nav-menu, #site-menu')];
if (menus.length) setup(menus);

function setup(menus) {
  const tocLinks = [];
  const targets = new Map();

  for (const menu of menus) {
    const button = document.querySelector(`[popovertarget="${menu.id}"]`);
    if (button) button.setAttribute('aria-expanded', String(menu.matches(':popover-open')));

    menu.addEventListener('toggle', (event) => {
      const open = event.newState === 'open';
      if (button) button.setAttribute('aria-expanded', String(open));
      if (open) {
        updateActive();
        const active = menu.querySelector('a[aria-current="location"]')
          ?? menu.querySelector('.nav-group--page[open] > summary a[aria-current="page"]')
          ?? menu.querySelector('a[aria-current="page"]');
        if (active) active.scrollIntoView({ block: 'nearest' });
      }
    });

    menu.addEventListener('click', (event) => {
      const link = event.target.closest('a[href]');
      if (!link) return;
      const href = link.getAttribute('href');
      if (href && href.startsWith('#')) {
        if (menu.matches(':popover-open')) menu.hidePopover();
      }
    });

    for (const link of menu.querySelectorAll('.nav-toc a[href^="#"]')) {
      const id = decodeURIComponent(link.getAttribute('href').slice(1));
      const target = document.getElementById(id);
      if (!target) continue;
      tocLinks.push({ link, id });
      if (!targets.has(id)) targets.set(id, target);
    }
  }

  const ordered = [...targets.entries()].sort(([, a], [, b]) => {
    const pos = a.compareDocumentPosition(b);
    return pos & Node.DOCUMENT_POSITION_FOLLOWING ? -1 : pos & Node.DOCUMENT_POSITION_PRECEDING ? 1 : 0;
  });

  let currentID = null;
  let pending = 0;

  function updateActive() {
    pending = 0;
    if (!ordered.length) return;
    const cutoff = 120;
    let activeID = ordered[0][0];
    for (const [id, el] of ordered) {
      if (el.getBoundingClientRect().top <= cutoff) activeID = id;
      else break;
    }
    if (activeID === currentID) return;
    currentID = activeID;
    for (const { link, id } of tocLinks) {
      if (id === activeID) link.setAttribute('aria-current', 'location');
      else link.removeAttribute('aria-current');
    }
  }

  if (ordered.length) {
    const schedule = () => { if (!pending) pending = requestAnimationFrame(updateActive); };
    addEventListener('scroll', schedule, { passive: true });
    addEventListener('hashchange', schedule);
    addEventListener('resize', schedule);
    updateActive();
  }
}
