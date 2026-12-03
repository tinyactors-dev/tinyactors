export default {
  placements: [
    { scene: 'ant', target: '.hero__body', position: 'beforeend', className: 'field-guide-motion field-guide-motion--ant', options: { aspect: '1280 / 556', loop: false } },
    { scene: 'capacity', target: '#capacity .preview-exhibit--capacity', position: 'afterend', className: 'field-guide-motion field-guide-motion--capacity', options: { seconds: 13, depth: 6 } },
    { scene: 'property', target: '#simulation .section__body', position: 'afterend', className: 'field-guide-motion field-guide-motion--property', options: { seconds: 17 } },
  ],
  summary: 'The Field Guide follows its large ant portrait with the live Anthill, then uses two paper exhibits to show how actors scale and how tests find failures.',
  css: `
    body[data-design="field-guide"] .field-guide-motion {
      min-width: 0;
      border: 1px solid var(--field-rule);
      padding: clamp(.25rem, .8vw, .65rem);
      background: var(--field-soft);
    }

    body[data-design="field-guide"] .field-guide-motion .motion {
      --motion-paper: #faf6ea;
      --motion-ink: #242d23;
      --motion-muted: #505b4b;
      --motion-rule: #cfc8b3;
      --motion-green: #194733;
      --motion-green-bg: #e5e8ce;
      --motion-ochre: #94632c;
    }

    body[data-design="field-guide"] .field-guide-motion--ant {
      width: 100%;
      background: var(--field-plate);
      align-self: start;
      margin-block: 0;
    }

    body[data-design="field-guide"] #capacity .section__body:has(.field-guide-motion--capacity) > .preview-exhibit--capacity {
      display: none;
    }

    body[data-design="field-guide"] .field-guide-motion--capacity {
      grid-column: 1 / -1;
      background: var(--field-pine);
      border-color: var(--field-inverse-rule);
    }

    body[data-design="field-guide"] .field-guide-motion--capacity .capacity-illustration {
      height: clamp(17rem, 27vw, 26rem);
    }

    body[data-design="field-guide"] .field-guide-motion--property {
      width: min(100%, 61rem);
      margin: clamp(1.6rem, 4vw, 3rem) auto 0;
    }

    body[data-design="field-guide"] .field-guide-motion--property .pt-board {
      background: #efe7d5;
    }

    body[data-design="field-guide"] .field-guide-motion--property .pt-processor {
      background: #e5e8ce;
    }

    @media (min-width: 800px) {
      body[data-design="field-guide"] .hero__body:has(> .field-guide-motion--ant) {
        grid-template-columns: minmax(0, 1.07fr) minmax(0, .93fr);
        column-gap: clamp(1.65rem, 4.5vw, 4rem);
      }

      body[data-design="field-guide"] .hero__body:has(> .field-guide-motion--ant)::before,
      body[data-design="field-guide"] .hero__body:has(> .field-guide-motion--ant)::after {
        grid-area: 1 / 2 / span 2;
        max-width: 15rem;
      }

      body[data-design="field-guide"] .hero__body:has(> .field-guide-motion--ant)::after {
        max-width: 13.75rem;
      }

      body[data-design="field-guide"] .hero__body > .field-guide-motion--ant {
        grid-area: 3 / 2 / span 3;
      }
    }

    @media (min-width: 980px) {
      body[data-design="field-guide"] #capacity .section__body > .field-guide-motion--capacity {
        grid-area: 1 / 2 / span 3;
        align-self: start;
        margin-block: 0;
      }

      body[data-design="field-guide"] #capacity .section__body:has(.field-guide-motion--capacity) > :is(.prose, .actions) {
        grid-column: 1;
      }
    }
  `,
};
