export default {
  placements: [
    { scene: 'ant', target: '.hero__body', className: 'ta-instrument field-guide-motion--ant', options: { live: true } },
    { scene: 'capacity', target: '#capacity .preview-exhibit--capacity', position: 'afterend', className: 'ta-instrument field-guide-motion--capacity', options: { seconds: 24, openingSeconds: 13, fillSeconds: 9, drafting: true } },
    { scene: 'property', target: '#simulation .section__body', position: 'afterend', className: 'ta-instrument field-guide-motion--property', options: { seconds: 21, bookmarks: true } },
    { scene: 'deployment', target: '#updates .figure__scroll', position: 'afterend', className: 'ta-instrument field-guide-motion--deploy' },
  ],
  summary: 'The Field Guide follows a live ant alongside its statechart, then shows actor scale, generated tests and live chart updates.',
  css: '',
};
