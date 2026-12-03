export default {
  placements: [
    {
      scene: 'capacity',
      target: '#capacity .preview-exhibit--capacity',
      position: 'afterend',
      className: 'patchwork-capacity',
      options: { depth: 4, seconds: 17 },
    },
    {
      scene: 'property',
      target: '#simulation .section__body > .features',
      position: 'afterend',
      className: 'patchwork-property',
      options: { seconds: 24 },
    },
    {
      scene: 'reconnect',
      target: '#tools .section__body > .features',
      position: 'beforebegin',
      className: 'patchwork-inspector',
      options: { seconds: 14, editor: 'WebSocket client' },
    },
  ],
  css: `
    body[data-design="patchwork"] #capacity .section__body:has(.patchwork-capacity) > .preview-exhibit--capacity,
    body[data-design="patchwork"] #simulation .section__body:has(.patchwork-property) > .preview-exhibit--replay {
      display: none;
    }

    body[data-design="patchwork"] :is(.patchwork-capacity, .patchwork-property, .patchwork-inspector) {
      grid-column: 1 / -1;
      margin-block: clamp(.85rem, 2vw, 1.65rem);
    }

    body[data-design="patchwork"] .patchwork-capacity .motion {
      --motion-paper: #f0f7ef;
      --motion-ink: #19382d;
      --motion-muted: #385648;
      --motion-rule: #a4baa8;
      --motion-green: #23594a;
    }

    body[data-design="patchwork"] .patchwork-capacity .capacity-illustration {
      height: auto;
      aspect-ratio: 620 / 390;
      background: transparent;
    }

    body[data-design="patchwork"] .patchwork-capacity .capacity-caption {
      min-height: 3.4rem;
      padding: .65rem .8rem;
    }

    body[data-design="patchwork"] .patchwork-property {
      width: min(100%, 46rem);
      justify-self: end;
    }

    body[data-design="patchwork"] .patchwork-property .motion {
      --motion-paper: #f8f6fd;
      --motion-ink: #2a263b;
      --motion-muted: #4a465d;
      --motion-rule: #b7b2cc;
      --motion-green: #3e4a77;
      --motion-green-bg: #e8e7f7;
      --motion-red: #963b50;
    }

    body[data-design="patchwork"] .patchwork-property .pt-board {
      background: #f0eef9;
    }

    body[data-design="patchwork"] .patchwork-property .pt-processor {
      background: #e4e6f4;
    }

    body[data-design="patchwork"] .patchwork-inspector .motion {
      --motion-paper: #fdfcf8;
      --motion-ink: #292d3b;
      --motion-muted: #505568;
      --motion-rule: #b2b7c8;
      --motion-green: #3d4c77;
      --motion-green-bg: #e5e9f8;
    }

    body[data-design="patchwork"] .patchwork-inspector .motion__pairing {
      gap: .85rem;
      padding: clamp(.65rem, 1.45vw, 1.25rem);
    }

    body[data-design="patchwork"] .patchwork-inspector .motion__chart-frame {
      height: clamp(22rem, 35vw, 27rem);
      background: #f0f1f8;
    }

    @media (min-width: 1000px) {
      body[data-design="patchwork"] #capacity:has(.patchwork-capacity) {
        align-self: start;
      }

      body[data-design="patchwork"] #simulation .section__body:has(> .patchwork-property) {
        grid-template-columns: minmax(0, 1fr);
      }

      body[data-design="patchwork"] .patchwork-inspector {
        width: min(100%, 50rem);
        justify-self: end;
      }
    }
  `,
  summary: 'A compact mint process diagram sits alongside a larger lilac simulation tile, with reconnect tucked into the wider inspection column.',
};
