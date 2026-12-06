// The physics editor's page (kb: physics-editor, web-ui): a model near you as the scope, its bones, added bones, their
// rules and the bodies on them as one tree, the selection's form in the inspector. Built on the shared kit (lib/): one
// store, drawn again on every change; nothing here keeps its own copy of a row.
//
// Added bones are named by their row everywhere (their number changes between loads): bodies by ModelBone, joints by
// HangNew, bones by ParentNew.
import { createStore } from './lib/store.js';
import { realClient } from './lib/client.js';
import { fakeClient } from './lib/fake.js';
import { useEffect, useRef } from './lib/preact.js';
import { ModelPicker } from './lib/models.js';
import { html, mount, Toolbar, Section, Form, Tree, Badge, Button, Empty, Select, Checkbox, NumberInput, fmt, cx } from './lib/ui.js';

const TABLES = ['PhysicsBodies', 'PhysicsJoints', 'ModelBones', 'ModelBoneRules'];
const useFake = new URLSearchParams(location.search).has('fake');
const client = useFake ? fakeClient((await import('./physics.fake.js')).fakePhysics()) : realClient();
const store = createStore(client, {
  tables: TABLES,
  ui: {
    model: '',          // the model's id (physics.models)
    sel: '',            // 'bone:<index>' | 'added:<row>' | 'rule:<row>' | 'body:<row>' | 'new'
    newBone: null,      // the new-bone panel: { parentBone, parentNew, name }
    pick: null,         // a rule being picked: { bone: <row>, mode, kind: 'island' | 'submesh' }
    drawShapes: true, hidden: [], limits: false, mass: false,
    marker: true        // the editor's drawing in the world at all (off: the game as it is)
  }
});
const ui = store.state.ui;
// On the stand-in client a state can be opened from the address (?fake&model=a1&sel=added:1), for checking layouts.
if (useFake) { const p = new URLSearchParams(location.search); ui.model = p.get('model') || ''; ui.sel = p.get('sel') || ''; if (ui.sel === 'new') ui.newBone = { parentBone: 0, parentNew: 0, name: '' }; }

// --- what's known about the model ------------------------------------------------------------------------------------------

const RULE_NAMES = { 0: 'submesh', 1: 'island', 2: 'sphere', 3: 'capsule', 4: 'box' };
const RULE_USES = {
  0: ['Geoset', 'Radius', 'Falloff', 'OnlyBone'],
  1: ['A', 'OnlyBone'],
  2: ['A', 'Radius', 'Falloff', 'OnlyBone'],
  3: ['A', 'B', 'Radius', 'Falloff', 'OnlyBone'],
  4: ['A', 'B', 'Falloff', 'OnlyBone']
};
const RULE_ALWAYS = ['Kind', 'Mode', 'Flags', 'Comment'];
const JOINT_USES = { 0: ['Axis', 'Limits', 'Cone', 'Motor', 'Target'], 1: ['Axis', 'Limits', 'Motor', 'Target'], 2: ['Spring'], 3: [] };
const JOINT_ALWAYS = ['BodyA', 'Type', 'Anchor', 'Flags', 'Comment'];
const JOINT_NAMES = { 0: 'shoulder', 1: 'hinge', 2: 'weld', 3: 'ball' };
const TYPE_HELP = {
  0: 'Shoulder: a ball in a socket. The piece may tilt away from where it rests by up to Cone degrees in any direction, and turn around its own axis (Axis) by Limits degrees. A hanging lamp, a chain link.',
  1: 'Hinge: turns around one pin only, like a door. Axis is the pin\'s direction (0,0,1: a pin standing up, it turns sideways; 1,0,0: a pin along x, it swings forward and back). Limits: how far each way. A lid, a sign on two rings.',
  2: 'Weld: held in place, as if welded - but Spring makes it springy: 0 Hz is rigid, a few Hz wobbles back (an antenna, a feather). Axis and limits do nothing.',
  3: 'Ball: a ball in a socket with no limits at all - it may turn any way. A rope link. Axis and limits do nothing.'
};

