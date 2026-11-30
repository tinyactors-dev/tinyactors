export function mount(element) {
  element.classList.add('export-preview');
  element.insertAdjacentHTML('afterbegin', `
    <ol class="export-preview__events" aria-label="Example event sequence">
      <li>Access revoked</li>
      <li>Retry finishes</li>
      <li>File sent</li>
    </ol>
  `);
}
