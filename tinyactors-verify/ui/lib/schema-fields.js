// A tree of typed controls. Keep edits in the controls until read(), when
// array indices and user-defined keys have their final JSON Pointer paths.
import { text } from './presentation.js';

function element(tag, name, content) {
  const el = document.createElement(tag);
  if (name) el.className = name;
  if (content != null) el.textContent = content;
  return el;
}

function button(name, caption, click) {
  const el = element('button', name, caption);
  el.type = 'button';
  el.onclick = click;
  return el;
}

let nextID = 0;
const title = key => key.replace(/([a-z0-9])([A-Z])/g, '$1 $2').replace(/[._-]+/g, ' ').replace(/^./, c => c.toUpperCase());
const child = (path, key) => path + '/' + String(key).replaceAll('~', '~0').replaceAll('/', '~1');
const typeOf = v => v === null ? 'null' : Array.isArray(v) ? 'array' : typeof v;
const types = { string:'Text', number:'Number', integer:'Integer', boolean:'Boolean', object:'Object', array:'List', null:'Null' };

function matches(schema, value) {
  if ('const' in schema) return schema.const === value;
  if (schema.type && schema.type !== typeOf(value) && !(schema.type === 'integer' && Number.isInteger(value))) return false;
  return Object.entries(schema.properties ?? {}).every(([k,s]) => !Object.hasOwn(s, 'const') || value?.[k] === s.const);
}

