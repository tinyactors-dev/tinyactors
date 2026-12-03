export default {
  placements: [
    {
      scene: 'capacity',
      target: '.hero__body',
      position: 'beforeend',
      className: 'blueprint-process',
      options: { seconds: 17, depth: 5 },
    },
    {
      scene: 'reconnect',
      target: '#use-cases .section__body',
      position: 'beforeend',
      className: 'blueprint-connection',
      options: { seconds: 13 },
    },
    {
      scene: 'property',
      target: '#simulation .section__body > .prose',
      position: 'afterend',
      className: 'blueprint-testing',
      options: { seconds: 23 },
    },
  ],
  summary: 'A capacity plate sits beside the cobalt hero, followed by a connection drawing and the corresponding test on the simulation sheet.',
  css: `
    body[data-design="blueprint"] .prototype-motion {
      min-width: 0;
      border: 1px solid #9db5e1;
    }

    body[data-design="blueprint"] .prototype-motion > .motion {
      --motion-paper: #f7faff;
      --motion-ink: #132546;
      --motion-muted: #364f77;
      --motion-rule: #b6c8e8;
      --motion-green: #2148a8;
      --motion-green-bg: #e0eaff;
      --motion-ochre: #84601e;
      --motion-red: #963b47;
    }

    body[data-design="blueprint"] .blueprint-process {
      grid-area: process;
      align-self: center;
      border-color: #9ab4f0;
    }

    body[data-design="blueprint"] .hero__body:has(> .blueprint-process) {
      grid-template:
        "headline" auto
        "lede" auto
        "install" auto
        "actions" auto
        "process" auto
        "metrics" auto / minmax(0, 1fr);
    }

    body[data-design="blueprint"] .blueprint-process .capacity-illustration {
      --plate-grid: color-mix(in srgb, #6e8ac4 22%, transparent);
      height: clamp(14rem, 42vw, 23rem);
      background-image:
        linear-gradient(to right, var(--plate-grid) 1px, transparent 1px),
        linear-gradient(to bottom, var(--plate-grid) 1px, transparent 1px);
      background-size: 24px 24px;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-actor,
    body[data-design="blueprint"] .blueprint-process .capacity-unit {
      --capacity-top: #e1eaff;
      --capacity-left: #a7bee8;
      --capacity-right: #779bd8;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-unit {
      --capacity-top: #b9d1ff;
      --capacity-left: #567dbe;
      --capacity-right: #86abe7;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-actor--ochre {
      --capacity-top: #eee1bd;
      --capacity-left: #d3b975;
      --capacity-right: #b59c64;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-actor--slate {
      --capacity-top: #e0e7f2;
      --capacity-left: #a0b3cc;
      --capacity-right: #8299b6;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-shell .capacity-face {
      fill: #d9e7ff;
      stroke: #5577af;
    }

    body[data-design="blueprint"] .blueprint-process .capacity-caption {
      min-height: 3.25rem;
      padding: .65rem 1rem;
      font: .82rem/1.35 var(--font-mono);
    }

    body[data-design="blueprint"] .blueprint-connection {
      width: min(100%, 68rem);
      margin: clamp(.85rem, 2.8vw, 1.8rem) auto 0;
    }

    body[data-design="blueprint"] .blueprint-connection .motion__chart-frame {
      height: clamp(22rem, 36vw, 28rem);
      background: #eaf1ff;
    }

    body[data-design="blueprint"] .blueprint-connection scxml-view {
      --scxml-bg: #f7faff;
      --scxml-surface: #fff;
      --scxml-surface-2: #eef4ff;
      --scxml-border: #b6c8e8;
      --scxml-border-2: #8ca7d2;
      --scxml-fg: #132546;
      --scxml-fg-muted: #314968;
      --scxml-running: #1b41b1;
      --scxml-running-bg: #e1eaff;
    }

    body[data-design="blueprint"] .blueprint-testing {
      width: min(100%, 68rem);
      margin-block: .35rem .7rem;
    }

    body[data-design="blueprint"] .blueprint-testing .pt-board {
      background: #edf3fd;
    }

    body[data-design="blueprint"] .blueprint-testing .pt-processor {
      background: #e3edff;
    }

    body[data-design="blueprint"] .blueprint-testing .token--circle {
      background: #335aa6;
    }

    @media (min-width: 61rem) {
      body[data-design="blueprint"] .hero__body:has(> .blueprint-process) {
        grid-template:
          "headline process" auto
          "lede process" auto
          "install process" auto
          "actions process" auto
          "metrics metrics" auto / minmax(0, 4fr) minmax(0, 5fr);
        column-gap: clamp(1.65rem, 4vw, 4.25rem);
      }

      body[data-design="blueprint"] .hero__body:has(> .blueprint-process) > .hero__headline {
        max-width: 13ch;
        font-size: clamp(3.2rem, 5vw, 4.6rem);
      }

      body[data-design="blueprint"] .hero .stats {
        gap: clamp(2rem, 8vw, 7rem);
        margin: 0;
        grid-template-columns: repeat(2, minmax(0, max-content));
      }

      body[data-design="blueprint"] .blueprint-process .capacity-illustration {
        height: clamp(19rem, 33vw, 27rem);
      }
    }

    @media (max-width: 25rem) {
      body[data-design="blueprint"] .blueprint-process .capacity-caption {
        min-height: 3.9rem;
      }
    }
  `,
};
