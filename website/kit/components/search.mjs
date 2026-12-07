// <ta-search>: static site search powered by the XSLT-generated /search.xml
// index (kit/schema/search.xsd). Renders a compact trigger button in the header
// (with `/` keycap on desktop, icon button on narrow screens) and a native
// <dialog> command palette mirroring bun.com's search flow:
//   - `/` or Cmd/Ctrl+K opens the modal from anywhere outside text inputs
//   - Scope filter pills derived from /search.xml (<scope>), cycled with Tab
//   - Ranked multi-term search grouped by page with up to 3 matching #sections
//   - Highlighted snippets, ArrowUp/ArrowDown navigation, Enter to open, Esc to close

const SEARCH_NS = 'https://www.tinyactors.dev/ns/search';
const MAX_PAGES = 12;
const MAX_SECTIONS_PER_PAGE = 3;

const cache = new Map();

function el(tag, attrs = {}, ...children) {
  const node = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (v === null || v === undefined || v === false) continue;
    node.setAttribute(k, v === true ? '' : String(v));
  }
  for (const child of children) {
    if (child !== null && child !== undefined && child !== false) node.append(child);
  }
  return node;
}

function searchIconSVG(size = 16) {
  const ns = 'http://www.w3.org/2000/svg';
  const svg = document.createElementNS(ns, 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('width', String(size));
  svg.setAttribute('height', String(size));
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '2');
  svg.setAttribute('stroke-linecap', 'round');
  svg.setAttribute('stroke-linejoin', 'round');
  svg.setAttribute('aria-hidden', 'true');
  const circle = document.createElementNS(ns, 'circle');
  circle.setAttribute('cx', '11');
  circle.setAttribute('cy', '11');
  circle.setAttribute('r', '7');
  const line = document.createElementNS(ns, 'path');
  line.setAttribute('d', 'm20 20-3.8-3.8');
  svg.append(circle, line);
  return svg;
}

function loadIndex(src) {
  if (!cache.has(src)) {
    cache.set(src, fetch(src)
      .then((response) => {
        if (!response.ok) throw new Error(`search index HTTP ${response.status}`);
        return response.text();
      })
      .then((xmlText) => parseIndexXML(xmlText)));
  }
  return cache.get(src);
}

function parseIndexXML(xmlText) {
  const doc = new DOMParser().parseFromString(xmlText, 'application/xml');
  if (doc.querySelector('parsererror')) throw new Error('Invalid search.xml document');

  const root = doc.documentElement;
  const byTag = (parent, localName) => [...parent.getElementsByTagNameNS(SEARCH_NS, localName)];
  const childByTag = (parent, localName) => [...parent.children].filter((node) => node.localName === localName);

  const scopes = childByTag(root, 'scope').map((node) => ({
    id: node.getAttribute('id') ?? '',
    label: node.getAttribute('label') ?? '',
  })).filter((s) => s.id && s.label);
  const scopeLabels = new Map(scopes.map((s) => [s.id, s.label]));

  const suggestions = childByTag(root, 'suggest')
    .map((node) => node.textContent.trim())
    .filter(Boolean);

  const pages = childByTag(root, 'page').map((node) => {
    const path = node.getAttribute('path') ?? '/';
    const scope = node.getAttribute('scope') ?? 'docs';
    const title = node.getAttribute('title') ?? path;
    const kind = node.getAttribute('kind') ?? '';
    const summaryNode = childByTag(node, 'summary')[0];
    const summary = summaryNode ? summaryNode.textContent.trim() : '';
    const sections = childByTag(node, 'section').map((sec) => {
      const id = sec.getAttribute('id') ?? '';
      const heading = sec.getAttribute('heading') ?? '';
      const textNode = childByTag(sec, 'text')[0];
      const text = textNode ? textNode.textContent.trim() : '';
      return {
        id,
        heading,
        headingLower: heading.toLowerCase(),
        text,
        textLower: text.toLowerCase(),
      };
    });
    return {
      path,
      pathLower: path.toLowerCase(),
      scope,
      scopeLabel: scopeLabels.get(scope) ?? scope,
      title,
      titleLower: title.toLowerCase(),
      kind,
      summary,
      summaryLower: summary.toLowerCase(),
      sections,
    };
  });

  // Fallback if an XML document without default namespace was served
  if (!pages.length && byTag(root, 'page').length === 0) {
    return { site: root.getAttribute('site') ?? '', scopes, suggestions, pages };
  }
  return { site: root.getAttribute('site') ?? '', scopes, suggestions, pages };
}

