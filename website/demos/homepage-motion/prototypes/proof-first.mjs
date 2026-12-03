export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .preview-exhibit--capacity',
      position: 'afterend',
      className: 'pf-capacity',
      options: { depth: 5 },
    },
    {
      scene: 'property',
      target: '#simulation .features',
      position: 'afterend',
      className: 'pf-property',
      options: {},
    },
  ],
  css: `
body[data-design="proof-first"] #capacity .section__body:has(> .pf-capacity) > .preview-exhibit--capacity {
  display: none;
}

body[data-design="proof-first"] :is(.pf-capacity, .pf-property) {
  grid-column: 1 / -1;
  min-width: 0;
  width: 100%;
}

body[data-design="proof-first"] .pf-capacity .motion--capacity {
  --motion-paper: #183b30;
  --motion-ink: #fafdf1;
  --motion-muted: #deeadb;
  --motion-rule: #668574;
  --motion-green: #d5ef91;
  --bg-grid:
    linear-gradient(#bad1ba13 1px, transparent 1px) 0 0 / 2.5rem 2.5rem,
    linear-gradient(90deg, #bad1ba13 1px, transparent 1px) 0 0 / 2.5rem 2.5rem;
  border: 1px solid var(--motion-rule);
}

body[data-design="proof-first"] .pf-capacity .capacity-illustration {
  aspect-ratio: 57 / 42;
  height: auto;
  max-height: 31rem;
}

body[data-design="proof-first"] .pf-capacity .capacity-actor .capacity-icon { stroke: #17241d; }

body[data-design="proof-first"] .pf-capacity .capacity-shell .capacity-face {
  fill: #b1c69e;
  fill-opacity: .12;
  stroke: #a7beae;
}

body[data-design="proof-first"] .pf-capacity .capacity-unit {
  --capacity-top: #bfdaa8;
  --capacity-left: #659f78;
  --capacity-right: #8ab18e;
}

body[data-design="proof-first"] .pf-capacity .capacity-caption {
  align-items: center;
  min-height: 3.25rem;
  padding-block: .7rem;
}

body[data-design="proof-first"] .pf-property .motion--property {
  --motion-paper: #fffef8;
  --motion-ink: #17241d;
  --motion-muted: #405048;
  --motion-rule: #a4b1a6;
  --motion-green: #205542;
  --motion-green-bg: #dceada;
  border: 1px solid var(--motion-rule);
}

body[data-design="proof-first"] .pf-property .pt-board { background: #f0f3e9; }
body[data-design="proof-first"] .pf-property .pt-processor { background: #e2ecdc; }

body[data-design="proof-first"] .pf-property .pt-board[data-focused] .pt-processor {
  background: #dceada;
}

@media (min-width: 1000px) {
  body[data-design="proof-first"] #capacity .section__body:has(> .pf-capacity) {
    grid-template-columns: minmax(0, 4fr) minmax(0, 7fr);
    grid-template-rows: max-content max-content 1fr;
    align-items: start;
  }

  body[data-design="proof-first"] #capacity .pf-capacity {
    align-self: start;
    grid-column: 2;
    grid-row: 1 / span 3;
    margin-block: 0;
  }
}

@media (max-width: 700px) {
  body[data-design="proof-first"] .pf-capacity .capacity-caption { min-height: 4.65rem; }
}
`,
  summary: 'A pine drafting plate joins the measured capacity claim, followed by a full-width property-test worksheet on green paper.',
};
