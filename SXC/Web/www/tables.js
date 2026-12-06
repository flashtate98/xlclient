// The Data view's page (kb: data-tables, web-tools, web-ui): every cdbc table the client registered - the list on the
// left, the open table's rows as a grid, the selected row as a form on the right. Edits apply to the game at once;
// Save writes the cdbc. Built on the kit.
import { createStore } from './lib/store.js';
import { realClient } from './lib/client.js';
import { fakeClient } from './lib/fake.js';
import { useState } from './lib/preact.js';
import { html, mount, Toolbar, Section, Form, Editor, Badge, Button, Empty, TextInput, fmt, cx } from './lib/ui.js';

const useFake = new URLSearchParams(location.search).has('fake');
const client = useFake ? fakeClient((await import('./tables.fake.js')).fakeTables()) : realClient();
const store = createStore(client, { tables: [], ui: { table: '', row: 0, listFilter: '', rowFilter: '', shown: 200 } });
const ui = store.state.ui;
const PAGE = 200;

if (useFake) { const p = new URLSearchParams(location.search); ui.table = p.get('table') || ''; ui.row = Number(p.get('row') || 0); }
else if (location.hash) ui.table = decodeURIComponent(location.hash.slice(1));

// Opens a table (and the tables its references name, so they show as names).
async function open(name) {
  store.setUi({ table: name, row: 0, rowFilter: ui.table === name ? ui.rowFilter : '', shown: PAGE });
  if (!useFake) history.replaceState(null, '', location.search + '#' + encodeURIComponent(name));
  await store.watch(name);
  const t = store.table(name);
  if (t) for (const f of t.fields) if (f.type === 'reference' && f.target) store.watch(f.target);
}

const cellText = (v) => (Array.isArray(v) ? v.map((x) => fmt(x, 4)).join(' ') : typeof v === 'number' ? fmt(v, 4) : String(v));

function TableList() {
  const list = store.state.tableList || [];
  const q = ui.listFilter.trim().toLowerCase();
  const shown = list.filter((t) => t.name.toLowerCase().includes(q));
  return html`<${Section} title="Tables" badges=${html`<${Badge}>${list.length}<//>`}>
    <${TextInput} value=${ui.listFilter} placeholder="filter tables…" onInput=${(v) => store.setUi({ listFilter: v })} />
    <div class="tree table-list">
      ${shown.map((t) => html`<div key=${t.name} class=${cx('tree-row', t.name === ui.table && 'current')} title=${t.description || ''} onClick=${() => open(t.name)}>
        <span class=${cx('tree-label', t.changes && 'unsaved')}>${t.name}${t.changes ? ' •' : ''}</span>
        <span class="tree-meta">${store.table(t.name) ? store.rows(t.name).length : t.rows}</span>
      </div>`)}
    </div>
    ${list.length ? null : html`<${Empty}>Reading the tables…<//>`}
  <//>`;
}

