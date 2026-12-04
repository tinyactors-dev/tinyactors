// A post's moving drawing (an SVG with <animate> or <animateMotion>, written
// into the page by render/site.xsl): it plays while it is on screen and
// stops when it leaves, so a long post does not animate what nobody sees.
// With reduced motion it stands still at 90 % of its longest cycle, the
// frame a drawing's author makes the still picture (docs/news-markdown.md,
// "Drawings").

const STILL = 0.9;

/** The longest dur of the drawing's animations, in seconds (0: none). */
export function longest(svg) {
  let seconds = 0;
  for (const animation of svg.querySelectorAll('animate, animateMotion')) {
    const match = /^([0-9.]+)(ms|s)$/.exec(animation.getAttribute('dur') ?? '');
    if (match) seconds = Math.max(seconds, Number(match[1]) / (match[2] === 'ms' ? 1000 : 1));
  }
  return seconds;
}

const drawings = [...document.querySelectorAll('.figure--drawing svg')].filter((svg) => longest(svg) > 0);
const reduced = matchMedia('(prefers-reduced-motion: reduce)');

function still(svg) {
  svg.pauseAnimations();
  svg.setCurrentTime(longest(svg) * STILL);
}

const watcher = new IntersectionObserver((entries) => {
  for (const { target, isIntersecting } of entries) {
    if (reduced.matches) still(target);
    else if (isIntersecting) target.unpauseAnimations();
    else target.pauseAnimations();
  }
});

for (const svg of drawings) {
  svg.pauseAnimations();
  watcher.observe(svg);
}
reduced.addEventListener('change', () => {
  for (const svg of drawings) if (reduced.matches) still(svg); else svg.unpauseAnimations();
});
