// The gallery (kb: web-ui): every shared control and state on the stand-in client - the first place a control change is
// looked at. Nothing here reaches the game.
import { createStore } from './lib/store.js';
import { fakeClient } from './lib/fake.js';
import { html, mount, Toolbar, Section, Form, Tree, Badge, Button, Empty, Field, NumberInput, TextInput, VectorInput, Select, Checkbox, FlagsInput, ColorInput } from './lib/ui.js';

const client = fakeClient({
  tables: {
    Things: {
      description: 'Every field type the schema knows.',
      fields: [
        { name: 'ID', type: 'id' },
        { name: 'Name', type: 'string', group: 'Text', tooltip: 'A name (string).' },
        { name: 'Model', type: 'path', group: 'Text', tooltip: 'A path.' },
        { name: 'Comment', type: 'text', group: 'Text', tooltip: 'Free text.' },
        { name: 'Count', type: 'int', group: 'Numbers', tooltip: 'A signed integer.' },
        { name: 'Size', type: 'float', group: 'Numbers', tooltip: 'A float.' },
        { name: 'Position', type: 'float', count: 3, vector: true, group: 'Numbers', tooltip: 'Three floats.' },
        { name: 'Kind', type: 'enum', group: 'Choices', tooltip: 'An enum.', values: [{ value: 0, name: 'sphere' }, { value: 1, name: 'capsule' }, { value: 2, name: 'box' }] },
        { name: 'Flags', type: 'flags', group: 'Choices', tooltip: 'Bits.', bits: [{ value: 1, name: 'disabled' }, { value: 2, name: 'mirrored' }, { value: 4, name: 'loud' }] },
        { name: 'On', type: 'bool', group: 'Choices', tooltip: 'A bool.' },
        { name: 'Owner', type: 'reference', target: 'Owners', display: 'Name', group: 'Choices', tooltip: 'A row of Owners.' },
        { name: 'Tint', type: 'color', colorFormat: 'argb', group: 'Colours', tooltip: 'A colour as 0xAARRGGBB.' },
        { name: 'Glow', type: 'color', count: 3, colorFormat: 'float3', group: 'Colours', tooltip: 'A colour as three floats.' }
      ],
      rows: [
        [1, 'Lamp', 'world\\lamp.m2', '', 3, 0.100000001, [0, 0.5, 1.25], 1, 2, 1, 1, 0xFFFFC060, [1, 0.6, 0.2]],
        [2, 'Rope', 'world\\rope.m2', 'hangs', -1, 2.5, [0, 0, 2], 2, 0, 0, 0, 0xFF4080FF, [0.2, 0.4, 1]]
      ]
    },
    Owners: {
      fields: [{ name: 'ID', type: 'id' }, { name: 'Name', type: 'string' }],
      rows: [[1, 'Seyri'], [2, 'the lamp post']]
    }
  }
});

const store = createStore(client, { tables: ['Things', 'Owners'], ui: { selected: 'r1', hover: null, n: 1.5, v: [1, 2, 3], s: 'text', e: 1, c: true, f: 5, col: 0xFF80C040 } });

