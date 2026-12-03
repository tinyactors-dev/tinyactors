export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .section__body > .prose + .prose',
      position: 'afterend',
      className: 'research-capacity',
      options: { seconds: 18, depth: 7 },
    },
    {
      scene: 'property',
      target: '#simulation .section__body > .prose',
      position: 'afterend',
      className: 'research-experiment',
      options: { seconds: 19 },
    },
  ],
  css: `
    body[data-design="research"] .research-capacity {
      margin-block: .7rem;
    }

    body[data-design="research"] .research-capacity .motion {
      --motion-paper: #282039;
      --motion-ink: #f5efff;
      --motion-muted: #e4d7f3;
      --motion-rule: #8873a4;
      --motion-green: #dbc5ff;
      background: var(--motion-paper);
      border-inline: 0;
    }

    body[data-design="research"] .research-capacity .capacity-illustration {
      height: clamp(17rem, 34vw, 29rem);
      background-image: none;
    }

    body[data-design="research"] .research-capacity .capacity-actor,
    body[data-design="research"] .research-capacity .capacity-unit {
      --capacity-top: #cfb9ed;
      --capacity-left: #997bbd;
      --capacity-right: #8062a4;
    }

    body[data-design="research"] .research-capacity .capacity-actor--ochre {
      --capacity-top: #e1ca9f;
      --capacity-left: #ba9966;
      --capacity-right: #a78154;
    }

    body[data-design="research"] .research-capacity .capacity-actor--slate {
      --capacity-top: #c5cbdd;
      --capacity-left: #98a1b9;
      --capacity-right: #7d89a6;
    }

    body[data-design="research"] .research-capacity .capacity-actor .capacity-icon {
      stroke: #2a203b;
    }

    body[data-design="research"] .research-capacity .capacity-shell .capacity-face {
      fill: var(--motion-green);
      fill-opacity: .08;
      stroke: var(--motion-rule);
    }

    body[data-design="research"] .research-capacity .capacity-caption {
      min-height: 3.35rem;
      align-items: center;
      color: var(--motion-muted);
      font-size: .88rem;
    }

    body[data-design="research"] .research-experiment {
      width: min(100%, 56rem);
      justify-self: center;
      margin-block: clamp(.85rem, 2.8vw, 2.25rem);
      border-top: 2px solid #6b50af;
    }

    body[data-design="research"] .research-experiment .motion {
      --motion-paper: #fbfaff;
      --motion-ink: #29233d;
      --motion-muted: #514968;
      --motion-rule: #c3b9d5;
      --motion-green: #3c634f;
      --motion-green-bg: #e3ebe1;
      --motion-red: #96384b;
      border-top: 0;
    }

    body[data-design="research"] .research-experiment .pt-head {
      padding-block: clamp(1rem, 2.1vw, 1.65rem);
    }

    body[data-design="research"] .research-experiment .pt-rule {
      font: 600 clamp(1.45rem, 3.2vw, 2.55rem)/1.12 var(--font-sans);
      letter-spacing: -.042em;
    }

    body[data-design="research"] .research-experiment .pt-steps li[aria-current] {
      color: #5138a2;
      border-color: #6b50af;
    }

    body[data-design="research"] .research-experiment .pt-board {
      background: #f3eff8;
    }

    body[data-design="research"] .research-experiment .pt-processor {
      background: #ebe4f4;
    }

    body[data-design="research"] .research-experiment .pt-board[data-focused] .pt-processor {
      background: #e6deee;
    }

    @media (min-width: 62rem) {
      body[data-design="research"] #capacity .section__body {
        max-width: none;
        grid-template-columns: minmax(0, .78fr) minmax(0, 1.36fr);
        grid-template-rows: auto auto 1fr;
        column-gap: clamp(1.5rem, 5vw, 4.5rem);
      }

      body[data-design="research"] #capacity .section__body > .prose:first-child {
        grid-column: 1;
        grid-row: 1;
      }

      body[data-design="research"] #capacity .section__body > .prose:nth-of-type(2) {
        grid-column: 1;
        grid-row: 2;
      }

      body[data-design="research"] #capacity .actions {
        grid-column: 1;
        grid-row: 3;
        align-self: start;
      }

      body[data-design="research"] .research-capacity {
        grid-column: 2;
        grid-row: 1 / 4;
        margin-block: 0;
      }
    }

    @media (min-width: 54rem) and (max-width: 61.99rem) {
      body[data-design="research"] .research-capacity {
        grid-column: 1 / -1;
      }
    }
  `,
  summary: 'The scale exhibit shares a row with the benchmark notes. The timed WebSocket test sits on a pale figure sheet between the simulation claim and its supporting links.',
};
