export default {
  placements: [
    { scene: 'ant', target: '.hero__body', className: 'ta-instrument field-guide-motion--ant', options: { live: true, backdrop: 'field-guide-anthill-backdrop' } },
    {
      scene: 'capacity', target: '#capacity .preview-exhibit--capacity', position: 'afterend',
      className: 'ta-instrument field-guide-motion--capacity',
      options: {
        seconds: 24, openingSeconds: 13, fillSeconds: 9, drafting: true,
        memoryBenchmark: {
          value: '532 B', href: '/performance/#actors',
          context: 'per started counter actor in Node.js at one million actors.',
        },
      },
    },
    { scene: 'property', target: '#simulation .section__body', position: 'afterend', className: 'ta-instrument field-guide-motion--property', options: { seconds: 21, bookmarks: true } },
    { scene: 'deployment', target: '#updates .figure__scroll', position: 'afterend', className: 'ta-instrument field-guide-motion--deploy' },
  ],
  summary: 'The live Anthill fills the hero behind a statechart that follows one of its ants. Below are actor scale, generated tests and live chart updates.',
  css: '',
};
