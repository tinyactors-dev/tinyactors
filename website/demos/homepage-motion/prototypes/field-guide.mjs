export default {
  placements: [
    { scene: 'ant', target: '.hero__body', className: 'ta-instrument field-guide-motion--ant', options: { live: true, backdrop: 'field-guide-anthill-backdrop' } },
    { scene: 'reconnect', target: '#use-cases .features', position: 'afterend', className: 'ta-instrument field-guide-motion--reconnect', options: { seconds: 15, controlsAbove: true } },
    {
      scene: 'capacity', target: '#capacity .preview-exhibit--capacity', position: 'afterend',
      className: 'ta-instrument field-guide-motion--capacity',
      options: {
        seconds: 24, openingSeconds: 13, fillSeconds: 9, drafting: true,
        benchmark: 'websocket-capacity.json',
      },
    },
    { scene: 'property', target: '#simulation .section__body', position: 'afterend', className: 'ta-instrument field-guide-motion--property', options: { seconds: 21, bookmarks: true, rule: 'Each disconnect starts a new 30-second retry window' } },
    { scene: 'deployment', target: '#updates .figure__scroll', position: 'afterend', className: 'ta-instrument field-guide-motion--deploy' },
  ],
  summary: 'The live Anthill fills the hero behind a statechart that follows one of its ants. Below are WebSocket reconnect, actor scale, generated tests and live chart updates.',
  css: '',
};
