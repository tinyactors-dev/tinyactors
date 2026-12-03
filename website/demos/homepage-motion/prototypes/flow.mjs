export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .section__body > .prose:nth-child(2)',
      position: 'afterend',
      className: 'flow-network',
      options: { seconds: 18, depth: 5 },
      study: [[.19, .34], [.71, .98]],
    },
    {
      scene: 'reconnect',
      target: '#simulation .section__body > .features',
      position: 'beforebegin',
      className: 'flow-reconnect',
      options: { seconds: 15, draft: 'Watch new uploads.' },
      study: [[.15, .41], [.72, .89]],
    },
    {
      scene: 'property',
      target: '#simulation .section__body > .features',
      position: 'afterend',
      className: 'flow-replay',
      options: { seconds: 23 },
      study: [[.243, .38], [.81, .97]],
    },
  ],
  css: `
    body[data-design="flow"] :is(.flow-network, .flow-reconnect, .flow-replay) {
      --flow-connector: clamp(2rem, 4.75vw, 4.6rem);
      position: relative;
      grid-column: 1 / -1;
      margin-block: 0;
      border-top: 2px solid var(--flow-copper);
    }

    body[data-design="flow"] .flow-network { margin-top: .5rem; }

    body[data-design="flow"] :is(.flow-network, .flow-reconnect, .flow-replay)::before {
      content: '';
      position: absolute;
      top: -2px;
      inset-inline-start: calc(-1 * var(--flow-connector));
      width: var(--flow-connector);
      border-top: 1px solid var(--flow-copper);
      pointer-events: none;
    }

    body[data-design="flow"] :is(.flow-network, .flow-reconnect, .flow-replay) .motion {
      --motion-paper: #fcf8ee;
      --motion-ink: #29251d;
      --motion-muted: #645748;
      --motion-rule: #cabb9f;
      --motion-green: #874817;
      --motion-green-bg: #f5dfc2;
      --motion-ochre: #765122;
      --motion-red: #963b3b;
      border-top: 0;
    }

    body[data-design="flow"] .flow-network .capacity-illustration {
      height: clamp(18rem, 37vw, 27.5rem);
      background-image: none;
    }

    body[data-design="flow"] .flow-network .capacity-actor,
    body[data-design="flow"] .flow-network .capacity-unit {
      --capacity-top: #e7c89c;
      --capacity-left: #a76e42;
      --capacity-right: #be8d5f;
    }

    body[data-design="flow"] .flow-network .capacity-actor--ochre {
      --capacity-top: #eee0b9;
      --capacity-left: #c9ae76;
      --capacity-right: #b48b57;
    }

    body[data-design="flow"] .flow-network .capacity-actor--slate {
      --capacity-top: #d3ddd4;
      --capacity-left: #a2b3a5;
      --capacity-right: #889b8b;
    }

    body[data-design="flow"] .flow-network .capacity-shell .capacity-face {
      fill: #f4e3c9;
      stroke: var(--motion-green);
    }

    body[data-design="flow"] .flow-reconnect .motion__pairing {
      grid-template-columns: minmax(0, .8fr) minmax(0, 1.2fr);
      gap: clamp(.85rem, 3.2vw, 2.5rem);
      padding: clamp(.8rem, 2.5vw, 1.8rem);
    }

    body[data-design="flow"] .flow-reconnect .motion__chart-frame {
      height: clamp(24rem, 35vw, 30rem);
      background: #f3ead9;
    }

    body[data-design="flow"] .flow-reconnect scxml-view {
      --scxml-accent: #945011;
      --scxml-accent-text: #874817;
      --scxml-accent-subtle: #f5dfc2;
      --scxml-running: #945011;
      --scxml-running-bg: #f5dfc2;
    }

    body[data-design="flow"] .flow-replay .pt-board { background: #f1e7d6; }
    body[data-design="flow"] .flow-replay .pt-processor { background: #f7eddb; }
    body[data-design="flow"] .flow-replay .pt-rail { color: #947a5c; }
    body[data-design="flow"] .flow-replay .pt-packet { border-color: #b4976d; }

    @media (max-width: 700px) {
      body[data-design="flow"] .flow-reconnect .motion__pairing {
        grid-template-columns: minmax(0, 1fr);
      }
    }

    @media (max-width: 620px) {
      body[data-design="flow"] :is(.flow-network, .flow-reconnect, .flow-replay) {
        --flow-connector: 1.2rem;
      }
    }
  `,
  summary: 'The existing copper rail branches into a network plate, then follows a WebSocket interruption and its property-test replay.',
};
