export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .section__body',
      position: 'beforeend',
      className: 'poster-process',
      options: { seconds: 16, depth: 6 },
    },
    {
      scene: 'property',
      target: '#simulation .section__body',
      position: 'beforeend',
      className: 'poster-property',
      options: { seconds: 22 },
    },
    {
      scene: 'reconnect',
      target: '#tools .section__body',
      position: 'beforeend',
      className: 'poster-reconnect',
      options: { seconds: 13 },
    },
  ],
  css: `
    [data-design="poster"] #capacity:has(.poster-process) .preview-exhibit--capacity {
      display: none;
    }
    [data-design="poster"] .poster-process {
      width: 100%;
      border: 2px solid #6f5c46;
    }
    [data-design="poster"] .poster-process .motion {
      --motion-paper: #27221c;
      --motion-rule: #695b46;
      --motion-ink: #fff7e6;
      --motion-muted: #e9d8b7;
      --motion-green: #e6ea72;
      --bg-grid: none;
    }
    [data-design="poster"] .poster-process .capacity-illustration {
      height: clamp(18rem, 34vw, 29rem);
    }
    [data-design="poster"] .poster-process .capacity-actor,
    [data-design="poster"] .poster-process .capacity-unit {
      --capacity-top: #e6ea72;
      --capacity-left: #596032;
      --capacity-right: #a4a855;
    }
    [data-design="poster"] .poster-process .capacity-actor--ochre {
      --capacity-top: #f0bf80;
      --capacity-left: #795334;
      --capacity-right: #be8753;
    }
    [data-design="poster"] .poster-process .capacity-actor--slate {
      --capacity-top: #ddd4c2;
      --capacity-left: #686459;
      --capacity-right: #969286;
    }
    [data-design="poster"] .poster-process .capacity-actor .capacity-icon {
      stroke: var(--poster-ink);
    }
    [data-design="poster"] .poster-process .capacity-shell .capacity-face {
      fill: #695b46;
      fill-opacity: .18;
      stroke: #b7ad7d;
    }
    [data-design="poster"] .poster-process .capacity-caption {
      min-height: 3rem;
      padding-block: .65rem;
      font-family: var(--font-mono);
    }

    [data-design="poster"] .poster-property {
      min-width: 0;
      align-self: start;
      border: 2px solid var(--poster-ink);
      box-shadow: .36rem .36rem 0 var(--poster-ink);
    }
    [data-design="poster"] .poster-property .motion {
      --motion-paper: var(--poster-paper);
      --motion-ink: var(--poster-ink);
      --motion-muted: #524434;
      --motion-rule: #b7a795;
      --motion-green: #315a3f;
      --motion-red: #962e20;
    }
    [data-design="poster"] .poster-property .pt-rule {
      font: 600 clamp(1.25rem, 2.6vw, 2.4rem)/1.04 var(--font-sans);
      letter-spacing: -.05em;
    }
    [data-design="poster"] .poster-property .pt-board { background: #f6ead3; }
    [data-design="poster"] .poster-property .pt-processor { background: #eef0bf; }
    [data-design="poster"] .poster-property .pt-board[data-focused] .pt-processor {
      background: #e7e9a4;
    }

    [data-design="poster"] .poster-reconnect {
      padding: clamp(.45rem, 1.8vw, 1.2rem);
      border: 2px solid var(--poster-ink);
      background: var(--poster-red);
    }
    [data-design="poster"] .poster-reconnect .motion {
      --motion-paper: var(--poster-paper);
      --motion-ink: var(--poster-ink);
      --motion-muted: #564637;
      --motion-rule: #b7a795;
      --motion-red: #9c2c1e;
      border: 1px solid var(--poster-ink);
    }
    [data-design="poster"] .poster-reconnect .motion__chart-frame { background: #f4e3cb; }

    @media (min-width: 68rem) {
      [data-design="poster"] #capacity .section__body:has(.poster-process) {
        grid-template-columns: minmax(0, .66fr) minmax(0, 1.34fr);
        grid-template-rows: auto auto minmax(0, 1fr);
        align-items: start;
        column-gap: clamp(1.5rem, 3.6vw, 3rem);
      }
      [data-design="poster"] #capacity .section__body:has(.poster-process) > :is(.prose, .actions) {
        grid-column: 1;
      }
      [data-design="poster"] .poster-process {
        grid-column: 2;
        grid-row: 1 / 4;
      }
      [data-design="poster"] #simulation .section__body:has(.poster-property) {
        grid-template-columns: minmax(0, .72fr) minmax(0, 1.28fr);
        grid-template-rows: auto minmax(0, 1fr);
        align-items: start;
        column-gap: clamp(1.5rem, 3.6vw, 3rem);
      }
      [data-design="poster"] #simulation .section__body:has(.poster-property) > :is(.prose, .features) {
        grid-column: 1;
      }
      [data-design="poster"] .poster-property {
        grid-column: 2;
        grid-row: 1 / 3;
      }
    }
  `,
  summary: 'An acid-ink capacity diagram and a framed test sheet punctuate Poster’s broad color bands. A coral frame turns live inspection into a third beat.',
};
