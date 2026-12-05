// Boards (style/board.css): tapping a card opens it to a row of its own
// with its details, and tapping it again puts it back. Both are animated
// from where the cards were to where they land (the cards after it move
// over as the row opens or closes), unless the reader asked for reduced
// motion. A link to a card (#p1-ir, also from another card's details)
// opens it and brings it into view. Without this script every card shows
// its details; with it, .is-live hides those of a closed card.

const DURATION = 320;
const EASING = 'cubic-bezier(.2, .7, .2, 1)';
const reduced = () => matchMedia('(prefers-reduced-motion: reduce)').matches;

function toggle(card, open = !card.classList.contains('is-open')) {
  if (card.classList.contains('is-open') === open) return;
  const cards = [...card.parentElement.children];
  const before = new Map(cards.map((c) => [c, c.getBoundingClientRect()]));
  for (const c of cards) c.getAnimations().forEach((a) => a.cancel());
  card.classList.toggle('is-open', open);
  card.querySelector('.board__toggle')?.setAttribute('aria-expanded', String(open));
  if (reduced()) return;
  for (const c of cards) {
    const from = before.get(c);
    const to = c.getBoundingClientRect();
    const dx = from.left - to.left;
    const dy = from.top - to.top;
    if (c === card) {
      // the card itself grows (or shrinks) from its old box to its new one
      c.style.overflow = 'hidden';
      c.animate([
        { transform: `translate(${dx}px, ${dy}px)`, width: `${from.width}px`, height: `${from.height}px` },
        { transform: 'none', width: `${to.width}px`, height: `${to.height}px` },
      ], { duration: DURATION, easing: EASING }).finished.then(() => { c.style.overflow = ''; }, () => { c.style.overflow = ''; });
      if (open) c.querySelector('.board__detail')?.animate([{ opacity: 0 }, { opacity: 0, offset: 0.4 }, { opacity: 1 }], { duration: DURATION, easing: 'ease-out' });
    } else if (dx || dy) {
      c.animate([{ transform: `translate(${dx}px, ${dy}px)` }, { transform: 'none' }], { duration: DURATION, easing: EASING });
    }
  }
}

function openFromHash() {
  const id = decodeURIComponent(location.hash.slice(1));
  const card = id && document.getElementById(id);
  if (!card?.classList.contains('board__card')) return;
  toggle(card, true);
  card.scrollIntoView({ block: 'nearest', behavior: reduced() ? 'auto' : 'smooth' });
}

for (const board of document.querySelectorAll('.board')) {
  board.classList.add('is-live');
  board.addEventListener('click', (event) => {
    const button = event.target.closest('.board__toggle');
    if (button) toggle(button.closest('.board__card'));
  });
}
addEventListener('hashchange', openFromHash);
openFromHash();
