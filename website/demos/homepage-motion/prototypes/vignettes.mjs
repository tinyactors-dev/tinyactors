export default {
  placements: [
    {
      scene: 'reconnect',
      target: '#use-cases .features',
      position: 'afterend',
      className: 'vignette-reconnect',
      options: { seconds: 13 },
    },
    {
      scene: 'capacity',
      target: '#capacity .section__body',
      position: 'beforeend',
      className: 'vignette-capacity',
      options: { seconds: 18, depth: 7 },
    },
    {
      scene: 'property',
      target: '#simulation .preview-exhibit--replay',
      position: 'afterend',
      className: 'vignette-property',
      options: { seconds: 23 },
    },
  ],
  css: `
    [data-design="vignettes"] :is(.vignette-reconnect, .vignette-capacity, .vignette-property) {
      grid-column: 1 / -1;
      margin-block: clamp(.85rem, 3vw, 2.45rem) 0;
      align-self: stretch;
    }
    [data-design="vignettes"] .vignette-reconnect .motion {
      --motion-paper: #152526;
      --motion-ink: #f3f5e7;
      --motion-muted: #b6ccc2;
      --motion-rule: #43615a;
      --motion-green: #c1eeb8;
      --motion-green-bg: #264537;
      --motion-ochre: #e8c68a;
      --motion-red: #f0a99b;
    }
    [data-design="vignettes"] .vignette-reconnect :is(.motion__chart, .motion__socket, .motion__editor) {
      --motion-paper: #1c3130;
    }
    [data-design="vignettes"] .vignette-reconnect .motion__chart-frame {
      background: #142423;
    }
    [data-design="vignettes"] .vignette-reconnect scxml-view {
      --scxml-color-scheme: dark;
      --scxml-bg: #142423;
      --scxml-surface: #1c3130;
      --scxml-surface-2: #25413a;
      --scxml-fg: #f3f5e7;
      --scxml-fg-muted: #b6ccc2;
      --scxml-fg-faint: #aac3b6;
      --scxml-border: #42665b;
      --scxml-border-2: #5c8274;
      --scxml-accent: #abd9a1;
      --scxml-accent-text: #c1eeb8;
      --scxml-on-accent: #152526;
      --scxml-running: #afdca6;
      --scxml-running-bg: #294a3a;
    }
    [data-design="vignettes"] .vignette-reconnect .motion__status { background: #423a2b; }
    [data-design="vignettes"] .vignette-reconnect [data-connection="online"] .motion__status {
      background: #264537;
    }
    [data-design="vignettes"] .vignette-reconnect [data-impact] .motion__status {
      background: #49312d;
    }

    [data-design="vignettes"] .vignette-capacity .motion {
      --motion-paper: #edf2e2;
      --motion-ink: #20362a;
      --motion-muted: #3a5546;
      --motion-rule: #829782;
      --motion-green: #28523a;
    }
    [data-design="vignettes"] .vignette-capacity .capacity-illustration {
      height: clamp(20rem, 41vw, 32rem);
    }

    [data-design="vignettes"] #simulation:has(.vignette-property) .preview-exhibit--replay[aria-hidden="true"] {
      display: none;
    }
    [data-design="vignettes"] .vignette-property .motion {
      --motion-paper: #edf0e8;
      --motion-ink: #202c33;
      --motion-muted: #394b55;
      --motion-rule: #90a5a9;
      --motion-green: #2f6047;
      --motion-red: #903e38;
    }
    [data-design="vignettes"] .vignette-property .pt-board { background: #e2e8e4; }
    [data-design="vignettes"] .vignette-property .pt-processor { background: #d3e2d9; }
    [data-design="vignettes"] .vignette-property .pt-board[data-focused] .pt-processor {
      background: #c5dace;
    }
  `,
  summary: 'A dark reconnect console leads into an open pale capacity plate, followed by a quiet property-testing sheet in the slate simulation band.',
};
