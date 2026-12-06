// The pages' shared controls (kb: web-ui). Every editor page is built from these, so a control looks and behaves the
// same everywhere: a field is a label and a control with the tooltip on both, a field a row doesn't use is dimmed with
// why, an input keeps what you type while it has the focus, forms are drawn from the table's schema.
import { html, render, useState } from './preact.js';

export { html };

export const cx = (...classes) => classes.filter(Boolean).join(' ');

// --- mounting -----------------------------------------------------------------------------------------------------------

// Draws `App` (given the store) into `el`, again on every change of the store.
export function mount(store, App, el) {
  const draw = () => render(html`<${App} store=${store} />`, el);
  store.subscribe(draw);
  draw();
}

// --- numbers ------------------------------------------------------------------------------------------------------------

// Shown without float noise (0.100000001 as 0.1), at most 5 decimals.
export function fmt(v, decimals) {
  if (v === undefined || v === null || v === '' || !isFinite(v)) return '';
  const d = decimals === undefined ? 5 : decimals;
  return String(Number(Number(v).toFixed(d)));
}

// Typed text as a number: a decimal comma reads as a point; null when it isn't one (yet).
export function parseNumber(text) {
  const t = String(text).trim().replace(',', '.');
  if (t === '' || t === '-' || t === '.' || t === '-.') return null;
  const n = Number(t);
  return isFinite(n) ? n : null;
}

const clamp = (v, min, max) => (min !== undefined && min !== null && v < min ? min : max !== undefined && max !== null && v > max ? max : v);

// --- inputs ---------------------------------------------------------------------------------------------------------------

// A number. While it has the focus it shows what you type (the store may lag or be read again under it); every valid
// number goes out as you type. Up/down step it (shift: x10, alt: /10).
export function NumberInput({ value, onInput, step, min, max, integer, disabled, title, size }) {
  const [draft, setDraft] = useState(null);
  const s = step || (integer ? 1 : 0.01);
  const out = (n) => {
    let v = clamp(integer ? Math.round(n) : n, min, max);
    onInput(v);
    return v;
  };
  return html`<input type="text" inputmode="decimal" class=${cx('num', size)} value=${draft !== null ? draft : fmt(value)} disabled=${disabled}
    title=${title}
    onFocus=${(e) => setDraft(e.currentTarget.value)}
    onBlur=${() => setDraft(null)}
    onInput=${(e) => { const t = e.currentTarget.value; setDraft(t); const n = parseNumber(t); if (n !== null) out(n); }}
    onKeyDown=${(e) => {
      if (e.key !== 'ArrowUp' && e.key !== 'ArrowDown') return;
      e.preventDefault();
      const by = s * (e.shiftKey ? 10 : e.altKey ? 0.1 : 1) * (e.key === 'ArrowUp' ? 1 : -1);
      const base = parseNumber(draft !== null ? draft : value) || 0;
      setDraft(fmt(out(Number((base + by).toFixed(6)))));
    }} />`;
}

// Text, a name, a path. Same focus rule as numbers.
export function TextInput({ value, onInput, disabled, title, size, placeholder }) {
  const [draft, setDraft] = useState(null);
  return html`<input type="text" class=${cx('text', size)} value=${draft !== null ? draft : value || ''} disabled=${disabled} title=${title}
    placeholder=${placeholder}
    onFocus=${(e) => setDraft(e.currentTarget.value)} onBlur=${() => setDraft(null)}
    onInput=${(e) => { setDraft(e.currentTarget.value); onInput(e.currentTarget.value); }} />`;
}

// Two to four numbers in a row (a position, limits, a colour as floats).
export function VectorInput({ value, onInput, step, disabled, title, labels }) {
  const v = Array.isArray(value) ? value : [value];
  return html`<span class="vector" title=${title}>
    ${v.map((x, i) => html`<span class="vector-part">${labels ? html`<span class="muted">${labels[i]}</span>` : null}
      <${NumberInput} value=${x} step=${step} disabled=${disabled} onInput=${(n) => onInput(n, i)} size="s" /></span>`)}
  </span>`;
}

