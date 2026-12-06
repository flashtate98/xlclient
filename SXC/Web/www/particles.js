// The particle editor's page (kb: particle-editor, web-ui): a model near you as the scope, its emitters and the roles
// on the left, the selected emitter's lines (base, flat, min, max, curves - its own and its role's) and what applies now
// in the middle, the curves on the right (the shared curve editor, lib/curves.js). Built on the kit: one store, drawn
// again on every change.
import { createStore } from './lib/store.js';
import { realClient } from './lib/client.js';
import { fakeClient } from './lib/fake.js';
import { useState } from './lib/preact.js';
import { ModelPicker } from './lib/models.js';
import { CurveList, CurveEditor, loadCurveInputs, factorNow, newCurve, deleteCurve, curveName } from './lib/curves.js';
import { html, mount, Toolbar, Section, Badge, Button, Empty, Select, Checkbox, NumberInput, TextInput, fmt, cx } from './lib/ui.js';

const TABLES = ['ParticleOverrides', 'ParticleRoles', 'ParticleEmitterRoles', 'Curves', 'CurveKeys'];
const KIND = { base: 0, flat: 1, min: 2, max: 3, curve: 4 };
const KIND_LABEL = { 0: '= base', 1: '× flat', 2: '≥ min', 3: '≤ max', 4: '× curve' };
const useFake = new URLSearchParams(location.search).has('fake');
const client = useFake ? fakeClient((await import('./particles.fake.js')).fakeParticles()) : realClient();
const store = createStore(client, {
  tables: TABLES,
  ui: {
    model: '', emitter: -1, curve: 0, openRole: 0,
    adding: { emitter: { field: 7, kind: '0' }, role: { field: 7, kind: '0' } },
    marker: true
  }
});
const ui = store.state.ui;
if (useFake) { const p = new URLSearchParams(location.search); ui.model = p.get('model') || ''; ui.emitter = Number(p.get('emitter') || -1); }
let schema = { fields: [] };

// --- what belongs to what ----------------------------------------------------------------------------------------------