function Grid() {
  const t = store.table(ui.table);
  if (!ui.table) return html`<${Empty}>Pick a table. Edits apply to the game at once (in memory); Save writes the cdbc.<//>`;
  if (!t) return html`<${Empty}>Reading ${ui.table}…<//>`;
  const fields = t.fields.filter((f) => !f.hidden);
  const q = ui.rowFilter.trim().toLowerCase();
  const rows = q ? t.rows.filter((r) => fields.some((f) => cellText(r[f.name]).toLowerCase().includes(q))) : t.rows;
  const info = (store.state.tableList || []).find((x) => x.name === ui.table);
  const reload = async () => {
    if (t.changes && !confirm('Read ' + ui.table + ' from its file again? Unsaved edits are lost.')) return;
    await client.post('/api/table/reload', { name: ui.table }).catch(store.fail);
  };
  const addRow = async () => { const id = await store.add(ui.table, {}); store.setUi({ row: id }); };
  return html`<${Section} title=${ui.table} className="grid-section"
      badges=${[html`<${Badge}>${t.rows.length} rows<//>`, t.changes ? html`<${Badge} kind="warn" title="Edited since the last save">unsaved<//>` : null]}
      actions=${[html`<${TextInput} value=${ui.rowFilter} placeholder="filter rows…" onInput=${(v) => store.setUi({ rowFilter: v, shown: PAGE })} />`,
        html`<${Button} kind="ghost" onClick=${reload} title="Read the file again; unsaved edits are lost">Reload<//>`,
        html`<${Button} onClick=${addRow} title="A new row with the next free id and every field's default">+ row<//>`]}>
    ${t.description ? html`<p class="hint">${t.description}${info && info.status ? ' · ' + info.status : ''}</p>` : null}
    <div class="grid-box">
      <table class="rows">
        <thead><tr>${fields.map((f) => html`<th title=${(f.tooltip || '') + (f.target ? '\n→ ' + f.target : '')}>${f.label || f.name}</th>`)}<th></th></tr></thead>
        <tbody>
          ${rows.slice(0, ui.shown).map((r) => html`<tr key=${r.id} class=${r.id === ui.row ? 'current' : ''}>
            ${fields.map((f) => html`<td class=${f.type === 'id' ? 'id-cell' : ''} onClick=${f.type === 'id' ? () => store.setUi({ row: r.id }) : undefined}
                title=${f.type === 'id' ? 'Open the row as a form' : ''}>
              <${Editor} store=${store} table=${ui.table} row=${r} field=${f} /></td>`)}
            <td><button class="mini ghost" title="Delete the row" onClick=${() => store.remove(ui.table, r.id)}>x</button></td>
          </tr>`)}
        </tbody>
      </table>
    </div>
    ${rows.length > ui.shown ? html`<div class="row"><span class="muted">${ui.shown} of ${rows.length} shown</span>
      <${Button} kind="ghost" onClick=${() => store.setUi({ shown: ui.shown + PAGE })}>show ${Math.min(PAGE, rows.length - ui.shown)} more<//></div>` : null}
    ${q && !rows.length ? html`<${Empty}>No row matches "${ui.rowFilter}".<//>` : null}
  <//>`;
}

function RowForm() {
  const r = ui.table && ui.row ? store.row(ui.table, ui.row) : null;
  if (!r) return html`<${Empty}>Click a row's id to open it here as a form.<//>`;
  const t = store.table(ui.table);
  const duplicate = async () => {
    const values = {};
    for (const f of t.fields) if (f.type !== 'id' && !f.readOnly) values[f.name] = Array.isArray(r[f.name]) ? r[f.name].slice() : r[f.name];
    store.setUi({ row: await store.add(ui.table, values) });
  };
  return html`<${Section} title=${ui.table + ' #' + r.id}
      actions=${[html`<${Button} kind="ghost" onClick=${duplicate} title="A copy with the next free id">Duplicate<//>`,
        html`<${Button} kind="danger" onClick=${() => { store.remove(ui.table, r.id); store.setUi({ row: 0 }); }}>Delete<//>`]}>
    <${Form} store=${store} table=${ui.table} row=${r} />
  <//>`;
}

function App() {
  const player = store.state.readouts.player;
  return html`
    <${Toolbar} store=${store} page="index.html"><span>${player && player.inWorld
      ? player.zone + (player.subzone ? ' · ' + player.subzone : '') + (player.position ? ' · ' + player.position.map((v) => v.toFixed(1)).join(' ') + ' (map ' + player.map + ')' : '') : ''}</span><//>
    <div class=${cx('editor', 'three', 'tables', !ui.row && 'no-form')}>
      <div class="pane"><${TableList} /></div>
      <div class="pane"><${Grid} /></div>
      <div class="pane"><${RowForm} /></div>
    </div>`;
}

store.poll('player', 'player', '', 1000);
mount(store, App, document.getElementById('app'));
await store.start();
await store.loadTableList();
if (ui.table) { const row = ui.row; await open(ui.table); if (row) store.setUi({ row }); }