function tokenize(query) {
  return query.trim().toLowerCase().split(/\s+/).filter(Boolean);
}

function scoreField(haystack, terms, weights) {
  let score = 0;
  for (const term of terms) {
    const idx = haystack.indexOf(term);
    if (idx === -1) continue;
    if (haystack === term) score += weights.exact;
    else if (idx === 0 || /[\s/._-]/.test(haystack[idx - 1])) score += weights.wordStart;
    else score += weights.substring;
  }
  return score;
}

function allTermsMatch(haystack, terms) {
  for (const term of terms) {
    if (!haystack.includes(term)) return false;
  }
  return true;
}

function queryIndex(index, query, scopeID) {
  const terms = tokenize(query);
  if (!terms.length) return { groups: [], elsewhereCount: 0 };

  const phrase = terms.join(' ');
  const rankPage = (page) => {
    const matchingSections = [];
    for (const sec of page.sections) {
      const combinedSec = `${sec.headingLower} ${sec.textLower}`;
      const secScore = scoreField(sec.headingLower, terms, { exact: 90, wordStart: 50, substring: 24 })
        + scoreField(sec.textLower, terms, { exact: 28, wordStart: 14, substring: 7 })
        + (terms.length > 1 && combinedSec.includes(phrase) ? 24 : 0);
      if (secScore > 0 && (terms.length === 1 || allTermsMatch(`${page.titleLower} ${combinedSec}`, terms))) {
        matchingSections.push({ section: sec, score: secScore });
      }
    }
    matchingSections.sort((a, b) => b.score - a.score);

    const fullPage = `${page.titleLower} ${page.summaryLower} ${page.pathLower} ${matchingSections.map((m) => `${m.section.headingLower} ${m.section.textLower}`).join(' ')}`;
    if (!allTermsMatch(fullPage, terms)) return null;

    let score = scoreField(page.titleLower, terms, { exact: 180, wordStart: 100, substring: 45 })
      + scoreField(page.pathLower, terms, { exact: 60, wordStart: 30, substring: 15 })
      + scoreField(page.summaryLower, terms, { exact: 35, wordStart: 18, substring: 9 });
    if (terms.length > 1 && page.titleLower.includes(phrase)) score += 60;
    if (terms.length > 1 && page.summaryLower.includes(phrase)) score += 20;
    if (matchingSections.length) score += Math.min(matchingSections[0].score, 80);
    if (page.path === '/') score += 8;

    return {
      page,
      score,
      sections: matchingSections.slice(0, MAX_SECTIONS_PER_PAGE).map((m) => m.section),
    };
  };

  const allHits = [];
  for (const page of index.pages) {
    const ranked = rankPage(page);
    if (ranked) allHits.push(ranked);
  }
  allHits.sort((a, b) => b.score - a.score || a.page.title.localeCompare(b.page.title));

  if (scopeID === 'all') {
    return { groups: allHits.slice(0, MAX_PAGES), elsewhereCount: 0 };
  }
  const scoped = allHits.filter((hit) => hit.page.scope === scopeID);
  return {
    groups: scoped.slice(0, MAX_PAGES),
    elsewhereCount: scoped.length === 0 ? allHits.length : 0,
  };
}

function makeSnippet(text, terms, maxLen = 148) {
  if (!text) return '';
  if (text.length <= maxLen) return text;
  const lower = text.toLowerCase();
  let first = -1;
  for (const term of terms) {
    const idx = lower.indexOf(term);
    if (idx !== -1 && (first === -1 || idx < first)) first = idx;
  }
  if (first === -1 || first < 48) {
    return `${text.slice(0, maxLen).replace(/\s+\S*$/, '')}…`;
  }
  const start = Math.max(0, first - 44);
  const adjustedStart = start > 0 ? text.indexOf(' ', start) + 1 || start : 0;
  const slice = text.slice(adjustedStart, adjustedStart + maxLen);
  const prefix = adjustedStart > 0 ? '…' : '';
  const suffix = adjustedStart + maxLen < text.length ? '…' : '';
  return `${prefix}${slice.replace(/\s+\S*$/, '')}${suffix}`;
}