function modelKey(path) { let k = (path || '').toLowerCase().replace(/\//g, '\\'); if (k.endsWith('.mdx')) k = k.slice(0, -4) + '.m2'; return k; }
const fieldInfo = (id) => schema.fields.find((f) => f.id === id);
const enabled = (r) => !(r.Flags & 1);
function emitters() { const e = store.state.readouts.emitters; return e && !e.error && e.id === ui.model ? e : null; }
const key = () => { const e = emitters(); if (e) return e.key; const m = (store.state.readouts.models || { models: [] }).models.find((x) => x.id === ui.model); return m ? m.key : ''; };
const emitter = () => { const e = emitters(); return e ? e.emitters[ui.emitter] || null : null; };
// The selected emitter's readout (else the model's first): where the curves read their inputs.
function curveNow() {
  const e = emitters();
  const x = e ? e.emitters[ui.emitter] || e.emitters.find((v) => v) : null;
  return x ? { inputs: x.inputs, place: x.place, where: placeText(x) } : null;
}
function placeText(e) {
  if (!e || !e.place) return '';
  const p = e.place;
  const liquid = p.underwaterMap ? 'underwater map' : p.liquid ? ['fresh water', 'salt water', 'magma', 'slime'][p.category] || 'liquid' : 'no liquid';
  return (p.interior ? 'interior' : 'exterior') + ', ' + liquid + (p.object ? '' : ' (no world object: asked at its spot)');
}

const lines = () => store.rows('ParticleOverrides');
const ownLines = (k, em) => lines().filter((r) => !r.Role && r.Emitter === em && modelKey(r.Model) === k);
const roleLines = (role) => (role ? lines().filter((r) => r.Role === role) : []);
const assignment = (k, em) => store.rows('ParticleEmitterRoles').find((r) => r.Emitter === em && modelKey(r.Model) === k);
const roleOf = (k, em) => { const a = assignment(k, em); return a ? a.Role : 0; };
const roleName = (id) => { const r = store.row('ParticleRoles', id); return r ? r.Name || '#' + id : ''; };
// A model with an emitter on a role (the list shows it blue; its own lines, more specific, win as yellow).
const usesRole = (k) => store.rows('ParticleEmitterRoles').some((r) => r.Role && modelKey(r.Model) === k);
const roleUsers = (id) => store.rows('ParticleEmitterRoles').filter((r) => r.Role === id).length;
const curveUses = (id) => lines().filter((r) => r.Kind === KIND.curve && r.Curve === id).length;

// --- edits -----------------------------------------------------------------------------------------------------------------

function startValue(field, kind) {
  const e = emitter();
  const own = e ? e.own[field] : 1;
  if (kind === KIND.flat) return [1];
  if (kind === KIND.min) return [0];
  if (kind === KIND.max) return [own * 2 || 1];
  if (field === 1) return [1];                       // Off: off
  if (field === 3) return [0, 0, -Math.abs(own)];    // gravity vector: straight down at the model's strength
  if (field === 12 || field === 13) return [1, 0];   // air wind / current: as it blows or flows, the emitter's own drag
  if (field === 4) return [1];
  if (e && e.ownAll && e.ownAll[field]) return e.ownAll[field].slice();
  return [own];
}

// A new line - `target` { role } or { key, emitter } - from the add controls' pick; a single value that exists in that
// place already is switched on instead.
async function addLine(target, pick) {
  const isCurve = pick.kind.startsWith('c:');
  const kind = isCurve ? KIND.curve : parseInt(pick.kind, 10);
  const place = target.role ? roleLines(target.role) : ownLines(target.key, target.emitter);
  if (!isCurve) {
    const existing = place.find((r) => r.Field === pick.field && r.Kind === kind);
    if (existing) { if (!enabled(existing)) store.set('ParticleOverrides', existing.id, 'Flags', existing.Flags & ~1); return; }
  }
  const values = { Field: pick.field, Kind: kind, Value: startValue(pick.field, kind) };
  if (isCurve) values.Curve = parseInt(pick.kind.slice(2), 10);
  if (target.role) values.Role = target.role; else { values.Model = target.key; values.Emitter = target.emitter; }
  await store.add('ParticleOverrides', values);
}

async function setRole(k, em, role) {
  const a = assignment(k, em);
  if (a && role) store.set('ParticleEmitterRoles', a.id, 'Role', role);
  else if (a) await store.remove('ParticleEmitterRoles', a.id);
  else if (role) await store.add('ParticleEmitterRoles', { Model: k, Emitter: em, Role: role });
}

const copyLine = (r, values) => ({ Field: r.Field, Kind: r.Kind, Curve: r.Curve, Value: r.Value.slice(), Flags: r.Flags, ...values });

// The role's lines into the emitter's own (its own single values stay), the role dropped. One action (one undo).
async function detach() {
  const k = key(), role = roleOf(k, ui.emitter), a = assignment(k, ui.emitter);
  if (!role) return;
  const own = ownLines(k, ui.emitter);
  const copies = roleLines(role).filter((r) => r.Kind === KIND.curve || !own.some((o) => o.Field === r.Field && o.Kind === r.Kind))
    .map((r, i) => ({ table: 'ParticleOverrides', ref: 'l' + i, values: copyLine(r, { Model: k, Emitter: ui.emitter }) }));
  await store.addMany(copies, a ? [['remove', 'ParticleEmitterRoles', a.id]] : []);
}

// A new role from the role's lines and the emitter's own (own single values replace the role's); the emitter takes it.
// One action (one undo).
async function makeRole() {
  const k = key(), old = roleOf(k, ui.emitter), own = ownLines(k, ui.emitter), a = assignment(k, ui.emitter);
  const inherited = roleLines(old).filter((r) => r.Kind === KIND.curve || !own.some((o) => o.Field === r.Field && o.Kind === r.Kind));
  const rows = [{ table: 'ParticleRoles', ref: 'role', values: { Name: 'role ' + (store.rows('ParticleRoles').length + 1) } },
    ...[...inherited, ...own].map((r, i) => ({ table: 'ParticleOverrides', ref: 'l' + i, values: copyLine(r, { Role: { ref: 'role' } }) })),
    ...(a ? [] : [{ table: 'ParticleEmitterRoles', ref: 'take', values: { Model: k, Emitter: ui.emitter, Role: { ref: 'role' } } }])];
  const ids = await store.addMany(rows, [...own.map((r) => ['remove', 'ParticleOverrides', r.id]), ...(a ? [['setref', 'ParticleEmitterRoles', a.id, 'Role', 0, 'role']] : [])]);
  store.setUi({ openRole: ids.role });
}

async function deleteRole(id) {
  if (roleUsers(id)) return;
  const rl = roleLines(id);
  if (rl.length && !confirm('Delete the role "' + roleName(id) + '" and its ' + rl.length + ' line(s)?')) return;
  await store.batch([...rl.map((r) => ['remove', 'ParticleOverrides', r.id]), ['remove', 'ParticleRoles', id]]);
  if (ui.openRole === id) store.setUi({ openRole: 0 });
}

let pickedAt = 0;
function select(model, em) {
  pickedAt = Date.now();
  store.setUi({ model, emitter: em });
  syncMarker();
}
let lastMarker = null;
function syncMarker() {
  const want = ui.model && ui.marker ? ui.model + ':' + ui.emitter : '';
  if (want !== lastMarker) { lastMarker = want; store.command('particles.select', want); }
}

// --- pieces -----------------------------------------------------------------------------------------------------------------

// A line: switch, property, its value (or its curve, with "edit" opening it), what it does now, remove.
function Line({ r, fromRole, overridden }) {
  const info = fieldInfo(r.Field) || { name: 'field ' + r.Field, values: 1 };
  let now = '';
  if (!enabled(r)) now = 'switched off';
  else if (overridden) now = 'replaced by the emitter\'s';
  else if (r.Kind === KIND.curve) { const f = factorNow(store, r.Curve, curveNow()); now = f ? '×' + fmt(f.factor, 2) + ' (' + f.text + ')' : ''; }
  const count = r.Kind === KIND.base ? Math.max(1, info.values) : 1;
  return html`<div class=${cx('line', fromRole ? 'from-role' : 'own', (!enabled(r) || overridden) && 'dim')}>
    <${Checkbox} checked=${enabled(r)} title="Applied; off: kept but not applied (work in progress)"
      onChange=${(on) => store.set('ParticleOverrides', r.id, 'Flags', on ? r.Flags & ~1 : r.Flags | 1)} />
    <span class="line-field" title=${info.tooltip}>${info.name}</span>
    <span class="line-value">
      <span class="sym">${KIND_LABEL[r.Kind]}</span>
      ${r.Kind === KIND.curve
        ? html`<${Select} value=${r.Curve} options=${store.rows('Curves').map((c) => ({ value: c.id, label: c.Name || '#' + c.id }))}
            onChange=${(v) => store.set('ParticleOverrides', r.id, 'Curve', Number(v))} />
          <button class="mini ghost" title="Open this curve in the curve editor" onClick=${() => store.setUi({ curve: r.Curve })}>edit</button>`
        : Array.from({ length: count }, (_, e) => html`<${NumberInput} value=${r.Value[e]} size=${count > 1 ? 's' : ''}
            onInput=${(v) => store.set('ParticleOverrides', r.id, 'Value', v, e)} />`)}
    </span>
    <span class="line-now">${now}</span>
    <button class="mini ghost" title=${fromRole ? 'Remove from the role (every emitter with it)' : 'Remove (the model\'s own again)'}
      onClick=${() => store.remove('ParticleOverrides', r.id)}>x</button>
  </div>`;
}

// Property + kind dropdowns and the buttons; `pick` keeps the choice.
function AddControls({ pick, children }) {
  const kinds = [...[0, 1, 2, 3].map((k) => ({ value: String(k), label: KIND_LABEL[k], group: 'a value' })),
    ...store.rows('Curves').map((c) => ({ value: 'c:' + c.id, label: '× ' + (c.Name || '#' + c.id), group: 'a curve' }))];
  if (!kinds.some((k) => k.value === pick.kind)) pick.kind = '0';
  return html`<div class="row">
    <${Select} value=${pick.field} options=${schema.fields.map((f) => ({ value: f.id, label: f.name, title: f.tooltip }))} onChange=${(v) => { pick.field = Number(v); store.changed(); }} />
    <${Select} value=${pick.kind} options=${kinds} onChange=${(v) => { pick.kind = String(v); store.changed(); }} />
    ${children}
  </div>`;
}

// --- the left: emitters and roles ----------------------------------------------------------------------------------------------

function Emitters() {
  const e = emitters();
  const k = key();
  if (!ui.model) return html`<${Section} title="Emitters"><${Empty}>Pick a model near you in the bar above.<//><//>`;
  const r = store.state.readouts.emitters;
  if (!e) return html`<${Section} title="Emitters"><${Empty}>${r && r.error ? r.error : 'Reading the emitters…'}<//><//>`;
  const roles = [{ value: 0, label: '(no role)' }, ...store.rows('ParticleRoles').map((x) => ({ value: x.id, label: x.Name || '#' + x.id }))];
  return html`<${Section} title="Emitters" badges=${html`<${Badge}>${e.emitters.filter((x) => x).length}<//>`}>
    <div class="emitters">
      ${e.emitters.map((x) => x && html`<div key=${x.index} class=${cx('emitter-row', x.index === ui.emitter && 'current')} onClick=${() => select(ui.model, x.index)}
          title=${'bone ' + x.bone + ', ' + x.live + ' particles live'}>
        <span class="muted">${x.index}</span>
        <span class="emitter-texture">${x.texture || '(by id)'}</span>
        <span onClick=${(ev) => ev.stopPropagation()}><${Select} value=${roleOf(k, x.index)} options=${roles} onChange=${(v) => setRole(k, x.index, Number(v))} /></span>
        <span class="own-count" title="The emitter's own lines">${ownLines(k, x.index).length || ''}</span>
        <span class="muted" title="How the wind moves it">${x.wind}</span>
      </div>`)}
    </div>
    <p class="hint">The selected emitter is circled in game. Roles: shared lines for many emitters.</p>
  <//>`;
}

function Roles() {
  const all = store.rows('ParticleRoles');
  return html`<${Section} title="Roles" actions=${html`<${Button} kind="ghost" onClick=${async () => store.setUi({ openRole: await store.add('ParticleRoles', { Name: 'role ' + (all.length + 1) }) })}>+ new role<//>`}>
    ${all.length ? null : html`<${Empty}>None yet: "Make a role from these lines" on an emitter, or a new one here.<//>`}
    ${all.map((r) => {
      const users = roleUsers(r.id), rl = roleLines(r.id), open = ui.openRole === r.id;
      return html`<div key=${r.id} class="role">
        <div class="row">
          <button class="mini ghost" onClick=${() => store.setUi({ openRole: open ? 0 : r.id })}>${open ? '▾' : '▸'}</button>
          <${TextInput} value=${r.Name} onInput=${(v) => store.set('ParticleRoles', r.id, 'Name', v)} />
          <span class="muted">${users} emitter${users === 1 ? '' : 's'} · ${rl.length} line${rl.length === 1 ? '' : 's'}</span>
          <span class="spacer"></span>
          <button class="mini ghost" disabled=${users > 0} title=${users ? 'Used by ' + users + ' emitter(s): take it off them first' : 'Delete the role and its lines'} onClick=${() => deleteRole(r.id)}>x</button>
        </div>
        ${open ? html`<div class="role-lines">
          ${rl.map((l) => html`<${Line} key=${l.id} r=${l} fromRole />`)}
          ${rl.length ? null : html`<p class="hint">No lines yet.</p>`}
          <${AddControls} pick=${ui.adding.role}><${Button} onClick=${() => addLine({ role: r.id }, ui.adding.role)}>+ to the role<//><//>
        </div>` : null}
      </div>`;
    })}
  <//>`;
}

// --- the middle: the emitter's lines and the result --------------------------------------------------------------------------

function EmitterLines() {
  const e = emitter();
  if (!e) return html`<${Section} title="Emitter"><${Empty}>${ui.model ? 'Pick an emitter.' : 'Pick a model near you, then an emitter.'}<//><//>`;
  const k = key(), role = roleOf(k, ui.emitter), own = ownLines(k, ui.emitter);
  const ownSingle = (r) => own.some((o) => enabled(o) && o.Field === r.Field && o.Kind === r.Kind);
  return html`<${Section} title=${'Emitter ' + ui.emitter + ': ' + (e.texture || '(by id)')}
      badges=${role ? html`<${Badge} kind="info" title=${roleUsers(role) + ' emitter(s) share it'}>role: ${roleName(role)}<//>` : null}
      actions=${role ? html`<${Button} kind="ghost" title="Copy the role's lines into this emitter's own and drop the role" onClick=${detach}>Detach<//>` : null}>
    ${role ? html`<div class="form-group">from the role ${roleName(role)}</div>
      ${roleLines(role).map((r) => html`<${Line} key=${r.id} r=${r} fromRole overridden=${r.Kind !== KIND.curve && ownSingle(r)} />`)}
      ${roleLines(role).length ? null : html`<p class="hint">The role has no lines yet: "+ to the role" below.</p>`}` : null}
    <div class="form-group">its own</div>
    ${own.map((r) => html`<${Line} key=${r.id} r=${r} />`)}
    ${own.length ? null : html`<p class="hint">None.</p>`}
    <${AddControls} pick=${ui.adding.emitter}>
      <${Button} onClick=${() => addLine({ key: k, emitter: ui.emitter }, ui.adding.emitter)}>+ to this emitter<//>
      <${Button} disabled=${!role} onClick=${() => addLine({ role }, ui.adding.emitter)}>+ to the role<//>
      <${Button} kind="ghost" disabled=${!own.length && !role} onClick=${makeRole}>Make a role from these lines<//>
    <//>
    <p class="hint">Base, flat, min and max exist once per property in each place. Off: = 1 is off, × a step curve gives "only at night", a smooth one fades.</p>
  <//>`;
}

// A result cell: typing sets the emitter's own value (a new line on the first keystroke), empty deletes it.
const creating = new Map();
function Cell({ f, kind, got, ownRow, placeholder }) {
  const [draft, setDraft] = useState(null);
  const k = key(), em = ui.emitter;
  const cellKey = k + '/' + em + '/' + f.id + '/' + kind;
  const write = (text) => {
    if (text.trim() === '') { if (ownRow) store.remove('ParticleOverrides', ownRow.id); return; }
    const v = Number(text.replace(',', '.'));
    if (!isFinite(v)) return;
    if (ownRow) { store.set('ParticleOverrides', ownRow.id, 'Value', v, 0); return; }
    // One new row however fast the typing: later keystrokes wait for it and the last one is set on it.
    if (creating.has(cellKey)) { creating.get(cellKey).latest = v; return; }
    creating.set(cellKey, { latest: v });
    store.add('ParticleOverrides', { Model: k, Emitter: em, Field: f.id, Kind: kind, Value: [v] }).then((id) => {
      const c = creating.get(cellKey);
      creating.delete(cellKey);
      if (c && c.latest !== v) store.set('ParticleOverrides', id, 'Value', c.latest, 0);
    }).catch((e) => { creating.delete(cellKey); store.fail(e); });
  };
  return html`<span class="cell">
    <input type="text" inputmode="decimal" class=${cx('num', 's', got && (got.src === 'emitter' ? 'src-own' : 'src-role'))} placeholder=${placeholder}
      value=${draft !== null ? draft : got ? fmt(got.v, 4) : ''}
      onFocus=${(e) => setDraft(e.currentTarget.value)} onBlur=${() => setDraft(null)}
      onInput=${(e) => { setDraft(e.currentTarget.value); write(e.currentTarget.value); }} />
    ${ownRow ? html`<button class="mini ghost" title="Delete the emitter's own (the role's or the model's applies again)" onClick=${() => store.remove('ParticleOverrides', ownRow.id)}>↺</button>` : null}
  </span>`;
}

function Result() {
  const e = emitter();
  if (!e) return null;
  const k = key(), role = roleOf(k, ui.emitter);
  const ownAll = ownLines(k, ui.emitter);
  const own = ownAll.filter(enabled), fromRole = roleLines(role).filter(enabled);
  const now = curveNow();
  return html`<${Section} title="Result now" className="result-box">
    <div class="result">
      ${['property', 'base (=)', 'flat ×', 'curves ×', 'min (≥)', 'max (≤)', 'computed', 'in game'].map((h) => html`<span class="h">${h}</span>`)}
      ${schema.fields.map((f) => {
        const pick = (kind) => {
          const o = own.filter((r) => r.Field === f.id && r.Kind === kind).pop();
          if (o) return { v: o.Value[0], all: o.Value, src: 'emitter' };
          const r = fromRole.filter((x) => x.Field === f.id && x.Kind === kind).pop();
          return r ? { v: r.Value[0], all: r.Value, src: 'role' } : null;
        };
        const count = f.values > 1 ? f.values : 1;
        const joined = (list) => list.slice(0, count).map((v) => fmt(v, 2)).join(' / ');
        const ownRow = (kind) => ownAll.find((r) => r.Field === f.id && r.Kind === kind);
        const curves = fromRole.concat(own).filter((r) => r.Field === f.id && r.Kind === KIND.curve);
        const base = pick(KIND.base), flat = pick(KIND.flat), min = pick(KIND.min), max = pick(KIND.max);
        const touched = curves.length || base || flat || min || max;
        let factor = 1;
        const parts = curves.map((r) => { const n = factorNow(store, r.Curve, now); const v = n ? n.factor : 1; factor *= v; return '×' + fmt(v, 2); });
        const limit = (x) => { if (min && x < min.v) x = min.v; if (max && x > max.v) x = max.v; return x; };
        const ownList = (e.ownAll && e.ownAll[f.id]) || [e.own[f.id]];
        const raw = (base ? base.v : f.id === 1 ? 0 : e.own[f.id]) * (flat ? flat.v : 1) * factor;
        const out = limit(raw);
        const outs = (base ? base.all : ownList).slice(0, count).map((v) => limit(v * (flat ? flat.v : 1) * factor));
        const applied = count > 1 ? joined(outs) : f.id === 1 ? (out >= 1 ? 'off' : out <= 0 ? 'on' : fmt(out, 2)) : fmt(out, 2);
        const clamped = count === 1 && out !== raw ? ' ' + (out > raw ? 'raised from ' : 'cut from ') + fmt(raw, 2) : '';
        const inGame = f.id === 1 ? '' : count > 1 && e.nowAll && e.nowAll[f.id] ? joined(e.nowAll[f.id]) : fmt(e.now[f.id], 2);
        return html`
          <span title=${f.tooltip} class=${touched ? '' : 'muted'}>${f.name}</span>
          <${Cell} f=${f} kind=${KIND.base} got=${base} ownRow=${ownRow(KIND.base)} placeholder=${f.id === 1 ? '0 (on)' : count > 1 ? joined(ownList) : fmt(e.own[f.id], 2)} />
          <${Cell} f=${f} kind=${KIND.flat} got=${flat} ownRow=${ownRow(KIND.flat)} placeholder="1" />
          <span class="mono muted">${parts.join(' ') || '-'}</span>
          <${Cell} f=${f} kind=${KIND.min} got=${min} ownRow=${ownRow(KIND.min)} placeholder="none" />
          <${Cell} f=${f} kind=${KIND.max} got=${max} ownRow=${ownRow(KIND.max)} placeholder="none" />
          <span><span class=${touched ? 'applied' : ''}>${applied}</span><span class="clamped">${clamped}</span></span>
          <span class="mono muted" title="What the emitter uses this frame">${inGame}</span>`;
      })}
    </div>
    <p class="hint">Typing in a cell sets the emitter's own value (yellow); ↺ deletes it and the role's (blue) or the model's own (grey) applies again. Empty min / max: no limit. A property with several values shows them all as a / b / c; its cell edits the first - the rest in the lines above.</p>
  <//>`;
}

// --- the right: curves ---------------------------------------------------------------------------------------------------------

function Curves() {
  const curves = store.rows('Curves');
  if (curves.length && !curves.some((c) => c.id === ui.curve)) ui.curve = curves[0].id;
  const now = curveNow();
  return html`
    <${Section} title="Curves" badges=${html`<${Badge}>${curves.length}<//>`}
        actions=${html`<${Button} kind="ghost" onClick=${async () => store.setUi({ curve: await newCurve(store, 6) })}>+ new curve<//>`}>
      <${CurveList} store=${store} now=${now} selected=${ui.curve} uses=${curveUses} onSelect=${(id) => store.setUi({ curve: id })} />
    <//>
    ${ui.curve ? html`<${Section} title=${curveName(store, ui.curve)}>
      <${CurveEditor} store=${store} curveId=${ui.curve} now=${now} uses=${curveUses(ui.curve)}
        onDelete=${async () => { if (!curveUses(ui.curve)) { await deleteCurve(store, ui.curve); store.setUi({ curve: 0 }); } }} />
    <//>` : null}`;
}

// --- the page ---------------------------------------------------------------------------------------------------------------------

function App() {
  const r = store.state.readouts.models;
  const player = store.state.readouts.player;
  return html`
    <${Toolbar} store=${store} page="particles.html"><span>${player && player.inWorld ? player.zone + (player.subzone ? ' · ' + player.subzone : '') : ''}</span><//>
    <div class="scope">
      <${ModelPicker} store=${store} page="particles" models=${r && r.models} inWorld=${r ? r.inWorld : undefined} value=${ui.model} empty="no model with particles within 40 yd"
        optionClass=${(m) => (m.lines ? 'editor' : usesRole(m.key) ? 'role' : '')}
        optionLabel=${(m) => (m.emitters ? ' - ' + m.emitters + ' emitter' + (m.emitters === 1 ? '' : 's') : '') + (m.lines ? ' - ' + m.lines + ' line' + (m.lines === 1 ? '' : 's') : '') + (usesRole(m.key) ? ' - role' : '')}
        onChange=${(id) => { select(id, -1); emitterPoll.now(); }} />
      <span class="spacer"></span>
      <${Checkbox} label="circles" checked=${ui.marker} title="The emitters circled in the world (the selected one numbered). Off: the game as it is." onChange=${(v) => { store.setUi({ marker: v }); syncMarker(); }} />
    </div>
    <div class="editor three">
      <div class="pane"><${Emitters} /><${Roles} /></div>
      <div class="pane"><${EmitterLines} /><${Result} /></div>
      <div class="pane"><${Curves} /></div>
    </div>`;
}

// The overlay's panel may pick another emitter: the page follows it (not right after picking here).
store.subscribe(() => {
  const r = store.state.readouts.models;
  // With the circles off the client's selection isn't sent (the command shows and selects at once): don't follow it then.
  if (!ui.marker || !r || !r.selected || !r.selected.model || Date.now() - pickedAt < 2000) return;
  if ((r.selected.model !== ui.model || r.selected.emitter !== ui.emitter) && r.models.some((m) => m.id === r.selected.model)) {
    ui.model = r.selected.model;
    ui.emitter = r.selected.emitter;
    lastMarker = ui.model + ':' + ui.emitter;
    store.changed();
  }
});

try { schema = await store.readout('particles.schema'); } catch (e) { store.fail(e); }
await loadCurveInputs(store);
store.poll('models', 'particles.models', '40', 1000);
const emitterPoll = store.poll('emitters', 'particles.emitters', () => ui.model || null, 300);
store.poll('player', 'player', '', 2000);
window.addEventListener('pagehide', () => client.beacon('particles.select', ''));
mount(store, App, document.getElementById('app'));
await store.start();
syncMarker();
