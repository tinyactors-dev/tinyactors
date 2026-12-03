export default {
  placements: [
    {
      scene: 'reconnect',
      target: '.hero > .wrap',
      position: 'beforeend',
      className: 'signal-motion signal-motion--hero',
      options: { seconds: 14 },
    },
    {
      scene: 'capacity',
      target: '#capacity .section__body',
      position: 'beforeend',
      className: 'signal-motion signal-motion--capacity',
      options: { seconds: 17, depth: 6 },
    },
    {
      scene: 'property',
      target: '#simulation .preview-exhibit',
      position: 'afterend',
      className: 'signal-motion signal-motion--property',
      options: { seconds: 25 },
    },
  ],
  summary: 'Signal opens with a live terminal and statechart, then uses a process-scale instrument and a dark property-testing bench.',
  css: `
    .signal-motion {
      min-width: 0;
      border: 1px solid #43583b;
      border-top-color: #8eb255;
      border-radius: .45rem;
      background: #10150e;
      overflow: clip;
    }
    .signal-motion > .motion {
      --motion-paper: #10150e;
      --motion-ink: #edf2e8;
      --motion-muted: #b7c8ad;
      --motion-rule: #485c40;
      --motion-green: #c6f979;
      --motion-green-bg: #243719;
      --motion-ochre: #f0c373;
      --motion-red: #ffa295;
      --motion-sans: var(--font-sans, system-ui, sans-serif);
      --motion-mono: var(--font-mono, ui-monospace, monospace);
    }
    .signal-motion--hero {
      margin-top: clamp(1.75rem, 4vw, 3.75rem);
    }
    .signal-motion--hero .motion__pairing {
      grid-template-columns: minmax(0, .9fr) minmax(0, 1.1fr);
      gap: clamp(.85rem, 2.5vw, 2rem);
      padding: clamp(.85rem, 2.25vw, 1.75rem);
    }
    .signal-motion--hero .motion__chart,
    .signal-motion--hero .motion__editor,
    .signal-motion--hero .motion__socket {
      background: #161e13;
    }
    .signal-motion--hero .motion__draft {
      background: #090c09;
      min-height: 7rem;
    }
    .signal-motion--hero .motion__status {
      background: #372b18;
    }
    .signal-motion--hero [data-connection="online"] .motion__status {
      background: var(--motion-green-bg);
    }
    .signal-motion--hero [data-impact] .motion__status {
      background: #3a231e;
    }
    .signal-motion--hero .motion__chart-frame {
      height: clamp(24rem, 36vw, 29rem);
      background: #10150e;
    }
    .signal-motion--hero .motion__chart-frame scxml-view {
      --scxml-color-scheme: dark;
      --scxml-bg: #10150e;
      --scxml-surface: #161e13;
      --scxml-surface-2: #1c2716;
      --scxml-surface-3: #263822;
      --scxml-running: #c6f979;
      --scxml-running-bg: #263d19;
      --scxml-waiting: #f0c373;
      --scxml-waiting-bg: #3b2d17;
      --scxml-error: #ffa295;
      --scxml-error-bg: #3a231e;
    }
    .signal-motion--capacity .capacity-illustration {
      height: auto;
      aspect-ratio: 570 / 420;
      background-image:
        repeating-linear-gradient(90deg, #a4cf7516 0 1px, transparent 1px 2.5rem),
        repeating-linear-gradient(0deg, #a4cf7516 0 1px, transparent 1px 2.5rem);
    }
    .signal-motion--capacity .capacity-actor,
    .signal-motion--capacity .capacity-unit {
      --capacity-top: #37502a;
      --capacity-left: #24391d;
      --capacity-right: #2c4422;
    }
    .signal-motion--capacity .capacity-actor--ochre {
      --capacity-top: #503c21;
      --capacity-left: #302818;
      --capacity-right: #3e311c;
    }
    .signal-motion--capacity .capacity-actor--slate {
      --capacity-top: #3a4b41;
      --capacity-left: #1f3025;
      --capacity-right: #293d31;
    }
    .signal-motion--capacity .capacity-shell .capacity-face {
      fill: #23351c;
      fill-opacity: .55;
      stroke: #91b878;
    }
    .signal-motion--capacity .capacity-unit .capacity-face { stroke: #6b9558; }
    .signal-motion--capacity .capacity-caption {
      min-height: 3.5rem;
      justify-content: flex-start;
      padding-inline: 1rem;
      text-align: left;
      font: .83rem/1.45 var(--motion-mono);
    }
    .signal-motion--property {
      grid-column: 1 / -1;
      margin-top: clamp(.75rem, 2vw, 1.5rem);
    }
    .signal-motion--property .pt-board {
      background: #0c110a;
    }
    .signal-motion--property .pt-rule {
      font: 540 clamp(1.4rem, 3vw, 2.35rem)/1.12 var(--motion-sans);
      letter-spacing: -.025em;
    }
    .signal-motion--property .pt-processor {
      background: #1a2515;
    }
    .signal-motion--property .pt-board[data-focused] .pt-processor {
      background: #1e3017;
    }
    .signal-motion--property .pt-packet {
      border-color: #829772;
    }
    .signal-motion--property .pt-verdict[data-result="failure"] {
      background: #3a231e;
    }
    .signal-motion--property .pt-rail {
      color: #88a679;
    }
    .signal-motion--property .token--circle { background: #c6f979; }
    .signal-motion--property .token--diamond { background: #e8ad5e; }
    .signal-motion--property .token--square { background: #9dc2c8; }
    @media (min-width: 1030px) {
      body[data-design="signal"] #capacity .section__body:has(> .signal-motion--capacity) {
        grid-template-columns: minmax(17rem, .8fr) minmax(28rem, 1.2fr);
        column-gap: clamp(2.2rem, 4vw, 4.5rem);
        align-items: start;
      }
      body[data-design="signal"] #capacity .section__body > :not(.signal-motion) {
        grid-column: 1;
      }
      .signal-motion--capacity {
        grid-column: 2;
        grid-row: 1 / span 3;
      }
    }
    @media (max-width: 700px) {
      .signal-motion--hero .motion__pairing {
        grid-template-columns: minmax(0, 1fr);
      }
      .signal-motion--hero .motion__draft { min-height: 4.75rem; }
      .signal-motion--hero .motion__chart-frame { height: 23rem; }
    }
  `,
};
