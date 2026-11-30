export function mount(element) {
  element.classList.add('export-preview');
  element.insertAdjacentHTML('afterbegin', `
    <p class="export-preview__title">Jordan gets the customer list</p>
    <p class="export-preview__setup">Jordan asked for a copy before being removed from the project. Here’s what happened next.</p>
    <table class="export-sequence" aria-label="How the customer list reached Jordan">
      <thead><tr><th scope="col">Project access</th><th scope="col">Export job</th><th scope="col">Jordan’s inbox</th></tr></thead>
      <tbody>
        <tr><td></td><td><span>File queued</span></td><td></td></tr>
        <tr><td><span>Jordan removed</span></td><td><span>Still waiting</span></td><td></td></tr>
        <tr><td></td><td><span>File ready</span></td><td class="export-sequence__arrival"><span>File arrives</span></td></tr>
      </tbody>
    </table>
  `);
}
