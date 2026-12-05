// Boards (style/board.css): tapping a group tile or card opens it to a row
// of its own with its contents, and tapping it again puts it back. Both are
// animated from where the tiles were to where they land (the tiles after it
// move over as the row opens or closes), unless the reader asked for reduced
// motion. A link to a group (#board-p1) or card (#p1-ir, also from another
// card's details) opens it (and its group, for a card) and brings it into
// view. Without this script every group and card shows its contents; with
// it, .is-live collapses them until tapped.

const DURATION = 320;
const EASING = 'cubic-bezier(.2, .7, .2, 1)';
const reduced = () => matchMedia('(prefers-reduced-motion: reduce)').matches;

function toggle(item, open = !item.classList.contains('is-open')) {
  if (!item || item.classList.contains('is-open') === open) return;
  const isGroup = item.classList.contains('board__group');
  const button = item.querySelector(isGroup ? ':scope > .board__group-title > .board__group-toggle' : ':scope > .board__toggle');
  const body = item.querySelector(isGroup ? ':scope > .board__cards' : ':scope > .board__detail');
  const siblings = [...item.parentElement.children];
  const before = new Map(siblings.map((el) => [el, el.getBoundingClientRect()]));
  for (const el of siblings) el.getAnimations().forEach((a) => a.cancel());
  item.classList.toggle('is-open', open);
  button?.setAttribute('aria-expanded', String(open));
  if (reduced()) return;
  for (const el of siblings) {
    const from = before.get(el);
    const to = el.getBoundingClientRect();
    const dx = from.left - to.left;
    const dy = from.top - to.top;
    if (el === item) {
      // the tile itself grows (or shrinks) from its old box to its new one
      el.style.overflow = 'hidden';
      el.animate([
        { transform: `translate(${dx}px, ${dy}px)`, width: `${from.width}px`, height: `${from.height}px` },
        { transform: 'none', width: `${to.width}px`, height: `${to.height}px` },
      ], { duration: DURATION, easing: EASING }).finished.then(() => { el.style.overflow = ''; }, () => { el.style.overflow = ''; });
      if (open) {
        body?.animate([{ opacity: 0 }, { opacity: 0, offset: 0.4 }, { opacity: 1 }], { duration: DURATION, easing: 'ease-out' });
      } else if (isGroup) {
        el.querySelector('.board__mosaic')?.animate([{ opacity: 0 }, { opacity: 0, offset: 0.4 }, { opacity: 1 }], { duration: DURATION, easing: 'ease-out' });
      }
    } else if (dx || dy) {
      el.animate([{ transform: `translate(${dx}px, ${dy}px)` }, { transform: 'none' }], { duration: DURATION, easing: EASING });
    }
  }
}

function openFromHash() {
  const id = decodeURIComponent(location.hash.slice(1));
  const target = id && document.getElementById(id);
  if (!target) return;
  if (target.classList.contains('board__card')) {
    toggle(target.closest('.board__group'), true);
    toggle(target, true);
    target.scrollIntoView({ block: 'nearest', behavior: reduced() ? 'auto' : 'smooth' });
    return;
  }
  const group = target.closest('.board__group');
  if (group) {
    toggle(group, true);
    group.scrollIntoView({ block: 'nearest', behavior: reduced() ? 'auto' : 'smooth' });
  }
}

for (const board of document.querySelectorAll('.board')) {
  board.classList.add('is-live');
  board.addEventListener('click', (event) => {
    const groupButton = event.target.closest('.board__group-toggle');
    if (groupButton) {
      toggle(groupButton.closest('.board__group'));
      return;
    }
    const cardButton = event.target.closest('.board__toggle');
    if (cardButton) toggle(cardButton.closest('.board__card'));
  });
}
addEventListener('hashchange', openFromHash);
openFromHash();