function modelKey(path) { let k = (path || '').toLowerCase().replace(/\//g, '\\'); if (k.endsWith('.mdx')) k = k.slice(0, -4) + '.m2'; return k; }
function model() { const m = store.state.readouts.model; return m && !m.error && m.id === ui.model ? m : null; }
function key() { const m = model(); return m ? m.key : ''; }
const ofModel = (table) => store.rows(table).filter((r) => modelKey(r.Model) === key());
const added = () => ofModel('ModelBones');
const bodies = () => ofModel('PhysicsBodies');
const joints = () => ofModel('PhysicsJoints');
const rulesOf = (row) => store.rows('ModelBoneRules').filter((r) => r.Bone === row);
const fileBone = (index) => { const m = model(); return m ? m.bones.find((b) => b.index === index && !b.added) || null : null; };
const indexOfRow = (row) => { const m = model(); const b = m && row ? m.bones.find((x) => x.row === row) : null; return b ? b.index : -1; };
const pivotOf = (index) => { const m = model(); const b = m ? m.bones.find((x) => x.index === index) : null; return b ? b.pivot : null; };
const addedName = (row) => { const b = store.row('ModelBones', row); return b ? b.Name || 'added bone ' + row : 'added bone #' + row; };
// A body's bone now: on an added bone, where its row sits this load (its Bone field is only a note then); -1: not placed.
const boneOfBody = (b) => (b.ModelBone ? indexOfRow(b.ModelBone) : b.Bone);
const bodyOn = (index) => bodies().find((b) => boneOfBody(b) === index) || null;
const jointOf = (body) => joints().find((j) => j.BodyB === body) || null;
const bodyName = (id) => { const b = store.row('PhysicsBodies', id); return b ? b.Name || 'body ' + id : 'body #' + id; };
function hangsFrom(j) {
  if (!j) return 'nothing';
  if (j.BodyA) return bodyName(j.BodyA);
  if (j.HangNew) return addedName(j.HangNew) + ' (follows it)';
  if (j.HangBone) return 'bone ' + (j.HangBone - 1) + ' (follows it)';
  return 'its bone\'s parent (follows it)';
}
// Where a selection sits in the model (for the marker): the bone's index, or -1.
function boneOfSelection(sel) {
  const [kind, raw] = sel.split(':');
  const id = Number(raw);
  if (kind === 'bone') return id;
  if (kind === 'added') return indexOfRow(id);
  if (kind === 'rule') { const r = store.row('ModelBoneRules', id); return r ? indexOfRow(r.Bone) : -1; }
  if (kind === 'body') { const b = store.row('PhysicsBodies', id); return b ? boneOfBody(b) : -1; }
  return -1;
}

// --- mass: density x the shape's volume -------------------------------------------------------------------------------------

function volumeOf(b) {
  const r = Math.max(0.005, b.Radius || 0);
  if (b.Shape === 1) return 4 / 3 * Math.PI * r ** 3;
  if (b.Shape === 2) return 8 * Math.max(0.005, Math.abs(b.B[0])) * Math.max(0.005, Math.abs(b.B[1])) * Math.max(0.005, Math.abs(b.B[2]));
  const len = Math.hypot(b.B[0] - b.A[0], b.B[1] - b.A[1], b.B[2] - b.A[2]);
  return Math.PI * r * r * len + 4 / 3 * Math.PI * r ** 3;
}
const massOf = (b) => (b.Density > 0 ? b.Density : 1000) * volumeOf(b);

// The highest and lowest point of a body's shape in model space (for "hinge at…"); null without its bone's pivot.
function bodyEnds(b) {
  const pivot = pivotOf(boneOfBody(b));
  if (!pivot) return null;
  const at = (v) => [pivot[0] + v[0], pivot[1] + v[1], pivot[2] + v[2]];
  const r = Math.max(0.005, b.Radius || 0);
  if (b.Shape === 1) { const c = at(b.A); return { top: [c[0], c[1], c[2] + r], bottom: [c[0], c[1], c[2] - r] }; }
  if (b.Shape === 2) { const c = at(b.A); const h = Math.abs(b.B[2]); return { top: [c[0], c[1], c[2] + h], bottom: [c[0], c[1], c[2] - h] }; }
  let hi = at(b.A), lo = at(b.B);
  if (hi[2] < lo[2]) [hi, lo] = [lo, hi];
  const d = [hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]];
  const l = Math.hypot(...d);
  const u = l > 1e-6 ? d.map((x) => x / l) : [0, 0, 1];
  return { top: hi.map((x, k) => x + u[k] * r), bottom: lo.map((x, k) => x - u[k] * r) };
}

// --- the marker in the world (the client draws it; the page says what) --------------------------------------------------------

const show = (arg) => store.command('physics.show', arg);
let lastMarker = '';
function syncMarker() {
  const index = ui.model && ui.sel ? boneOfSelection(ui.sel) : -1;
  const want = ui.model && ui.marker ? ui.model + ':' + index : '';
  if (want !== lastMarker) { lastMarker = want; store.command('physics.select', want); }
}
function syncShapes() { show('shapes=' + (ui.drawShapes ? 1 : 0)); show('hide=' + ui.hidden.join(',')); show('limits=' + (ui.limits ? 1 : 0)); }
const hoverIsland = (p) => show('hover=' + (p && ui.model ? ui.model + ':' + p.join(',') : ''));

// --- actions ----------------------------------------------------------------------------------------------------------------

function select(sel) {
  store.setUi({ sel, pick: null });
  hoverIsland(null);
  if (sel.startsWith('rule:')) show('focus=' + sel.slice(5));
  syncMarker();
}

async function addBody(index) {
  const r = await store.command('physics.add', ui.model + ':' + index);
  if (r && r.error) store.fail(new Error(r.error));
  if (r && r.body) { store.recordAction(['PhysicsBodies', 'PhysicsJoints']); await store.load('PhysicsBodies'); await store.load('PhysicsJoints'); select('body:' + r.body); }
}

// A new added bone with its first rule; the parent by number (a file's bone) or by row (an added one).
async function createBone(name, parent, rule) {
  const m = model();
  if (!m) return;
  // The bone and its first rule as one action (one undo).
  const ids = await store.addMany([
    { table: 'ModelBones', ref: 'bone', values: { Name: name, Model: m.path, ParentBone: parent.parentNew ? 0 : parent.parentBone, ParentNew: parent.parentNew || 0, PivotMode: 0, KeyBone: -1 } },
    { table: 'ModelBoneRules', ref: 'rule', values: { Bone: { ref: 'bone' }, Mode: 0, OnlyBone: -1, ...rule } }]);
  store.setUi({ newBone: null });
  select('added:' + ids.bone);
}

// A rule placed where it makes sense: shapes around the bone's pivot (its own when placed, else its parent's).
function addRule(boneRow, mode, kind) {
  if (kind === 1 || kind === 0) { store.setUi({ pick: { bone: boneRow, mode, kind: kind === 1 ? 'island' : 'submesh' } }); return; }
  const b = store.row('ModelBones', boneRow);
  const at = pivotOf(indexOfRow(boneRow)) || pivotOf(b && !b.ParentNew ? b.ParentBone : indexOfRow(b ? b.ParentNew : 0)) || [0, 0, 0];
  const shape = kind === 2 ? { A: at, Radius: 0.2 } : kind === 3 ? { A: at, B: [at[0], at[1], at[2] - 0.3], Radius: 0.1 } : { A: at, B: [0.1, 0.1, 0.1] };
  store.add('ModelBoneRules', { Bone: boneRow, Kind: kind, Mode: mode, OnlyBone: -1, ...shape }).then((id) => select('rule:' + id));
}

async function deleteAdded(row) {
  const rules = rulesOf(row);
  const on = bodies().filter((b) => b.ModelBone === row);
  const children = added().filter((b) => b.ParentNew === row);
  const more = [rules.length && rules.length + ' rule(s)', on.length && on.length + ' body(ies) with their joints'].filter(Boolean);
  if ((more.length || children.length) && !confirm('Delete "' + addedName(row) + '"' + (more.length ? ' with ' + more.join(' and ') : '') + '?' +
    (children.length ? '\n' + children.length + ' added bone(s) hanging from it move to bone 0.' : ''))) return;
  // One action (one undo): the bodies with their joints, the rules, the children moved, the bone.
  await store.batch([...on.flatMap((b) => bodyOps(b.id)), ...rules.map((r) => ['remove', 'ModelBoneRules', r.id]),
    ...children.flatMap((c) => [['set', 'ModelBones', c.id, 'ParentNew', 0, 0], ['set', 'ModelBones', c.id, 'ParentBone', 0, 0]]),
    ['remove', 'ModelBones', row]]);
  select('');
}

// The edits that delete a body: its joint gone, the bodies hanging from it hung from their bone's parent.
const bodyOps = (id) => [...joints().filter((j) => j.BodyA === id).map((j) => ['set', 'PhysicsJoints', j.id, 'BodyA', 0, 0]),
  ...joints().filter((j) => j.BodyB === id).map((j) => ['remove', 'PhysicsJoints', j.id]), ['remove', 'PhysicsBodies', id]];

async function deleteBody(id) {
  const hanging = joints().filter((j) => j.BodyA === id);
  if (hanging.length && !confirm('Delete "' + bodyName(id) + '"? ' + hanging.length + ' body(ies) hang from it and will hang from their bone\'s parent instead.')) return;
  await store.batch(bodyOps(id));
  select('');
}

// --- the tree ---------------------------------------------------------------------------------------------------------------

function treeItems() {
  const m = model();
  if (!m) return [];
  const items = [];
  const placedBodies = new Set();
  const seenAdded = new Set();
  const blocked = m.physics === 'file';
  const rows = added();

  const bodyItems = (list, depth) => {
    for (const b of list) {
      placedBodies.add(b.id);
      const j = jointOf(b.id);
      items.push({ key: 'body:' + b.id, label: b.Name || 'body ' + b.id, kind: 'body', depth,
        meta: b.Type === 1 ? (j ? JOINT_NAMES[j.Type] : 'loose') : 'follows', title: 'Hangs from ' + hangsFrom(j) });
    }
  };
  const addedChildrenOf = (parentKey) => rows.filter((r) => {
    if (r.ParentNew && rows.some((x) => x.id === r.ParentNew)) return parentKey === 'added:' + r.ParentNew;
    return parentKey === (r.ParentBone >= 0 && fileBone(r.ParentBone) ? 'bone:' + r.ParentBone : 'root');
  });
  const walk = (nodeKey, parentIndex, depth) => {
    for (const b of m.bones.filter((x) => !x.added && x.parent === parentIndex && nodeKey !== null)) {
      const body = bodyOn(b.index);
      items.push({ key: 'bone:' + b.index, label: 'bone ' + b.index + (b.keyBone >= 0 ? ' · key ' + b.keyBone : ''), depth,
        meta: (b.animated ? 'anim · ' : '') + b.vertices + ' v', title: 'Pivot ' + b.pivot.map((x) => fmt(x, 3)).join(' ') + ', flags 0x' + (b.flags >>> 0).toString(16),
        actions: [
          ...(!body && !blocked ? [{ label: '+ body', title: 'A body fitted to this bone, hung from what holds it', onClick: () => addBody(b.index) }] : []),
          { label: '+ bone', title: 'A new bone under this one, taking part of the mesh', onClick: () => store.setUi({ sel: 'new', newBone: { parentBone: b.index, parentNew: 0, name: '' } }) }
        ] });
      bodyItems(bodies().filter((x) => !x.ModelBone && x.Bone === b.index), depth + 1);
      addedWalk('bone:' + b.index, depth + 1);
      walk('bone:' + b.index, b.index, depth + 1);
    }
  };
  const addedWalk = (parentKey, depth) => {
    for (const r of addedChildrenOf(parentKey)) {
      if (seenAdded.has(r.id)) continue;
      seenAdded.add(r.id);
      const index = indexOfRow(r.id);
      items.push({ key: 'added:' + r.id, label: r.Name || 'added bone ' + r.id, kind: 'added', depth, dim: index < 0,
        meta: index >= 0 ? 'bone ' + index : 'not placed', title: index >= 0 ? '' : notPlacedWhy(m),
        actions: [
          ...(index >= 0 && !bodyOn(index) && !blocked ? [{ label: '+ body', title: 'A body fitted to this bone', onClick: () => addBody(index) }] : []),
          { label: '+ bone', title: 'A new bone hanging from this one (a chain)', onClick: () => store.setUi({ sel: 'new', newBone: { parentBone: 0, parentNew: r.id, name: '' } }) }
        ] });
      for (const rule of rulesOf(r.id)) {
        items.push({ key: 'rule:' + rule.id, label: (rule.Mode === 1 ? 'cut: ' : 'add: ') + (RULE_NAMES[rule.Kind] || 'rule'), depth: depth + 1,
          kind: cx('rule', rule.Mode === 1 && 'cut'), dim: (rule.Flags & 1) !== 0, meta: ui.hidden.includes(rule.id) ? 'hidden' : '',
          actions: [{ label: 'x', title: 'Delete this rule', onClick: () => store.remove('ModelBoneRules', rule.id) }] });
      }
      bodyItems(bodies().filter((x) => x.ModelBone === r.id), depth + 1);
      addedWalk('added:' + r.id, depth + 1);
    }
  };

  addedWalk('root', 0);
  walk('root', -1, 0);

  // Everything that couldn't be placed, still reachable.
  const loose = [
    ...rows.filter((r) => !seenAdded.has(r.id)).map((r) => ({ key: 'added:' + r.id, label: r.Name || 'added bone ' + r.id, kind: 'added', depth: 1, dim: true, meta: 'parent loop' })),
    ...bodies().filter((b) => !placedBodies.has(b.id)).map((b) => ({ key: 'body:' + b.id, label: b.Name || 'body ' + b.id, kind: 'body', depth: 1, dim: true,
      meta: b.ModelBone ? 'bone not placed' : 'no bone ' + b.Bone, title: 'Its bone isn\'t in the model now' }))
  ];
  if (loose.length) items.push({ key: 'group:loose', label: 'Not placed', kind: 'group' }, ...loose);
  return items;
}

function notPlacedWhy(m) {
  if (m.added.retail && !m.added.loaded) return 'A retail file loads its added bones only when it has rows: load it again (leave the area and come back).';
  return 'No spare bone was free: load the model again (leave the area and come back).';
}

// --- the scope bar ----------------------------------------------------------------------------------------------------------

function Scope() {
  const r = store.state.readouts.models;
  const m = model();
  const badges = [];
  if (m) {
    const a = m.added;
    if (m.physics === 'file') badges.push(html`<${Badge} kind="warn" title="Retail physics from the file: the editor leaves it alone for now">file physics<//>`);
    if (a.retail) badges.push(html`<${Badge} title="Read by the retail loader: added bones only with rows of its own (experimental)">retail<//>`);
    if (a.loaded) badges.push(html`<${Badge} kind="ok" title=${(a.total - a.original) + ' bone(s) added: ' + a.used + ' taken, ' + (a.total - a.original - a.used) + ' spare'}>${a.used} added · ${a.total - a.original - a.used} spare<//>`);
    else badges.push(html`<${Badge} title="This model loaded without spare bones: a new bone applies when it loads again">no spares<//>`);
    if (a.waiting) badges.push(html`<${Badge} kind="warn" title=${notPlacedWhy(m)}>${a.waiting} waiting<//>`);
  }
  return html`<div class="scope">
    <${ModelPicker} store=${store} page="physics" models=${r && r.models} inWorld=${r ? r.inWorld : undefined} value=${ui.model} empty="no model within 30 yd"
      optionClass=${(x) => (x.physics !== 'none' ? x.physics : '')} optionLabel=${(x) => (x.physics === 'editor' ? ' - editor' : x.physics === 'file' ? ' - file physics' : '')}
      onChange=${(id) => { store.setUi({ model: id, sel: '', newBone: null, pick: null }); modelPoll.now(); syncMarker(); }} />
    ${badges}
    <span class="spacer"></span>
    <${Checkbox} label="bones" checked=${ui.marker} title="The editor's drawing in the world: the selected bone, its vertices, bones, bodies, joints, shapes. Off: the game as it is." onChange=${(v) => { store.setUi({ marker: v }); syncMarker(); }} />
    <${Checkbox} label="shapes" checked=${ui.drawShapes} title="Added bones' rules drawn in the world: adds green, cut-outs red, the falloff's edge fainter" onChange=${(v) => { store.setUi({ drawShapes: v }); syncShapes(); }} />
    <${Checkbox} label="limits" checked=${ui.limits} title="The joints' limits drawn in the world: a shoulder's cone, a hinge's pin" onChange=${(v) => { store.setUi({ limits: v }); syncShapes(); }} />
    <${Checkbox} label="mass" checked=${ui.mass} title="Edit mass instead of density (the same field underneath: density = mass / volume)" onChange=${(v) => store.setUi({ mass: v })} />
  </div>`;
}

// --- the inspector ----------------------------------------------------------------------------------------------------------

function BoneInspector({ index }) {
  const m = model();
  const b = m.bones.find((x) => x.index === index);
  if (!b) return html`<${Empty}>Bone ${index} isn't in the model.<//>`;
  const body = bodyOn(index);
  const blocked = m.physics === 'file';
  return html`<${Section} title=${'Bone ' + index}
      badges=${[b.animated && html`<${Badge} title="It has its own animation: a joint on it springs back to it">animated<//>`, b.keyBone >= 0 && html`<${Badge}>key ${b.keyBone}<//>`]}
      actions=${[
        body ? html`<${Button} kind="ghost" onClick=${() => select('body:' + body.id)}>its body<//>` : html`<${Button} disabled=${blocked} onClick=${() => addBody(index)} title="A capsule fitted to the vertices skinned to it, hinged at their top, hung from what holds that point">+ body<//>`,
        html`<${Button} kind="ghost" onClick=${() => store.setUi({ sel: 'new', newBone: { parentBone: index, parentNew: 0, name: '' } })}>+ bone under it<//>`
      ]}>
    <div class="form">
      <span class="field-label">parent</span><span>${b.parent >= 0 ? 'bone ' + b.parent : 'the root'}</span>
      <span class="field-label">pivot</span><span>${b.pivot.map((x) => fmt(x, 3)).join('  ')} <span class="muted">(yd, model axes)</span></span>
      <span class="field-label">vertices</span><span>${b.vertices} skinned mostly to it</span>
      <span class="field-label">flags</span><span>0x${(b.flags >>> 0).toString(16)}</span>
    </div>
    ${!b.vertices ? html`<p class="hint">Nothing is skinned mostly to this bone: a body here moves only the bones below it. A part without a bone of its own gets one with "+ bone under it".</p>` : null}
    ${blocked ? html`<p class="hint">This model has physics of its own (a retail file): the editor leaves it alone for now.</p>` : null}
  <//>`;
}

// One picker for ParentBone and ParentNew: the file's bones by number, added bones by row.
function ParentPicker({ row }) {
  const m = model();
  const options = [{ value: 'f-1', label: 'the model\'s root', group: 'the file\'s bones' },
    ...m.bones.filter((b) => !b.added).map((b) => ({ value: 'f' + b.index, label: 'bone ' + b.index, group: 'the file\'s bones' })),
    ...added().filter((o) => o.id !== row.id).map((o) => ({ value: 'r' + o.id, label: addedName(o.id), group: 'added bones' }))];
  const value = row.ParentNew ? 'r' + row.ParentNew : 'f' + row.ParentBone;
  return html`<${Select} value=${value} options=${options} title="The bone it hangs from: one of the file's, or another added bone (a chain)"
    onChange=${(v) => store.setMany('ModelBones', row.id, v[0] === 'r' ? { ParentNew: Number(v.slice(1)), ParentBone: 0 } : { ParentBone: Number(v.slice(1)), ParentNew: 0 })} />`;
}

function IslandList({ onPick, picked }) {
  const islands = store.state.readouts.islands;
  if (!islands) return html`<${Empty}>Reading the islands…<//>`;
  if (!islands.length) return html`<${Empty}>No islands.<//>`;
  return html`<div class="tree pick-list" onMouseLeave=${() => hoverIsland(null)}>
    ${islands.map((is, i) => html`<div class=${cx('tree-row', picked === i && 'current')} title=${'Top vertex ' + is.top.map((x) => fmt(x, 3)).join(' ') + ', geoset ' + is.geoset}
        onMouseEnter=${() => hoverIsland(is.top)} onClick=${() => onPick(is, i)}>
      <span class="tree-label">island ${i} - top at z ${fmt(is.top[2], 2)}</span><span class="tree-meta">${is.vertices} v · bone ${is.bone}</span></div>`)}
  </div>`;
}

function GeosetList({ onPick }) {
  const m = model();
  return html`<div class="tree pick-list">${(m.geosets || []).map((g) => html`<div class="tree-row" onClick=${() => onPick(g)}>
    <span class="tree-label">geoset ${g.id}</span><span class="tree-meta">${g.vertices} v</span></div>`)}</div>`;
}

function NewBonePanel() {
  const nb = ui.newBone;
  if (!nb) return html`<${Empty}>Pick a bone in the tree, then "+ bone".<//>`;
  const parent = nb.parentNew ? addedName(nb.parentNew) : nb.parentBone >= 0 ? 'bone ' + nb.parentBone : 'the root';
  const at = nb.parentNew ? pivotOf(indexOfRow(nb.parentNew)) : pivotOf(nb.parentBone);
  const name = (fallback) => nb.name || fallback;
  return html`<${Section} title="New bone" badges=${html`<${Badge}>under ${parent}<//>`} actions=${html`<${Button} kind="ghost" onClick=${() => select('')}>Cancel<//>`}>
    <div class="form"><span class="field-label">name</span>
      <input type="text" class="text" value=${nb.name} placeholder="e.g. Lamp" onInput=${(e) => { nb.name = e.currentTarget.value; }} /></div>
    <p class="hint">What it takes to begin with - refine with more rules afterwards. Hover an island to light it in the world (cyan).</p>
    <div class="form-group">an island (a piece of mesh joined by its triangles), top to bottom</div>
    <${IslandList} onPick=${(is, i) => createBone(name('island ' + i), nb, { Kind: 1, A: is.top })} />
    <div class="form-group">or a whole submesh</div>
    <${GeosetList} onPick=${(g) => createBone(name('geoset ' + g.id), nb, { Kind: 0, Geoset: g.id })} />
    <div class="form-group">or a sphere</div>
    <div class="row"><${Button} kind="ghost" onClick=${() => createBone(name('sphere'), nb, { Kind: 2, A: at || [0, 0, 0], Radius: 0.2 })}>a sphere around the parent's pivot<//></div>
  <//>`;
}

function RuleBox({ rule, focused }) {
  const ref = useRef(null);
  useEffect(() => { if (focused && ref.current) ref.current.scrollIntoView({ block: 'nearest' }); }, [focused]);
  const uses = RULE_USES[rule.Kind] || [];
  const hidden = ui.hidden.includes(rule.id);
  const snap = async () => {
    const r = await store.command('physics.snap', ui.model + ':' + rule.A.join(','));
    if (r && r.at) store.setMany('ModelBoneRules', rule.id, { A: r.at });
  };
  return html`<div ref=${ref} class=${cx('section', 'rule-box', focused && 'focused')}
      onMouseEnter=${() => show('focus=' + rule.id)} onMouseLeave=${() => show('focus=' + (ui.sel === 'rule:' + rule.id ? rule.id : 0))}>
    <div class="section-head">
      <h2 class=${rule.Mode === 1 ? 'cut' : 'add'}>${rule.Mode === 1 ? 'cut out: ' : 'add: '}${RULE_NAMES[rule.Kind] || 'rule'}</h2>
      <span class="muted">rule ${rule.id}</span><span class="spacer"></span>
      <${Checkbox} label="draw" checked=${!hidden} title="Draw this rule's shape in the world"
        onChange=${(v) => { store.setUi({ hidden: v ? ui.hidden.filter((x) => x !== rule.id) : [...ui.hidden, rule.id] }); syncShapes(); }} />
      <button class="mini ghost" title="Delete this rule" onClick=${() => store.remove('ModelBoneRules', rule.id)}>x</button>
    </div>
    <${Form} store=${store} table="ModelBoneRules" row=${rule} only=${['Kind', 'Mode', 'Geoset', 'A', 'B', 'Radius', 'Falloff', 'OnlyBone', 'Flags', 'Comment']}
      unused=${(n) => RULE_ALWAYS.includes(n) || uses.includes(n) ? '' : 'Not used by a ' + (RULE_NAMES[rule.Kind] || 'rule of this kind')}
      extra=${(n) => n === 'A' && rule.Kind === 1 ? html`<button class="mini ghost" title="Move A onto the nearest vertex of the model: exact, so a nearby piece can't take over" onClick=${snap}>snap</button>` : null} />
  </div>`;
}

function AddedInspector({ row, focusRule }) {
  const b = store.row('ModelBones', row);
  if (!b) return html`<${Empty}>This added bone is gone.<//>`;
  const m = model();
  const index = indexOfRow(row);
  const body = index >= 0 ? bodyOn(index) : null;
  const rules = rulesOf(row);
  const pick = ui.pick && ui.pick.bone === row ? ui.pick : null;
  const kinds = [1, 2, 3, 4, 0];
  const addBar = (mode) => html`<div class="row"><span class=${cx('muted', 'add-label', mode === 1 && 'cut')}>${mode === 1 ? 'cut out' : 'add'}</span>
    ${kinds.map((k) => html`<button class="mini ghost" onClick=${() => addRule(row, mode, k)} title=${k === 1 ? 'Pick an island (hover lights it)' : k === 0 ? 'Pick a submesh' : 'Placed around the bone\'s pivot'}>${RULE_NAMES[k]}</button>`)}</div>`;
  const pickRule = (values) => store.add('ModelBoneRules', { Bone: row, Mode: pick.mode, OnlyBone: -1, ...values }).then((id) => { hoverIsland(null); select('rule:' + id); });
  return html`
    <${Section} title=${b.Name || 'added bone ' + row}
        badges=${index >= 0 ? html`<${Badge} kind="ok" title="Its number this load (it can change: everything names it by its row)">bone ${index}<//>` : html`<${Badge} kind="warn" title=${notPlacedWhy(m)}>not placed<//>`}
        actions=${[
          index >= 0 && (body ? html`<${Button} kind="ghost" onClick=${() => select('body:' + body.id)}>its body<//>` : html`<${Button} disabled=${m.physics === 'file'} onClick=${() => addBody(index)}>+ body<//>`),
          html`<${Button} kind="danger" onClick=${() => deleteAdded(row)} title="With its rules and the bodies on it">Delete<//>`
        ]}>
      <${Form} store=${store} table="ModelBones" row=${b} only=${['Name', 'ParentBone', 'PivotMode', 'Pivot', 'KeyBone', 'NameCrc', 'Flags', 'Comment']}
        label=${(n) => (n === 'ParentBone' ? 'Parent' : null)}
        custom=${(n) => (n === 'ParentBone' ? html`<${ParentPicker} row=${b} />` : null)}
        unused=${(n) => (n === 'Pivot' && b.PivotMode !== 2 ? 'Read only when PivotMode is the defined Pivot point' : '')} />
      <p class="hint">The bone's dot in the world is its pivot: the highest vertex it takes, the weighted middle of what it takes (more vertices pull harder), or the Pivot field.</p>
    <//>
    <${Section} title="What it takes" badges=${html`<${Badge}>${rules.length} rule(s)<//>`}>
      <p class="hint">The adds together are what it takes (none: the whole model); cut-outs take from that, in any order. Shapes are in the model's own space and rest pose: a box is A (its centre) out to B (half its size) along the model's axes.</p>
      ${addBar(0)}${addBar(1)}
      ${pick && pick.kind === 'island' ? html`<div class="section"><div class="section-head"><h2>Pick an island to ${pick.mode === 1 ? 'cut out' : 'add'}</h2><span class="spacer"></span><button class="mini ghost" onClick=${() => store.setUi({ pick: null })}>cancel</button></div>
        <${IslandList} onPick=${(is) => pickRule({ Kind: 1, A: is.top })} /></div>` : null}
      ${pick && pick.kind === 'submesh' ? html`<div class="section"><div class="section-head"><h2>Pick a submesh to ${pick.mode === 1 ? 'cut out' : 'add'}</h2><span class="spacer"></span><button class="mini ghost" onClick=${() => store.setUi({ pick: null })}>cancel</button></div>
        <${GeosetList} onPick=${(g) => pickRule({ Kind: 0, Geoset: g.id })} /></div>` : null}
      ${rules.map((r) => html`<${RuleBox} key=${r.id} rule=${r} focused=${r.id === focusRule} />`)}
      ${rules.length ? null : html`<${Empty}>No rules: it takes the whole model. Add one above.<//>`}
    <//>`;
}

function BodyInspector({ id }) {
  const body = store.row('PhysicsBodies', id);
  if (!body) return html`<${Empty}>This body is gone.<//>`;
  const m = model();
  const all = bodies();
  const index = boneOfBody(body);
  const refit = async () => { const r = await store.command('physics.refit', ui.model + ':' + id); if (r && r.error) store.fail(new Error(r.error)); else store.recordAction(['PhysicsBodies']); };
  const where = body.ModelBone ? addedName(body.ModelBone) + (index >= 0 ? ' (bone ' + index + ')' : ' (not placed)') : 'bone ' + body.Bone;
  return html`
    <${Section} title=${body.Name || 'body ' + id} badges=${html`<${Badge}>on ${where}<//>`}
        actions=${[html`<${Button} kind="ghost" onClick=${refit} title="A capsule along the vertices skinned to the bone">Fit again<//>`,
          html`<${Button} kind="danger" onClick=${() => deleteBody(id)} title="And its joint">Delete<//>`]}>
      <${Form} store=${store} table="PhysicsBodies" row=${body} skip=${['Model']}
        unused=${(n) => (n === 'Bone' && body.ModelBone ? 'On an added bone (ModelBone): this number is only a note - the bone is found by its row' : '')}
        label=${(n) => (n === 'Density' && ui.mass ? 'Mass' : null)}
        custom=${(n, dim) => (n === 'Density' && ui.mass ? html`<${NumberInput} value=${massOf(body)} min=${0.0001} title="Mass: written as density = mass / the shape's volume"
          onInput=${(v) => store.set('PhysicsBodies', id, 'Density', v / volumeOf(body))} disabled=${!!dim} />` : null)}
        extra=${(n) => (n === 'Density' ? html`<span class="muted">${ui.mass ? 'density ' + fmt(body.Density, 1) : '= mass ' + fmt(massOf(body), 2)}</span>` : null)} />
    <//>
    ${joints().filter((j) => j.BodyB === id).map((j) => html`<${JointBox} key=${j.id} joint=${j} body=${body} all=${all} />`)}
    ${!jointOf(id) && body.Type === 1 ? html`<p class="hint error">This simulated body hangs off nothing: it falls but is never written to its bone. Delete it and add it again.</p>` : null}`;
}

function JointBox({ joint: j, body, all }) {
  const m = model();
  const uses = JOINT_USES[j.Type] || [];
  const own = pivotOf(boneOfBody(body));
  const hangOptions = [{ value: 'p', label: 'its bone\'s parent (follows it)' },
    ...all.filter((b) => b.id !== body.id).map((b) => ({ value: 'b' + b.id, label: bodyName(b.id), group: 'a body' })),
    ...m.bones.filter((b) => !b.added).map((b) => ({ value: 'n' + b.index, label: 'bone ' + b.index + ' (follows it)', group: 'a bone of the file' })),
    ...added().map((r) => ({ value: 'h' + r.id, label: addedName(r.id) + ' (follows it)', group: 'an added bone' }))];
  const hangValue = j.BodyA ? 'b' + j.BodyA : j.HangNew ? 'h' + j.HangNew : j.HangBone ? 'n' + (j.HangBone - 1) : 'p';
  const points = [];
  for (const b of all) { const e = bodyEnds(b); if (e) points.push({ value: 't' + b.id, label: 'top of ' + bodyName(b.id), at: e.top, group: 'a body\'s end' }, { value: 'b' + b.id, label: 'bottom of ' + bodyName(b.id), at: e.bottom, group: 'a body\'s end' }); }
  for (const b of m.bones) points.push({ value: 'p' + b.index, label: (b.added && b.row ? addedName(b.row) : 'bone ' + b.index) + ' (' + b.pivot.map((x) => fmt(x, 2)).join(' ') + ')', at: b.pivot, group: 'a bone\'s pivot' });
  const from = j.BodyA ? all.find((b) => b.id === j.BodyA) : null;
  const ratio = from && from.Type === 1 ? Math.max(massOf(body), massOf(from)) / Math.max(1e-6, Math.min(massOf(body), massOf(from))) : 0;
  return html`<${Section} title=${'Joint: hangs from ' + hangsFrom(j)} badges=${html`<${Badge}>${JOINT_NAMES[j.Type] || 'joint'}<//>`}
      actions=${html`<${Button} kind="danger" onClick=${() => store.remove('PhysicsJoints', j.id)}>Delete joint<//>`}>
    <${Form} store=${store} table="PhysicsJoints" row=${j} skip=${['Model', 'BodyB', 'HangBone', 'HangNew']}
      label=${(n) => (n === 'BodyA' ? 'Hangs from' : null)}
      unused=${(n) => (JOINT_ALWAYS.includes(n) || uses.includes(n) ? '' : 'Not used by a ' + (JOINT_NAMES[j.Type] || 'joint of this type'))}
      custom=${(n) => (n === 'BodyA' ? html`<${Select} value=${hangValue} options=${hangOptions} title="What this body hangs from"
        onChange=${(v) => store.setMany('PhysicsJoints', j.id, { BodyA: v[0] === 'b' ? Number(v.slice(1)) : 0, HangBone: v[0] === 'n' ? Number(v.slice(1)) + 1 : 0, HangNew: v[0] === 'h' ? Number(v.slice(1)) : 0 })} />` : null)}
      extra=${(n) => (n === 'Anchor' && own ? html`<${Select} value="" placeholder="hinge at…" options=${points} title="Put the anchor (the point it turns around) at a bone's pivot, or at the top or bottom of a body"
        onChange=${(v) => { const p = points.find((x) => x.value === v); if (p) store.setMany('PhysicsJoints', j.id, { Anchor: [0, 1, 2].map((k) => p.at[k] - own[k]) }); }} />` : null)} />
    ${ratio > 5 ? html`<p class="hint error">The two pieces weigh ${fmt(massOf(from), 2)} and ${fmt(massOf(body), 2)} (1:${Math.round(ratio)}): above about 1:5 a chain stretches and shakes. Bring their masses closer.</p>` : null}
    <p class="hint">${TYPE_HELP[j.Type] || ''}</p>
  <//>`;
}

function Inspector() {
  const m = model();
  if (!ui.model) return html`<${Empty}>Pick a model near you in the bar above.<//>`;
  if (!m) { const r = store.state.readouts.model; return html`<${Empty}>${r && r.error ? r.error : 'Reading the model…'}<//>`; }
  const [kind, raw] = ui.sel.split(':');
  const id = Number(raw);
  if (kind === 'new') return html`<${NewBonePanel} />`;
  if (kind === 'bone') return html`<${BoneInspector} index=${id} />`;
  if (kind === 'added') return html`<${AddedInspector} row=${id} />`;
  if (kind === 'rule') { const r = store.row('ModelBoneRules', id); return r ? html`<${AddedInspector} row=${r.Bone} focusRule=${id} />` : html`<${Empty}>This rule is gone.<//>`; }
  if (kind === 'body') return html`<${BodyInspector} id=${id} />`;
  return html`<${Section} title=${m.name}>
    <p class="hint">Pick something in the tree. Hover a row for its actions: <b>+ body</b> fits a capsule to a bone and hangs it from what holds it; <b>+ bone</b> adds a bone that takes part of the mesh (an island, a submesh, shapes). A <b>body</b> is a piece that moves; its <b>joint</b> ties it to what it hangs from, at the <b>anchor</b>. Edits apply in game at once; Save writes the tables.</p>
    <p class="hint">In the world: the selected bone yellow with the vertices it moves as dots (yellow: all of their weight, red: a little); bodies as lines (simulated orange, following blue); each joint's anchor a yellow dot; an added bone's rules as wireframes.</p>
  <//>`;
}

// --- the page ---------------------------------------------------------------------------------------------------------------

let islandsFor = '';
function App() {
  const m = model();
  if (ui.model !== islandsFor) { islandsFor = ui.model; store.state.readouts.islands = null; loadIslands(); }
  const player = store.state.readouts.player;
  return html`
    <${Toolbar} store=${store} page="physics.html"><span>${player && player.inWorld ? player.zone + (player.subzone ? ' · ' + player.subzone : '') : ''}</span><//>
    <${Scope} />
    <div class="editor">
      <div class="pane">
        <${Tree} items=${treeItems()} selected=${ui.sel} onSelect=${(k) => { if (!k.startsWith('group:')) select(k); }}
          onHover=${(k) => show('focus=' + (k && k.startsWith('rule:') ? k.slice(5) : ui.sel.startsWith('rule:') ? ui.sel.slice(5) : 0))}
          empty=${!ui.model ? 'Pick a model near you.' : m ? 'This model has no bones.' : 'Reading the model…'} />
      </div>
      <div class="pane"><${Inspector} /></div>
    </div>`;
}

function loadIslands() {
  if (!ui.model) return;
  const id = ui.model;
  store.readout('physics.islands', id).then((r) => { if (ui.model === id) { store.state.readouts.islands = r.islands || []; store.changed(); } })
    .catch(() => { store.state.readouts.islands = []; store.changed(); });
}

store.poll('models', 'physics.models', '30', 1000);
const modelPoll = store.poll('model', 'physics.model', () => ui.model || null, 1000);
store.poll('player', 'player', '', 2000);
window.addEventListener('pagehide', () => client.beacon('physics.select', ''));
mount(store, App, document.getElementById('app'));
await store.start();
syncShapes();
show('hover=');
show('focus=0');