// A choice from a list: options [{ value, label, group?, disabled?, title?, className? }]; grouped when they name groups.
// A value that isn't among them is shown as such, so it can be seen and changed. While it has the focus (open) it keeps
// the options it opened with: a list that changes under the mouse (models re-sorted by distance) picks the wrong entry.
export function Select({ value, options, onChange, disabled, title, placeholder, className }) {
  const [frozen, setFrozen] = useState(null);
  const list = [...(frozen || options)];
  const known = list.some((o) => String(o.value) === String(value));
  if (!known && value !== undefined && value !== null && value !== '') list.push({ value, label: String(value) + ' (not in the list)', group: list.some((o) => o.group) ? 'other' : undefined });
  const groups = [];
  for (const o of list) {
    const g = o.group || '';
    let entry = groups.find((x) => x.name === g);
    if (!entry) groups.push(entry = { name: g, options: [] });
    entry.options.push(o);
  }
  const opt = (o) => html`<option value=${o.value} disabled=${o.disabled} title=${o.title} class=${o.className}>${o.label}</option>`;
  const chosen = list.find((o) => String(o.value) === String(value));
  return html`<select value=${value === undefined || value === null ? '' : String(value)} disabled=${disabled} title=${title}
    class=${cx(className, chosen && chosen.className)}
    onFocus=${() => setFrozen(options)} onBlur=${() => setFrozen(null)}
    onChange=${(e) => { const raw = e.currentTarget.value; const o = list.find((x) => String(x.value) === raw); onChange(o ? o.value : raw); e.currentTarget.blur(); }}>
    ${placeholder ? html`<option value="" disabled>${placeholder}</option>` : null}
    ${groups.map((g) => g.name ? html`<optgroup label=${g.name}>${g.options.map(opt)}</optgroup>` : g.options.map(opt))}
  </select>`;
}

export function Checkbox({ checked, onChange, label, disabled, title }) {
  return html`<label class="check" title=${title}><input type="checkbox" checked=${!!checked} disabled=${disabled}
    onChange=${(e) => onChange(e.currentTarget.checked)} />${label ? html`<span>${label}</span>` : null}</label>`;
}

// Bits as checkboxes: bits [{ value, name }].
export function FlagsInput({ value, bits, onChange, disabled }) {
  const v = Number(value) >>> 0;
  return html`<span class="flags">${bits.map((b) => html`<${Checkbox} label=${b.name} checked=${(v & b.value) !== 0} disabled=${disabled}
    onChange=${(on) => onChange(on ? (v | b.value) >>> 0 : (v & ~b.value) >>> 0)} />`)}${bits.length ? null : html`<${NumberInput} value=${v} integer onInput=${onChange} disabled=${disabled} />`}</span>`;
}

// A colour stored as 0xRRGGBB / 0xAARRGGBB (the alpha kept), or as three floats 0..1.
export function ColorInput({ value, format, onInput, disabled }) {
  if (format === 'float3' || Array.isArray(value)) {
    const v = Array.isArray(value) ? value : [0, 0, 0];
    const hex = '#' + v.slice(0, 3).map((x) => Math.round(Math.min(1, Math.max(0, x)) * 255).toString(16).padStart(2, '0')).join('');
    return html`<span class="vector"><input type="color" value=${hex} disabled=${disabled}
      onInput=${(e) => { const h = e.currentTarget.value; [1, 3, 5].forEach((p, i) => onInput(parseInt(h.slice(p, p + 2), 16) / 255, i)); }} />
      <${VectorInput} value=${v} step=${0.01} onInput=${onInput} disabled=${disabled} /></span>`;
  }
  const n = Number(value) >>> 0;
  const hex = '#' + (n & 0xFFFFFF).toString(16).padStart(6, '0');
  return html`<input type="color" value=${hex} disabled=${disabled}
    onInput=${(e) => onInput(((n & 0xFF000000) | parseInt(e.currentTarget.value.slice(1), 16)) >>> 0)} />`;
}

// A row of another table, named (never a bare id): `display` is the field that names it; 0 = none.
export function RefSelect({ store, target, display, value, onChange, filter, none, disabled, title }) {
  const t = store.table(target);
  if (!t) return html`<${NumberInput} value=${value} integer onInput=${onChange} disabled=${disabled} title=${title} />`;
  const name = (r) => (display && r[display] ? r[display] + ' ' : '') + '#' + r.id;
  const options = [{ value: 0, label: none || '- (none)' }, ...t.rows.filter((r) => !filter || filter(r)).map((r) => ({ value: r.id, label: name(r) }))];
  return html`<${Select} value=${value} options=${options} onChange=${(v) => onChange(Number(v))} disabled=${disabled} title=${title} />`;
}

// --- fields and forms -----------------------------------------------------------------------------------------------------

