// Active-heading scroll-spy for the tripartite docs "On this page" rail.
const tocNavs = [...document.querySelectorAll('.docs-toc__nav')];
if (tocNavs.length > 0) {
  const linkMap = new Map();
  for (const nav of tocNavs) {
    for (const a of nav.querySelectorAll('a[href^="#"]')) {
      const id = a.getAttribute('href').slice(1);
      if (!linkMap.has(id)) linkMap.set(id, []);
      linkMap.get(id).push(a);
      a.addEventListener('click', () => {
        const disclosure = a.closest('details.docs-mobile-disclosure');
        if (disclosure) disclosure.open = false;
      });
    }
  }

  const sections = [...linkMap.keys()]
    .map((id) => document.getElementById(id))
    .filter(Boolean);

  let current = '';
  const setActive = (id) => {
    if (!id || id === current) return;
    current = id;
    for (const [key, links] of linkMap) {
      const active = key === id;
      for (const a of links) {
        if (active) a.setAttribute('aria-current', 'location');
        else a.removeAttribute('aria-current');
      }
    }
  };

  const updateFromScroll = () => {
    if (sections.length === 0) return;
    const atBottom =
      window.innerHeight + window.scrollY >= document.documentElement.scrollHeight - 24;
    if (atBottom) {
      setActive(sections[sections.length - 1].id);
      return;
    }
    const threshold = 180;
    let chosen = sections[0].id;
    for (const sec of sections) {
      if (sec.getBoundingClientRect().top <= threshold) {
        chosen = sec.id;
      } else {
        break;
      }
    }
    setActive(chosen);
  };

  let ticking = false;
  const onScroll = () => {
    if (ticking) return;
    ticking = true;
    requestAnimationFrame(() => {
      ticking = false;
      updateFromScroll();
    });
  };

  window.addEventListener('scroll', onScroll, { passive: true });
  window.addEventListener('resize', onScroll, { passive: true });
  window.addEventListener('hashchange', () => {
    const hash = location.hash.slice(1);
    if (hash && linkMap.has(hash)) setActive(hash);
  });

  const initialHash = location.hash.slice(1);
  if (initialHash && linkMap.has(initialHash)) {
    setActive(initialHash);
  } else {
    updateFromScroll();
  }
}
