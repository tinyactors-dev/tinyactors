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
  `);
}
