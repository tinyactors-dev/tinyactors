export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .section__body > .prose + .prose',
      position: 'afterend',
      className: 'editorial-broadside',
      options: { seconds: 19, depth: 6 },
    },
    {
      scene: 'property',
      target: '#simulation .section__body > .features',
      position: 'afterend',
      className: 'editorial-proof-sheet',
      options: { seconds: 23 },
    },
    {
      scene: 'reconnect',
      target: '#tools .section__body > .features',
      position: 'beforebegin',
      className: 'editorial-inspection',
      options: { seconds: 16 },
    },
  ],
  css: `
    body[data-design="editorial"] .prototype-motion {
      min-width: 0;
      margin-block: clamp(12px, 2vw, 29px);
    }

    body[data-design="editorial"] .editorial-broadside {
      grid-column: 1 / -1;
      border-block: 3px double var(--broadside-soft);
    }

    body[data-design="editorial"] .editorial-broadside .motion {
      --motion-paper: var(--broadside);
      --motion-ink: var(--broadside-ink);
      --motion-muted: var(--broadside-soft);
      --motion-rule: color-mix(in srgb, var(--broadside-soft) 46%, var(--broadside));
      --motion-green: var(--broadside-spot);
      border: 0;
      background: transparent;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-illustration {
      height: clamp(18rem, 39vw, 30rem);
      background-image: none;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-shell .capacity-face {
      fill: var(--broadside-spot);
      fill-opacity: .07;
      stroke: var(--broadside-soft);
    }

    body[data-design="editorial"] .editorial-broadside .capacity-actor,
    body[data-design="editorial"] .editorial-broadside .capacity-unit {
      --capacity-top: #e2a8a6;
      --capacity-left: #a4676b;
      --capacity-right: #a97c76;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-actor--ochre {
      --capacity-top: #e7c2a3;
      --capacity-left: #ac8365;
      --capacity-right: #9c624e;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-actor--slate {
      --capacity-top: #ddc9bb;
      --capacity-left: #a89285;
      --capacity-right: #86706a;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-icon {
      stroke: #32201e;
    }

    body[data-design="editorial"] .editorial-broadside .capacity-terminal .capacity-icon {
      stroke: var(--broadside-ink);
    }

    body[data-design="editorial"] .editorial-broadside .capacity-caption {
      min-height: 3.65rem;
      align-items: center;
      color: var(--broadside-ink);
      font: 400 clamp(1.05rem, 1.65vw, 1.35rem)/1.22 var(--font-serif);
    }

    body[data-design="editorial"] .editorial-proof-sheet {
      width: min(100%, 68rem);
      justify-self: end;
      border-block: 1px solid var(--paper-rule);
    }

    body[data-design="editorial"] .editorial-inspection {
      width: min(100%, 67rem);
      justify-self: start;
      border-block: 1px solid var(--paper-rule);
    }

    body[data-design="editorial"] :is(.editorial-proof-sheet, .editorial-inspection) .motion {
      --motion-paper: #fbf3e8;
      --motion-ink: #271f1c;
      --motion-muted: #634e46;
      --motion-rule: #b6a094;
      --motion-red: #96384a;
      --motion-green: #315a46;
      --motion-green-bg: #e1e9d8;
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-head {
      background: var(--motion-paper);
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-rule {
      letter-spacing: -.03em;
      font: 400 clamp(1.75rem, 3.8vw, 3.12rem)/1.02 var(--font-display);
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-steps li[aria-current] {
      color: var(--motion-red);
      border-color: var(--motion-red);
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-board {
      background: #f0e2d4;
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-processor {
      background: #ead9ca;
    }

    body[data-design="editorial"] .editorial-proof-sheet .pt-board[data-focused] .pt-processor,
    body[data-design="editorial"] .editorial-inspection .motion__chart-frame {
      background: #efe3d5;
    }

    body[data-design="editorial"] .editorial-inspection .motion__pairing {
      padding: clamp(14px, 2.4vw, 35px);
    }

    @media (max-width: 700px) {
      body[data-design="editorial"] .editorial-broadside .capacity-illustration {
        height: clamp(15rem, 72vw, 24rem);
      }
    }
  `,
  summary: 'A reversed capacity diagram in the dark spread, a property-test proof sheet set to the right, and an inspection panel aligned left under tooling.',
};