function App({ store }) {
  const ui = store.state.ui;
  const things = store.rows('Things');
  const items = [
    { key: 'g', label: 'Things', kind: 'group' },
    ...things.map((r) => ({ key: 'r' + r.id, label: r.Name || '#' + r.id, meta: 'kind ' + r.Kind, depth: 1, actions: [{ label: 'x', title: 'Delete', onClick: () => store.remove('Things', r.id) }] })),
    { key: 'a', label: 'an added bone', meta: 'bone 7', depth: 1, kind: 'added' },
    { key: 'b', label: 'a body', meta: 'simulated', depth: 2, kind: 'body' },
    { key: 'c', label: 'a cut-out rule', depth: 2, kind: 'rule cut' },
    { key: 'd', label: 'not placed', meta: 'waits', depth: 1, dim: true, title: 'Greyed: it can\'t be resolved, but it can be selected and deleted' }
  ];
  const sel = things.find((r) => 'r' + r.id === ui.selected);
  return html`
    <${Toolbar} store=${store} page="gallery.html"><span>hover: ${ui.hover || '-'}</span><//>
    <div class="editor">
      <div class="pane">
        <${Section} title="Tree" badges=${html`<${Badge}>${items.length} items<//>`} actions=${html`<${Button} kind="ghost" onClick=${() => store.add('Things', { Name: 'new thing' })}>+ thing<//>`}>
          <${Tree} items=${items} selected=${ui.selected} onSelect=${(k) => store.setUi({ selected: k })} onHover=${(k) => store.setUi({ hover: k })} />
        <//>
        <${Section} title="Empty tree"><${Tree} items=${[]} empty="Pick a model near you." /><//>
        <${Section} title="Badges">
          <div class="row"><${Badge}>info<//><${Badge} kind="ok" title="Tooltip: why">ok<//><${Badge} kind="warn">3 waiting<//><${Badge} kind="bad">retail: not supported<//></div>
        <//>
        <${Section} title="Buttons">
          <div class="row"><${Button}>primary<//><${Button} kind="ghost">ghost<//><${Button} kind="danger">delete<//><${Button} disabled>disabled<//><button class="mini">mini<//></div>
        <//>
        <${Section} title="States">
          <div class="row"><${Button} kind="ghost" onClick=${() => store.fail(new Error('An error shows in the header, with x to dismiss.'))}>show an error<//></div>
          <${Empty}>An empty state says what to do next.<//>
        <//>
      </div>
      <div class="pane">
        <${Section} title=${sel ? 'Form: ' + (sel.Name || '#' + sel.id) : 'Form'} badges=${html`<${Badge}>from the schema<//>`}>
          ${sel ? html`<${Form} store=${store} table="Things" row=${sel} />` : html`<${Empty}>Select a thing in the tree.<//>`}
        <//>
        <${Section} title="Form with unused fields dimmed">
          ${sel ? html`<${Form} store=${store} table="Things" row=${sel} only=${['Kind', 'Size', 'Position', 'Tint']}
            unused=${(n) => n === 'Position' && sel.Kind !== 1 ? 'Only a capsule uses this' : ''} />` : null}
        <//>
        <${Section} title="Controls on their own">
          <div class="form">
            <${Field} label="number" tooltip="Up/down step it; shift x10, alt /10">
              <${NumberInput} value=${ui.n} onInput=${(v) => store.setUi({ n: v })} /><span class="muted">= ${ui.n}</span><//>
            <${Field} label="vector"><${VectorInput} value=${ui.v} labels=${['x', 'y', 'z']} onInput=${(v, i) => { ui.v[i] = v; store.changed(); }} /><//>
            <${Field} label="text"><${TextInput} value=${ui.s} onInput=${(v) => store.setUi({ s: v })} /><//>
            <${Field} label="select (grouped)"><${Select} value=${ui.e} onChange=${(v) => store.setUi({ e: v })}
              options=${[{ value: 1, label: 'bone 1', group: 'the file\'s' }, { value: 2, label: 'bone 2', group: 'the file\'s' }, { value: 'r5', label: 'Lamp', group: 'added' }]} /><//>
            <${Field} label="select (unknown value)"><${Select} value=${42} options=${[{ value: 1, label: 'one' }]} onChange=${() => {}} /><//>
            <${Field} label="checkbox"><${Checkbox} checked=${ui.c} label="drawn" onChange=${(v) => store.setUi({ c: v })} /><//>
            <${Field} label="flags"><${FlagsInput} value=${ui.f} bits=${[{ value: 1, name: 'a' }, { value: 4, name: 'c' }]} onChange=${(v) => store.setUi({ f: v })} /><//>
            <${Field} label="colour"><${ColorInput} value=${ui.col} onInput=${(v) => store.setUi({ col: v })} /><//>
            <${Field} label="dimmed" dim="Not used by this kind" tooltip="The field's own tooltip"><${NumberInput} value=${1} disabled onInput=${() => {}} /><//>
          </div>
        <//>
      </div>
    </div>`;
}

mount(store, App, document.getElementById('app'));
store.start();