// Dragging a number field's label left or right changes it (shift x10, alt /10): typing stays the main way.
// scrub: { value, step, integer, min, max, onInput }.
// The drag lives on the element (the page redraws during it; the handlers are new each time, the element isn't).
const drags = new WeakMap();
function scrubHandlers(scrub) {
  if (!scrub) return {};
  return {
    onPointerDown: (e) => { if (e.button !== 0) return; drags.set(e.currentTarget, { x: e.clientX, value: Number(scrub.value) || 0 }); e.currentTarget.setPointerCapture(e.pointerId); },
    onPointerMove: (e) => {
      const start = drags.get(e.currentTarget);
      if (!start) return;
      const by = (scrub.integer ? 0.25 : scrub.step || 0.01) * (e.shiftKey ? 10 : e.altKey ? 0.1 : 1);
      let v = start.value + (e.clientX - start.x) * by;
      v = clamp(scrub.integer ? Math.round(v) : Number(v.toFixed(5)), scrub.min, scrub.max);
      scrub.onInput(v);
    },
    onPointerUp: (e) => drags.delete(e.currentTarget),
    onLostPointerCapture: (e) => drags.delete(e.currentTarget)
  };
}

// A label and its control, the tooltip on both. `dim`: why the row doesn't use it (shown dimmed and locked).
export function Field({ label, tooltip, dim, children, wide, scrub }) {
  const title = dim ? dim + (tooltip ? '\n\n' + tooltip : '') : tooltip || '';
  const drag = dim ? null : scrub;
  return html`<span class=${cx('field-label', dim && 'dim', drag && 'scrub')} title=${title + (drag ? (title ? '\n\n' : '') + 'Drag left or right to change it (shift: x10, alt: /10).' : '')}
      ...${scrubHandlers(drag)}>${label}</span>
    <span class=${cx('field-control', dim && 'dim', wide && 'wide')} title=${title}>${children}</span>`;
}

// The editor a schema field gets by its type.
export function Editor({ store, table, row, field, disabled }) {
  const f = field;
  const value = row[f.name];
  const set = (v, element) => store.set(table, row.id, f.name, v, element);
  const tip = f.tooltip;
  if (f.readOnly || f.type === 'id') return html`<span class="muted">${String(value)}</span>`;
  if (f.type === 'color') return html`<${ColorInput} value=${value} format=${f.colorFormat} onInput=${set} disabled=${disabled} />`;
  if (f.count > 1) return html`<${VectorInput} value=${value} onInput=${set} disabled=${disabled} title=${tip} />`;
  switch (f.type) {
    case 'bool': return html`<${Checkbox} checked=${value} onChange=${(on) => set(on ? 1 : 0)} disabled=${disabled} />`;
    case 'flags': return html`<${FlagsInput} value=${value} bits=${f.bits || []} onChange=${set} disabled=${disabled} />`;
    case 'enum': return html`<${Select} value=${value} options=${(f.values || []).map((v) => ({ value: v.value, label: v.name }))} onChange=${(v) => set(Number(v))} disabled=${disabled} />`;
    case 'reference': return html`<${RefSelect} store=${store} target=${f.target} display=${f.display} value=${value} onChange=${set} disabled=${disabled} />`;
    case 'string': case 'text': return html`<${TextInput} value=${value} onInput=${set} disabled=${disabled} size=${f.type === 'text' ? 'l' : ''} />`;
    case 'path': return html`<${TextInput} value=${value} onInput=${set} disabled=${disabled} size="xl" />`;
    case 'int': case 'uint': return html`<${NumberInput} value=${value} integer min=${f.type === 'uint' ? 0 : undefined} onInput=${set} disabled=${disabled} />`;
    default: return html`<${NumberInput} value=${value} onInput=${set} disabled=${disabled} />`;
  }
}

// A row as a form, from its table's schema: groups as headings, each field a Field.
//   skip: field names left out; only: just these, in this order
//   unused(name) -> why this row doesn't use the field ('' when it does)
//   custom(name) -> a control in place of the editor; extra(name) -> something after it; label(name) -> another label
export function Form({ store, table, row, skip, only, unused, custom, extra, label }) {
  const t = store.table(table);
  if (!t || !row) return null;
  const leave = new Set(['ID', ...(skip || [])]);
  const fields = only ? only.map((n) => t.fields.find((f) => f.name === n)).filter(Boolean) : t.fields.filter((f) => !f.hidden && !leave.has(f.name));
  const out = [];
  let group = null;
  for (const f of fields) {
    if (!only && f.group && f.group !== group) { group = f.group; out.push(html`<div class="form-group">${group}</div>`); }
    const dim = unused ? unused(f.name) || '' : '';
    const customControl = custom && custom(f.name, dim);
    const control = customControl || html`<${Editor} store=${store} table=${table} row=${row} field=${f} disabled=${!!dim} />`;
    // A single number (not a custom control) can be scrubbed by its label.
    const numeric = !customControl && f.count === 1 && !f.readOnly && ['int', 'uint', 'float'].includes(f.type);
    const scrub = numeric ? { value: row[f.name], integer: f.type !== 'float', min: f.type === 'uint' ? 0 : undefined, onInput: (v) => store.set(table, row.id, f.name, v) } : null;
    out.push(html`<${Field} label=${(label && label(f.name)) || f.label || f.name} tooltip=${f.tooltip} dim=${dim} scrub=${scrub}>${control}${extra ? extra(f.name) : null}<//>`);
  }
  return html`<div class="form">${out}</div>`;
}

