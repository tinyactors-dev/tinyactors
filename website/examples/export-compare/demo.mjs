import { compare, compile } from './compare.mjs';

const outcomes = {
  requested: 'Asks to send the file',
  canceled: 'Cancels the export',
  pending: 'Waits for an event',
};

export async function mount(element) {
  const response = await fetch(new URL('./export.scxml', import.meta.url));
  if (!response.ok) throw new Error('Could not load the export chart');
  const compiled = compile(await response.text());
  let revocationFirst = true;
  const results = await compare(compiled, revocationFirst);

  const demo = document.createElement('div');
  demo.className = 'export-demo';
  demo.innerHTML = `
    <h3>Try the same events in both versions</h3>
    <div aria-live="polite" aria-atomic="true">
      <p class="export-demo__order"></p>
      <dl class="export-demo__results">
        <div><dt>Current version</dt><dd></dd></div>
        <div><dt>New version</dt><dd></dd></div>
      </dl>
    </div>
    <button class="ta-btn ta-btn--secondary" type="button">Swap event order</button>
    <p class="export-demo__error" role="status"></p>
  `;
  const order = demo.querySelector('.export-demo__order');
  const resultsText = demo.querySelectorAll('dd');
  const button = demo.querySelector('button');
  const error = demo.querySelector('.export-demo__error');
  const show = (results) => {
    order.textContent = revocationFirst
      ? 'Access is revoked. Then the retry finishes.'
      : 'The retry finishes. Then access is revoked.';
    results.forEach((result, index) => {
      resultsText[index].textContent = outcomes[result.outcome];
    });
  };
  show(results);
  button.addEventListener('click', async () => {
    button.disabled = true;
    error.textContent = '';
    try {
      const next = !revocationFirst;
      const results = await compare(compiled, next);
      revocationFirst = next;
      show(results);
    } catch {
      error.textContent = 'The export did not run. Try again.';
    } finally {
      button.disabled = false;
    }
  });
  element.prepend(demo);
}
