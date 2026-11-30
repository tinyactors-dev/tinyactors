export function mount(element) {
  element.classList.add('export-preview');
  element.insertAdjacentHTML('afterbegin', `
    <p class="export-preview__title">A file sent after access was revoked</p>
    <p class="export-preview__setup">A teammate requests an export of the customer list.</p>
    <table class="export-sequence" aria-label="How the export retry sent the file after access was revoked">
      <thead><tr><th scope="col">Access</th><th scope="col">Worker</th><th scope="col">Retry queue</th><th scope="col">Inbox</th></tr></thead>
      <tbody>
        <tr><td></td><td class="export-sequence__error"><span>First attempt fails</span></td><td class="export-sequence__from-left"><span>Retry added</span></td><td></td></tr>
        <tr><td><span>Access revoked</span></td><td></td><td><span>Retry waits</span></td><td></td></tr>
        <tr><td></td><td class="export-sequence__from-right"><span>Retry runs</span></td><td><span>Job picked up</span></td><td></td></tr>
        <tr><td></td><td><span>File ready</span></td><td></td><td class="export-sequence__from-left export-sequence__error export-sequence__arrival"><span>File arrives</span></td></tr>
      </tbody>
    </table>
    <div class="export-preview__test">
      <p>Which event orders break the access rule?</p>
      <button class="ta-btn ta-btn--secondary" type="button">Check 81 event orders</button>
      <a href="#property">Explore the test</a>
      <p class="export-preview__test-result" role="status"></p>
    </div>
  `);

  const button = element.querySelector('.export-preview__test button');
  const status = element.querySelector('.export-preview__test-result');
  button.addEventListener('click', async () => {
    button.disabled = true;
    status.textContent = 'Checking…';
    let chart;
    try {
      const { checkCases, compile, sequences } = await import('./compare.mjs');
      const response = await fetch(new URL('./export.scxml', import.meta.url));
      if (!response.ok) throw new Error('Could not load the export chart');
      chart = compile(await response.text());
      let violations = 0;
      for await (const { passed } of checkCases(chart, sequences(4), false)) {
        if (!passed) violations++;
      }
      status.textContent = `${violations} orders requested email after access was revoked.`;
    } catch {
      status.textContent = 'The check did not finish. Try again.';
    } finally {
      chart?.close();
      button.disabled = false;
    }
  });
}
