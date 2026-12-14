import { text } from './presentation.js';
import { fieldTree } from './schema-fields.js';
import { resolver } from './schema-refs.js';
import { escape as h, human } from './domain.js';

// Each alternative keeps its unsent form, including partially edited values.
export function schemaEditor(schema,documents,actor,submit) {
  const refs = resolver(schema,documents,actor.variables);
  const root = refs(schema);
  const variants = (root.oneOf ?? root.anyOf ?? [root]).map(refs);
  const form = document.createElement('form');
  form.className = 'schema-editor';
  form.noValidate = true;
  form.innerHTML = `
    <div class="editor-context"><verify-icon name="orbit"></verify-icon>${h(human(actor.name || actor.chart))} · Simulation</div>
    <label class="variant" ${variants.length===1?'hidden':''}>Variant
      <select>${variants.map((s,i) => `<option value="${i}">${h(s.title || 'Option '+(i+1))}</option>`).join('')}</select>
    </label>
    <div class="editor-content"></div>
    <div class="editor-footer"><span role="alert"></span><button class="primary" type="submit"><verify-icon name="play"></verify-icon><span></span></button></div>`;
  const select = form.querySelector('select');
  const footer = form.querySelector('.editor-footer');
  const status = footer.querySelector('[role=alert]');
  const button = footer.querySelector('button');
  const drafts = new Map();
  function switchAction() {
    const i = select.selectedIndex;
    const branch = variants[i];
    status.textContent = '';
    button.querySelector('span').textContent = branch.title || 'Run action';
    if (!drafts.has(i)) {
      const panel = document.createElement('div');
      const examples = branch.examples ?? root.examples ?? [];
      const exampleLabel = (ex,j) => {
        const label = branch['x-exampleLabels']?.[j] || text(ex);
        return /^\d+ (fields?|items?)$/.test(label) ? 'Example '+(j+1) : label;
      };
      const hasFields = branch.additionalProperties === true || branch.type !== 'object' ||
        Object.values(branch.properties ?? {}).some(p => !('const' in p));
      panel.innerHTML = `${branch.description ? '<p>'+h(branch.description)+'</p>' : ''}
        <div class="presets" ${hasFields?'':'hidden'}>
        ${examples.map((ex,j) => `<button type="button" data-preset="${j}"><verify-icon name="sparkles"></verify-icon>${h(exampleLabel(ex,j))}</button>`).join('')}
        <button type="button" data-preset="-1"><verify-icon name="rotate-ccw"></verify-icon>Reset</button></div>
        ${hasFields?'':'<p>This action needs no additional input.</p>'}<div class="tree-host"></div>`;
      const draft = {panel};
      function load(value) {
        status.textContent = '';
        draft.tree = fieldTree(branch,value,refs);
        panel.querySelector('.tree-host').replaceChildren(draft.tree.element);
      }
      for (const example of panel.querySelectorAll('[data-preset]')) {
        example.onclick = () => load(examples[Number(example.dataset.preset)]);
      }
      load(undefined);
      drafts.set(i,draft);
    }
    form.querySelector('.editor-content').replaceChildren(drafts.get(i).panel);
  }
  select.onchange = switchAction;
  switchAction();
  form.onsubmit = async event => {
    event.preventDefault();
    if (button.disabled) return;
    const {tree} = drafts.get(select.selectedIndex);
    try {
      const value = tree.read();
      status.textContent = 'Sending…';
      button.disabled = select.disabled = true;
      const result = await submit(value);
      if (result?.issues) tree.errors(result.issues);
      if (!result?.ok) status.textContent = result?.issues ? 'Check the highlighted fields.' : result?.error || 'Action unavailable';
    } catch (e) {
      status.textContent = e.message;
    } finally { button.disabled = select.disabled = false; }
  };
  return form;
}