// --- structure --------------------------------------------------------------------------------------------------------------

// A flat list drawn as a tree: items [{ key, label, meta?, depth?, dim?, title?, kind?, actions?: [{ label, title, onClick }] }].
// One selection; hovering reports the item (null when the mouse leaves).
export function Tree({ items, selected, onSelect, onHover, empty }) {
  if (!items.length) return html`<${Empty}>${empty || 'Nothing here.'}<//>`;
  return html`<div class="tree" onMouseLeave=${() => onHover && onHover(null)}>
    ${items.map((it) => html`<div key=${it.key} class=${cx('tree-row', it.key === selected && 'current', it.dim && 'dim', it.kind)}
        style=${'padding-left:' + (6 + (it.depth || 0) * 14) + 'px'} title=${it.title}
        onClick=${() => onSelect && onSelect(it.key)} onMouseEnter=${() => onHover && onHover(it.key)}>
      <span class="tree-label">${it.label}</span>
      ${it.meta ? html`<span class="tree-meta">${it.meta}</span>` : null}
      ${it.actions && it.actions.length ? html`<span class="tree-actions">${it.actions.map((a) => html`<button class="mini" title=${a.title}
        onClick=${(e) => { e.stopPropagation(); a.onClick(); }}>${a.label}</button>`)}</span>` : null}
    </div>`)}
  </div>`;
}

// A short status; the explanation in its tooltip. kind: ok, warn, bad, info.
export function Badge({ kind, title, children }) {
  return html`<span class=${cx('badge', kind || 'info')} title=${title}>${children}</span>`;
}

// A panel with a heading, badges and actions on its right.
export function Section({ title, badges, actions, children, className }) {
  return html`<section class=${cx('section', className)}>
    ${title || actions ? html`<div class="section-head"><h2>${title}</h2>${badges}<span class="spacer"></span>${actions}</div>` : null}
    ${children}
  </section>`;
}

export function Empty({ children }) {
  return html`<p class="empty">${children}</p>`;
}

export function Button({ onClick, title, kind, disabled, children }) {
  return html`<button class=${cx(kind)} title=${title} disabled=${disabled} onClick=${onClick}>${children}</button>`;
}

// --- the page's header ----------------------------------------------------------------------------------------------------

export const PAGES = [
  { href: 'index.html', label: 'Tables' },
  { href: 'particles.html', label: 'Particles' },
  { href: 'physics.html', label: 'Physics' },
  { href: 'gallery.html', label: 'Gallery' }
];

// The header every page has: the pages, a line of the page's own (`children`), save / undo / redo for the page's tables,
// the last error, the link to the client.
export function Toolbar({ store, page, children }) {
  const changed = store.changes();
  const s = store.state;
  return html`<header class="toolbar">
    <h1>SXC tools</h1>
    <nav>${PAGES.map((p) => html`<a href=${p.href + location.search} class=${p.href === page ? 'current' : ''}>${p.label}</a>`)}</nav>
    <span class="toolbar-own">${children}</span>
    <span class="spacer"></span>
    ${s.error ? html`<span class="error" title=${s.error}>${s.error.length > 80 ? s.error.slice(0, 80) + '…' : s.error}
      <button class="mini ghost" title="Dismiss" onClick=${() => { s.error = ''; store.changed(); }}>x</button></span>` : null}
    <button class="ghost" disabled=${!store.canUndo()} onClick=${store.undo} title="Undo the last edit (in the table edited last)">Undo</button>
    <button class="ghost" disabled=${!store.canRedo()} onClick=${store.redo} title="Redo">Redo</button>
    <button disabled=${!changed.length} onClick=${store.save} title=${changed.length ? 'Write ' + changed.join(', ') + ' to their files' : 'Nothing to save'}>
      Save${changed.length ? ' (' + changed.length + ')' : ''}</button>
    <${Badge} kind=${s.link ? 'ok' : 'bad'} title=${store.client.fake ? 'A stand-in client: nothing reaches the game' : s.link ? 'Connected to the client' : 'No client: retrying'}>
      ${store.client.fake ? 'fake client' : s.link ? 'live' : 'no client'}<//>
  </header>`;
}
