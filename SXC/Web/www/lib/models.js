// "Models near you" for every model editor (kb: web-ui): a dropdown, nearest first, with a filter by folder as the light
// editor's (character, creature, world, item, rest; kept per page between visits). The selected model stays listed
// whatever the filter says.
//
//   <ModelPicker store page="physics" models=${readout.models} value=${id} onChange=${fn}
//                optionClass=${(m) => ''} optionLabel=${(m) => ''} empty="no model within 30 yd" />
import { html } from './preact.js';
import { Select, Checkbox, fmt } from './ui.js';

export const FOLDERS = ['character', 'creature', 'world', 'item', 'rest'];
export const folderOf = (key) => FOLDERS.slice(0, 4).find((f) => (key || '').startsWith(f + '\\')) || 'rest';

function folders(store, page) {
  const name = 'folders:' + page;
  if (!store.state.ui[name]) {
    store.state.ui[name] = { ...Object.fromEntries(FOLDERS.map((f) => [f, true])), ...JSON.parse(localStorage.getItem(name) || '{}') };
  }
  return store.state.ui[name];
}

export function ModelPicker({ store, page, models, value, onChange, optionClass, optionLabel, empty, inWorld }) {
  const on = folders(store, page);
  const all = models || [];
  const list = all.filter((m) => on[folderOf(m.key)] || m.id === value);
  const options = list.map((m) => ({ value: m.id, title: m.key, className: optionClass ? optionClass(m) : '',
    label: m.name + ' - ' + fmt(m.distance, 1) + ' yd' + (optionLabel ? optionLabel(m) : '') }));
  const set = (f, v) => {
    const next = { ...on, [f]: v };
    localStorage.setItem('folders:' + page, JSON.stringify(next));
    store.setUi({ ['folders:' + page]: next });
  };
  return html`<span class="model-picker">
    <span class="muted">Model</span>
    ${inWorld === false ? html`<span class="muted">not in the world</span>` : html`<${Select} value=${value} options=${options} onChange=${onChange}
      placeholder=${list.length ? 'pick a model near you…' : all.length ? 'none in the chosen folders' : empty || 'no model near you'} />`}
    <span class="filters" title="Which models the list shows, by folder (rest: everything else). Nearest first, measured to each model's bounds.">
      ${FOLDERS.map((f) => html`<${Checkbox} label=${f} checked=${on[f]} onChange=${(v) => set(f, v)} />`)}
    </span>
  </span>`;
}