function highlightText(text, terms) {
  const frag = document.createDocumentFragment();
  if (!text || !terms.length) {
    frag.append(text);
    return frag;
  }
  const escaped = [...new Set(terms)].sort((a, b) => b.length - a.length)
    .map((t) => t.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'));
  const re = new RegExp(`(${escaped.join('|')})`, 'gi');
  let last = 0;
  for (const match of text.matchAll(re)) {
    const idx = match.index ?? 0;
    if (idx > last) frag.append(text.slice(last, idx));
    frag.append(el('mark', { class: 'ta-search__mark' }, match[0]));
    last = idx + match[0].length;
  }
  if (last < text.length) frag.append(text.slice(last));
  return frag;
}

function isEditableTarget(target) {
  if (!(target instanceof Element)) return false;
  if (target.closest('input, textarea, select, [contenteditable="true"], [contenteditable=""]')) return true;
  return false;
}

class SiteSearch extends HTMLElement {
  connectedCallback() {
    if (this.dataset.ready) return;
    this.dataset.ready = 'true';

    this.src = this.getAttribute('src') || '/search.xml';
    this.placeholder = this.getAttribute('placeholder') || 'Search…';
    this.index = null;
    this.scope = 'all';
    this.activeIndex = -1;
    this.options = [];
    this.elsewhereAction = null;

    this.trigger = el('button', {
      class: 'ta-search__trigger',
      type: 'button',
      'aria-label': this.placeholder,
      'aria-haspopup': 'dialog',
    },
    el('span', { class: 'ta-search__trigger-icon' }, searchIconSVG(15)),
    el('span', { class: 'ta-search__trigger-label' }, this.placeholder),
    el('kbd', { class: 'ta-search__kbd ta-search__trigger-kbd' }, '/'));

    const warm = () => { loadIndex(this.src).then((data) => { this.index = data; }).catch(() => {}); };
    this.trigger.addEventListener('pointerenter', warm, { once: true });
    this.trigger.addEventListener('focus', warm, { once: true });
    this.trigger.addEventListener('click', () => this.open());

    this.append(this.trigger);
    this.buildDialog();

    this.onGlobalKeydown = (event) => {
      if ((event.metaKey || event.ctrlKey) && event.key.toLowerCase() === 'k') {
        event.preventDefault();
        if (this.dialog.open) this.close();
        else this.open();
        return;
      }
      if (event.key === '/' && !event.metaKey && !event.ctrlKey && !event.altKey && !this.dialog.open && !isEditableTarget(event.target)) {
        event.preventDefault();
        this.open();
      }
    };
    window.addEventListener('keydown', this.onGlobalKeydown);
  }

  disconnectedCallback() {
    if (this.onGlobalKeydown) window.removeEventListener('keydown', this.onGlobalKeydown);
    if (this.dialog?.isConnected) this.dialog.remove();
  }

  buildDialog() {
    const uid = `ta-search-${Math.random().toString(36).slice(2, 8)}`;
    this.listID = `${uid}-list`;

    this.input = el('input', {
      class: 'ta-search__input',
      type: 'search',
      placeholder: this.placeholder,
      autocomplete: 'off',
      spellcheck: 'false',
      role: 'combobox',
      'aria-autocomplete': 'list',
      'aria-expanded': 'true',
      'aria-controls': this.listID,
      'aria-label': this.placeholder,
    });

    this.clearBtn = el('button', {
      class: 'ta-search__clear',
      type: 'button',
      'aria-label': 'Clear search',
      hidden: true,
    }, '×');
    this.clearBtn.addEventListener('click', () => {
      this.input.value = '';
      this.render();
      this.input.focus();
    });

    const escBtn = el('button', {
      class: 'ta-search__esc',
      type: 'button',
      'aria-label': 'Close search',
    }, el('kbd', { class: 'ta-search__kbd' }, 'esc'));
    escBtn.addEventListener('click', () => this.close());

    const inputRow = el('div', { class: 'ta-search__head' },
      el('span', { class: 'ta-search__head-icon' }, searchIconSVG(18)),
      this.input,
      this.clearBtn,
      escBtn);

    this.tabsBar = el('div', { class: 'ta-search__scopes', role: 'tablist', 'aria-label': 'Filter results by section' });
    const hints = el('div', { class: 'ta-search__hints', 'aria-hidden': 'true' },
      el('span', { class: 'ta-search__hint' }, el('kbd', { class: 'ta-search__kbd' }, 'tab'), ' section'),
      el('span', { class: 'ta-search__sep' }, '·'),
      el('span', { class: 'ta-search__hint' }, el('kbd', { class: 'ta-search__kbd' }, '↑'), el('kbd', { class: 'ta-search__kbd' }, '↓'), ' move'),
      el('span', { class: 'ta-search__sep' }, '·'),
      el('span', { class: 'ta-search__hint' }, el('kbd', { class: 'ta-search__kbd' }, 'enter'), ' open'));

    const subRow = el('div', { class: 'ta-search__bar' }, this.tabsBar, hints);

    this.statusEl = el('div', { class: 'ta-search__sr', role: 'status', 'aria-live': 'polite' });
    this.resultsEl = el('div', { class: 'ta-search__body', id: this.listID, role: 'listbox', 'aria-label': 'Search results' });

    const panel = el('div', { class: 'ta-search__panel' }, inputRow, subRow, this.resultsEl, this.statusEl);
    this.dialog = el('dialog', { class: 'ta-search__dialog', 'aria-label': 'Site search' }, panel);

    // Click on backdrop closes dialog
    this.dialog.addEventListener('click', (event) => {
      if (event.target === this.dialog) this.close();
    });

    this.input.addEventListener('input', () => this.render());
    this.dialog.addEventListener('keydown', (event) => this.handleKeydown(event));
    document.body.append(this.dialog);
  }

  async open() {
    this.scope = 'all';
    if (!this.dialog.open) this.dialog.showModal();
    this.input.focus();
    this.input.select();

    if (!this.index) {
      this.resultsEl.replaceChildren(el('p', { class: 'ta-search__state' }, 'Loading search index…'));
      try {
        this.index = await loadIndex(this.src);
      } catch (error) {
        this.resultsEl.replaceChildren(el('p', { class: 'ta-search__state' }, 'Could not load search index.'));
        return;
      }
    }
    this.renderScopes();
    this.render();
  }

  close() {
    if (this.dialog.open) this.dialog.close();
  }

  scopeList() {
    return [{ id: 'all', label: 'All' }, ...(this.index?.scopes ?? [])];
  }

  renderScopes() {
    const scopes = this.scopeList();
    this.tabsBar.replaceChildren(...scopes.map((scope) => {
      const active = scope.id === this.scope;
      const btn = el('button', {
        class: `ta-search__scope${active ? ' ta-search__scope--active' : ''}`,
        type: 'button',
        role: 'tab',
        'aria-selected': String(active),
        'data-scope': scope.id,
      }, scope.label);
      btn.addEventListener('click', () => {
        this.scope = scope.id;
        this.renderScopes();
        this.render();
        this.input.focus();
      });
      return btn;
    }));
  }

  cycleScope(delta) {
    const scopes = this.scopeList();
    if (scopes.length <= 1) return;
    const idx = scopes.findIndex((s) => s.id === this.scope);
    const next = (idx + delta + scopes.length) % scopes.length;
    this.scope = scopes[next].id;
    this.renderScopes();
    this.render();
  }

  setActive(index, scroll = true) {
    if (!this.options.length) {
      this.activeIndex = -1;
      this.input.removeAttribute('aria-activedescendant');
      return;
    }
    const next = ((index % this.options.length) + this.options.length) % this.options.length;
    if (this.activeIndex >= 0 && this.options[this.activeIndex]) {
      this.options[this.activeIndex].setAttribute('aria-selected', 'false');
      this.options[this.activeIndex].classList.remove('ta-search__item--active');
    }
    this.activeIndex = next;
    const active = this.options[next];
    active.setAttribute('aria-selected', 'true');
    active.classList.add('ta-search__item--active');
    this.input.setAttribute('aria-activedescendant', active.id);
    if (scroll) active.scrollIntoView({ block: 'nearest' });
  }

  handleKeydown(event) {
    if (event.key === 'Escape') {
      event.preventDefault();
      this.close();
      return;
    }
    if (event.key === 'Tab') {
      event.preventDefault();
      this.cycleScope(event.shiftKey ? -1 : 1);
      return;
    }
    if (event.key === 'ArrowDown') {
      event.preventDefault();
      this.setActive(this.activeIndex + 1, true);
      return;
    }
    if (event.key === 'ArrowUp') {
      event.preventDefault();
      this.setActive(this.activeIndex - 1, true);
      return;
    }
    if (event.key === 'Enter') {
      if (this.activeIndex >= 0 && this.options[this.activeIndex]) {
        event.preventDefault();
        const href = this.options[this.activeIndex].getAttribute('href');
        this.close();
        if (href) window.location.assign(href);
        return;
      }
      if (this.elsewhereAction) {
        event.preventDefault();
        this.elsewhereAction();
      }
    }
  }

  renderSuggestions(prefix) {
    const terms = this.index?.suggestions ?? [];
    if (!terms.length) return el('p', { class: 'ta-search__state' }, 'Type to search pages and sections.');
    const p = el('p', { class: 'ta-search__state' }, prefix);
    terms.forEach((term, i) => {
      if (i > 0) p.append(i === terms.length - 1 ? ', or ' : ', ');
      const btn = el('button', { class: 'ta-search__suggest', type: 'button' }, term);
      btn.addEventListener('click', () => {
        this.input.value = term;
        this.render();
        this.input.focus();
      });
      p.append(btn);
    });
    p.append('.');
    return p;
  }

  render() {
    if (!this.index) return;
    const query = this.input.value;
    const terms = tokenize(query);
    this.clearBtn.hidden = query.length === 0;
    this.options = [];
    this.activeIndex = -1;
    this.elsewhereAction = null;

    if (!terms.length) {
      this.resultsEl.replaceChildren(this.renderSuggestions('Type to search everything — try '));
      this.statusEl.textContent = '';
      this.input.removeAttribute('aria-activedescendant');
      return;
    }

    const { groups, elsewhereCount } = queryIndex(this.index, query, this.scope);
    if (!groups.length) {
      const scopeLabel = this.scopeList().find((s) => s.id === this.scope)?.label ?? this.scope;
      if (elsewhereCount > 0 && this.scope !== 'all') {
        const switchBtn = el('button', { class: 'ta-search__suggest', type: 'button' },
          `${elsewhereCount} result${elsewhereCount === 1 ? '' : 's'} elsewhere`);
        const switchToAll = () => {
          this.scope = 'all';
          this.renderScopes();
          this.render();
          this.input.focus();
        };
        switchBtn.addEventListener('click', switchToAll);
        this.elsewhereAction = switchToAll;
        this.resultsEl.replaceChildren(el('p', { class: 'ta-search__state' },
          `Nothing for “${query.trim()}” in ${scopeLabel}. `,
          switchBtn,
          ' — press ',
          el('kbd', { class: 'ta-search__kbd' }, 'enter')));
        this.statusEl.textContent = `No results in ${scopeLabel}; ${elsewhereCount} results elsewhere.`;
      } else {
        this.resultsEl.replaceChildren(
          el('p', { class: 'ta-search__state' }, `Nothing matched “${query.trim()}”.`),
          this.renderSuggestions('Try '));
        this.statusEl.textContent = `No results for ${query.trim()}.`;
      }
      this.input.removeAttribute('aria-activedescendant');
      return;
    }

    const fragment = document.createDocumentFragment();
    let optionCounter = 0;

    const registerOption = (anchor) => {
      const idx = optionCounter++;
      anchor.id = `${this.listID}-opt-${idx}`;
      anchor.setAttribute('role', 'option');
      anchor.setAttribute('aria-selected', 'false');
      anchor.addEventListener('pointerenter', () => this.setActive(idx, false));
      anchor.addEventListener('click', () => this.close());
      this.options.push(anchor);
      return anchor;
    };

    for (const group of groups) {
      const { page, sections } = group;
      const snippet = makeSnippet(page.summary, terms, 155);
      const pageLink = registerOption(el('a', {
        class: 'ta-search__item ta-search__page',
        href: page.path,
      },
      el('span', { class: 'ta-search__page-head' },
        el('span', { class: 'ta-search__page-title' }, highlightText(page.title, terms)),
        el('span', { class: 'ta-search__badge' }, page.scopeLabel)),
      ...(snippet ? [el('span', { class: 'ta-search__excerpt' }, highlightText(snippet, terms))] : [])));

      const groupEl = el('div', { class: 'ta-search__group' }, pageLink);

      if (sections.length) {
        const subList = el('div', { class: 'ta-search__subs' });
        for (const sec of sections) {
          const secSnippet = makeSnippet(sec.text, terms, 130);
          const subLink = registerOption(el('a', {
            class: 'ta-search__item ta-search__sub',
            href: `${page.path}#${sec.id}`,
          },
          el('span', { class: 'ta-search__bullet', 'aria-hidden': 'true' }),
          el('span', { class: 'ta-search__sub-body' },
            el('span', { class: 'ta-search__sub-heading' }, highlightText(sec.heading, terms)),
            ...(secSnippet ? [el('span', { class: 'ta-search__excerpt' }, highlightText(secSnippet, terms))] : []))));
          subList.append(subLink);
        }
        groupEl.append(subList);
      }

      fragment.append(groupEl);
    }

    this.resultsEl.replaceChildren(fragment);
    this.setActive(0, false);
    this.statusEl.textContent = `${groups.length} page${groups.length === 1 ? '' : 's'} matched.`;
  }
}

if (!customElements.get('ta-search')) customElements.define('ta-search', SiteSearch);