export function fieldTree(schema, value, refs = s => s) {
  const elementRoot = element('div', 'sf-tree');
  const locations = new Map();
  const resolve = s => s && typeof s === 'object' ? refs(s) : {};
  let invalid;
  let count = 0;
  function field(input, initial, caption, required, depth) {
    if (++count > 2000) throw new Error('Too many fields to render. Try a smaller example.');
    const s = resolve(input);
    const label = caption && (s.title || caption);
    const value = initial === undefined ? s.default : initial;
    const box = element('div', 'sf-field');
    if ('const' in s) {
      box.hidden = true;
      return { box, read: () => s.const };
    }
    const heading = element('label', 'sf-label', label);
    if (label && required) heading.append(element('span', 'sf-required', ' *'));
    const help = element('div', 'sf-help', s.description);
    const body = element('div', 'sf-body');
    const error = element('div', 'sf-error');
    error.hidden = true;
    error.role = 'alert';
    if (label) box.append(heading);
    if (label && s.description) box.append(help);
    box.append(body, error);
    let control;
    function mark(message) {
      if (!error.hidden) return;
      box.classList.add('sf-invalid');
      error.hidden = false;
      error.textContent = message.startsWith('must match pattern') ?
        (s.description || 'Use the format shown in the example.') : message;
      control?.setAttribute('aria-invalid','true');
      invalid ??= control ?? box;
    }
    function bind(el) {
      control = el;
      el.id = 'sf-' + ++nextID;
      error.id = el.id + '-error';
      help.id = el.id + '-help';
      heading.htmlFor = el.id;
      if (!label) el.setAttribute('aria-label', s.title || 'Value');
      el.setAttribute('aria-describedby', (box.contains(help) ? help.id + ' ' : '') + error.id);
      body.append(el);
      return el;
    }

    const type = s.type ?? (s.properties || s.additionalProperties ? 'object' : s.items ? 'array' : undefined);
    const alternatives = s.oneOf ?? s.anyOf;
    box.dataset.type = alternatives ? 'choice' : typeof type === 'string' ? type : 'any';
    let read;
    function build() {
      if (depth > 32) {
        body.append(element('p', 'sf-help', 'Nesting limit reached'));
        return () => mark('Reduce the nesting depth.');
      }
      if (s.enum || type === 'boolean') {
        const values = s.enum ?? [true,false];
        const select = bind(element('select'));
        select.required = required;
        if (!required || value === undefined) select.add(new Option(required ? 'Choose…' : 'Not set', ''));
        values.forEach((item,i) => select.add(new Option(s['x-labels']?.[i] ?? text(item), String(i))));
        const index = values.findIndex(item => JSON.stringify(item) === JSON.stringify(value));
        if (index >= 0) select.value = String(index);
        return () => select.value === '' ? undefined : values[select.value];
      }
      if (alternatives || Array.isArray(type) || !type) {
        const branches = alternatives ? alternatives.map(resolve) :
          (type ?? ['string','number','boolean','object','array','null']).map(type => ({ ...s, type }));
        const select = bind(element('select','sf-type'));
        if (!required) select.add(new Option('Not set',''));
        branches.forEach((b,i) => {
          const name = (alternatives && b.title) || ('const' in b ? text(b.const) : types[b.type]) || 'Option ' + (i+1);
          select.add(new Option(name, String(i)));
        });
        const index = value === undefined ? -1 : branches.findIndex(b => matches(b,value));
        if (index >= 0) select.value = String(index);
        const sub = element('div','sf-branch');
        body.append(sub);
        const drafts = new Map();
        let chosen;
        function change() {
          const key = select.value;
          if (key !== '' && !drafts.has(key)) {
            const branch = branches[key];
            const preset = Number(key) === index ? value : branch.default ?? branch.examples?.[0];
            drafts.set(key,field(branch,preset,'',true,depth+1));
          }
          chosen = drafts.get(key);
          sub.replaceChildren(...(chosen ? [chosen.box] : []));
        }
        select.onchange = change;
        change();
        return path => chosen?.read(path);
      }
      if (type === 'null') {
        body.append(element('span','sf-help','Null'));
        return () => null;
      }
      if (type === 'object' || type === 'array') {
        const array = type === 'array';
        const props = s.properties ?? {};
        const declared = [];
        const rows = [];
        if (!array) for (const [key,property] of Object.entries(props)) {
          const item = field(property, value && Object.hasOwn(value,key) ? value[key] : undefined,
            title(key), s.required?.includes(key) ?? false, depth+1);
          declared.push([key,item]);
          body.append(item.box);
        }
        const list = element('div', 'sf-list');
        const add = button('sf-add',array ? 'Add item' : 'Add property', () => append());
        const limit = array ? s.maxItems : s.maxProperties;
        function update() {
          add.disabled = limit != null && rows.length + declared.length >= limit;
          rows.forEach(({remove},i) => {
            remove.setAttribute('aria-label','Remove ' + (array ? 'item ' : 'property ') + (i+1));
            remove.disabled = array && rows.length <= (s.minItems ?? 0);
          });
        }
        function append(initial, key = '') {
          const row = element('div','sf-row');
          const name = element('input','sf-key');
          if (!array) {
            name.placeholder = 'Property name';
            name.setAttribute('aria-label',name.placeholder);
            name.value = key;
            row.append(name);
          }
          const item = field(array ? s.items : s.additionalProperties,initial,'',true,depth+1);
          const remove = button('sf-remove','Remove', () => {
            rows.splice(rows.indexOf(entry),1);
            row.remove();
            update();
          });
          const entry = {item,name,remove};
          rows.push(entry);
          row.append(item.box,remove);
          list.append(row);
          update();
        }
        body.append(list);
        if (array || s.additionalProperties || (!s.properties && s.additionalProperties !== false)) body.append(add);
        if (array) {
          if (Array.isArray(value)) value.forEach(v => append(v));
          while (depth < 5 && rows.length < Math.min(s.minItems ?? 0,10)) append();
        } else {
          for (const [k,v] of Object.entries(value ?? {})) if (!Object.hasOwn(props,k)) append(v,k);
        }
        update();
        return path => {
          if (array) return rows.map(({item},i) => item.read(child(path,i)));
          const data = declared.map(([k,item]) => [k,item.read(child(path,k))]);
          const keys = new Set(Object.keys(props));
          for (const {name,item} of rows) {
            const k = name.value;
            if (!k.trim()) mark('Give each property a name.');
            else if (keys.has(k)) mark('Each property needs a distinct name.');
            keys.add(k);
            data.push([k,item.read(child(path,k))]);
          }
          return Object.fromEntries(data.filter(([,v]) => v !== undefined));
        };
      }

      const multiline = s['x-widget'] === 'textarea' || s.format === 'textarea';
      const numeric = type === 'number' || type === 'integer';
      const el = bind(element(multiline ? 'textarea' : 'input'));
      if (multiline) el.rows = 5;
      else el.type = numeric ? 'number' : 'text';
      el.required = required;
      if (numeric) {
        el.step = String(s.multipleOf ?? (type === 'integer' ? 1 : 'any'));
        if (s.minimum != null) el.min = s.minimum;
        if (s.maximum != null) el.max = s.maximum;
      } else {
        if (s.minLength != null) el.minLength = s.minLength;
        if (s.maxLength != null) {
          el.maxLength = s.maxLength;
          const count = element('small','sf-limit');
          const update = () => { count.textContent = el.value.length+' / '+s.maxLength; };
          el.addEventListener('input',update);
          heading.append(count);
          queueMicrotask(update);
        }
      }
      if (!multiline && s.examples?.length > 1) {
        const suggestions = element('datalist');
        suggestions.id = el.id + '-choices';
        for (const item of s.examples) {
          if (['number','string'].includes(typeof item)) suggestions.append(new Option('', String(item)));
        }
        el.setAttribute('list', suggestions.id);
        body.append(suggestions);
      }
      const example = s.examples?.[0];
      el.placeholder = s['x-placeholder'] ?? (example != null ? text(example) : '');
      el.value = value == null || typeof value === 'object' ? '' : value;
      return () => el.value === '' ? undefined : numeric ? el.valueAsNumber : el.value;
    }

    // Optional compound fields start folded. Opening one creates only the
    // next level, so a recursive reference never expands indefinitely.
    if (!required && (type === 'array' || type === 'object' || type === 'null') && !alternatives && !s.enum) {
      const toggle = button('sf-add','', () => show(!read));
      box.insertBefore(toggle,body);
      function show(enabled) {
        toggle.textContent = (enabled ? 'Remove ' : 'Add ') + label;
        body.replaceChildren();
        read = enabled ? build() : null;
      }
      show(value !== undefined);
    } else read = build();

    return { box, read(path) {
      locations.set(path,mark);
      const result = read?.(path);
      if (control && !control.validity.valid) mark(control.validationMessage);
      else if (required && result === undefined) mark('Choose a value.');
      return result;
    }};
  }

  const root = field(schema,value,'',true,0);
  elementRoot.append(root.box);
  function clear() {
    invalid = null;
    locations.clear();
    for (const el of elementRoot.querySelectorAll('.sf-invalid')) el.classList.remove('sf-invalid');
    for (const el of elementRoot.querySelectorAll('.sf-error')) el.hidden = true;
    for (const el of elementRoot.querySelectorAll('[aria-invalid]')) el.removeAttribute('aria-invalid');
  }
  function errors(issues) {
    clear();
    if (!issues.length) return;
    root.read('');
    for (const {instancePath = '',message,params} of issues) {
      const key = params?.missingProperty ?? params?.additionalProperty;
      const path = key == null ? instancePath : child(instancePath,key);
      (locations.get(path) ?? locations.get(instancePath) ?? locations.get(''))?.(message);
    }
    invalid?.focus();
  }
  function read() {
    clear();
    const value = root.read('');
    if (invalid) {
      invalid.focus();
      throw new Error('Check the highlighted fields.');
    }
    return value;
  }
  return {element:elementRoot,read,errors};
}
