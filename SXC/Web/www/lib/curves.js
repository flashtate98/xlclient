// Curves for every page that uses them (kb: web-ui, world-conditions): a curve reads one input from the world (wind,
// time of day, weather, liquids, the mod's temperatures...) and turns it into a factor by its keys. Two shared tables,
// Curves and CurveKeys; the inputs come from the client (readout curves.inputs). Particles use them first; lights,
// glows and sounds will.
//
//   loadCurveInputs(store)   once per page: the inputs into store.state.readouts.curveInputs
//   <CurveList  store now selected onSelect onNew />        the curves, compact: name, a small graph, the factor now
//   <CurveEditor store curveId now uses onDelete />          one curve: name, input, liquid filter, the graph, the keys
//
// `now` is where the page reads the inputs: { inputs: { id: value }, place?, where? } (an emitter's readout, curves.at
// at a light...), or null - then no yellow marker.
import { html, useState, useRef } from './preact.js';
import { Select, TextInput, NumberInput, Button, Badge, Empty, fmt, cx } from './ui.js';

export const EASES = [{ value: 0, label: 'linear' }, { value: 1, label: 'ease' }, { value: 2, label: 'step' }];

export async function loadCurveInputs(store) {
  try { store.state.readouts.curveInputs = await store.readout('curves.inputs'); } catch (e) { store.state.readouts.curveInputs = { inputs: [], liquids: [], error: e.message }; }
  store.changed();
}

const schemaOf = (store) => store.state.readouts.curveInputs || { inputs: [], liquids: [] };
export const inputInfo = (store, id) => schemaOf(store).inputs.find((i) => i.id === id) || null;
export const curveRow = (store, id) => store.row('Curves', id);
export const curveName = (store, id) => { const c = curveRow(store, id); return c ? c.Name || '#' + id : '(missing curve)'; };

export function keysOf(store, curveId) {
  return store.rows('CurveKeys').filter((k) => k.Curve === curveId && isFinite(k.At) && isFinite(k.Factor)).sort((a, b) => a.At - b.At || a.id - b.id);
}

// --- evaluating (as the client does: SXC/Conditions/Curves) ------------------------------------------------------------------

function segment(a, bAt, bFactor, x) {
  const span = bAt - a.At;
  let t = span > 0 ? (x - a.At) / span : 1;
  t = Math.min(1, Math.max(0, t));
  if (a.Ease === 2) t = t < 1 ? 0 : 1; else if (a.Ease === 1) t = t * t * (3 - 2 * t);
  return a.Factor + (bFactor - a.Factor) * t;
}

// The factor at x: holds the end values outside the keys; a wrapping input (time of day, season) runs on to the first.
export function evaluate(keys, info, x) {
  if (!keys.length) return 1;
  if (keys.length === 1) return keys[0].Factor;
  if (info && info.wraps) {
    const period = info.max - info.min;
    for (let i = 0; i + 1 < keys.length; i++) if (x >= keys[i].At && x <= keys[i + 1].At) return segment(keys[i], keys[i + 1].At, keys[i + 1].Factor, x);
    return segment(keys[keys.length - 1], keys[0].At + period, keys[0].Factor, x < keys[0].At ? x + period : x);
  }
  if (x <= keys[0].At) return keys[0].Factor;
  if (x >= keys[keys.length - 1].At) return keys[keys.length - 1].Factor;
  for (let i = 0; i + 1 < keys.length; i++) if (x <= keys[i + 1].At) return segment(keys[i], keys[i + 1].At, keys[i + 1].Factor, x);
  return 1;
}

// What curve `c` reads now: liquid inputs come unfiltered, the curve's filter is applied by the place's liquid category.
export function inputNow(store, c, now) {
  if (!c || !now || !now.inputs) return undefined;
  const v = now.inputs[c.Input];
  const info = inputInfo(store, c.Input);
  if (v === undefined || !info || !info.liquid) return v;
  const filter = schemaOf(store).liquids.find((l) => l.id === (c.Liquid || 0));
  return filter && now.place && filter.categories.includes(now.place.category) ? v : 0;
}

// The curve's factor now ({ factor, x, text }), or null when the page has no reading.
export function factorNow(store, curveId, now) {
  const c = curveRow(store, curveId);
  const x = inputNow(store, c, now);
  if (x === undefined) return null;
  return { factor: evaluate(keysOf(store, curveId), inputInfo(store, c.Input), x), x, text: inputText(inputInfo(store, c.Input), x) };
}

function hours(t) { const h = Math.floor(t) % 24; const m = Math.round((t - Math.floor(t)) * 60) % 60; return String(h).padStart(2, '0') + ':' + String(m).padStart(2, '0'); }
export function valueText(info, v) {
  if (v === undefined || v === null) return '-';
  if (!info) return fmt(v, 2);
  if (info.unit === 'h') return hours(v);
  return fmt(v, 2) + (info.unit ? ' ' + info.unit : '');
}
export function inputText(info, v) { return (info ? info.name.toLowerCase() : '?') + ' ' + valueText(info, v); }

// --- the graph ----------------------------------------------------------------------------------------------------------------

const RANGE = (info) => (info && info.max > info.min ? info : { min: 0, max: 1 });

// The curve over its input's range, its keys, and (yellow) where the input is now. Keys drag (at and factor at once);
// a double click adds a key on the curve there. `small`: the list's preview, no axes, no keys.
export function CurveGraph({ keys, info, x, small, onMove, onAdd, hot, onHot }) {
  const svg = useRef(null);
  const [drag, setDrag] = useState(null);
  const range = RANGE(info);
  const top = Math.max(2, Math.ceil(Math.max(0, ...keys.map((k) => k.Factor)) * 2) / 2);   // grows past x2 when a key does
  const W = small ? 64 : 520, H = small ? 18 : 190;
  const L = small ? 1 : 34, R = small ? W - 1 : 508, T = small ? 2 : 22, B = small ? H - 2 : 162;
  const px = (v) => L + (v - range.min) / (range.max - range.min) * (R - L);
  const py = (f) => B - Math.min(top, Math.max(0, f)) / top * (B - T);
  const steps = small ? 40 : 160;
  let d = '';
  for (let i = 0; i <= steps; i++) { const v = range.min + (range.max - range.min) * i / steps; d += (i ? 'L' : 'M') + px(v).toFixed(1) + ' ' + py(evaluate(keys, info, v)).toFixed(1) + ' '; }
  const shown = x !== undefined && x !== null;
  const mx = shown ? px(Math.min(range.max, Math.max(range.min, x))) : 0;
  const my = shown ? py(evaluate(keys, info, x)) : 0;

  // Screen point -> (input, factor), clamped to the graph.
  const toValue = (e) => {
    const m = svg.current.getScreenCTM();
    if (!m) return null;
    const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(m.inverse());
    const at = range.min + (Math.min(R, Math.max(L, p.x)) - L) / (R - L) * (range.max - range.min);
    const factor = (B - Math.min(B, Math.max(T, p.y))) / (B - T) * top;
    return { at: Number(at.toFixed(3)), factor: Number(factor.toFixed(3)) };
  };

  if (small) {
    return html`<svg class="curve-mini" viewBox=${'0 0 ' + W + ' ' + H} aria-hidden="true">
      <line x1=${L} x2=${R} y1=${py(1)} y2=${py(1)} class="curve-one" />
      <path d=${d} class="curve-line" />
      ${shown ? html`<circle cx=${mx} cy=${my} r="2.5" class="curve-now" />` : null}
    </svg>`;
  }

  return html`<svg ref=${svg} class=${cx('curve-graph', drag && 'dragging')} viewBox=${'0 0 ' + W + ' ' + H} role="img" aria-label="The curve: factor over its input"
      onDblClick=${(e) => { if (onAdd && e.target.tagName !== 'circle') { const v = toValue(e); if (v) onAdd(v.at, evaluate(keys, info, v.at)); } }}
      onPointerMove=${(e) => { if (drag && onMove) { const v = toValue(e); if (v) onMove(drag, v.at, v.factor); } }}
      onPointerUp=${() => setDrag(null)} onLostPointerCapture=${() => setDrag(null)}>
    <line x1=${L} x2=${R} y1=${py(1)} y2=${py(1)} class="curve-one" />
    <line x1=${L} x2=${R} y1=${B} y2=${B} class="curve-axis" />
    <text x="6" y=${T + 4}>×${fmt(top, 1)}</text><text x="6" y=${py(1) + 4}>×1</text><text x="6" y=${B + 4}>×0</text>
    <text x=${L} y=${H - 8}>${valueText(info, range.min)}</text><text x=${R} y=${H - 8} text-anchor="end">${valueText(info, range.max)}</text>
    <path d=${d} class="curve-line" />
    ${shown ? html`<line x1=${mx} x2=${mx} y1=${T - 4} y2=${B} class="curve-now-line" /><circle cx=${mx} cy=${my} r="4" class="curve-now" />` : null}
    ${keys.map((k) => html`<circle key=${k.id} cx=${px(k.At)} cy=${py(k.Factor)} r=${hot === k.id ? 7 : 5} class=${cx('curve-key', hot === k.id && 'hot')}
      onPointerDown=${(e) => { e.preventDefault(); svg.current.setPointerCapture(e.pointerId); setDrag(k.id); }}
      onPointerEnter=${() => onHot && onHot(k.id)} onPointerLeave=${() => onHot && onHot(null)}>
      <title>${valueText(info, k.At)} → ×${fmt(k.Factor, 3)} (drag to move)</title></circle>`)}
  </svg>`;
}

// --- the list -------------------------------------------------------------------------------------------------------------

// Every curve, one line each: its name, a small graph with where it is now, its factor now. A search once there are many.
export function CurveList({ store, now, selected, onSelect, onNew, uses }) {
  const [query, setQuery] = useState('');
  const curves = store.rows('Curves');
  const q = query.trim().toLowerCase();
  const shownCurves = q ? curves.filter((c) => (c.Name || '#' + c.id).toLowerCase().includes(q) || (inputInfo(store, c.Input) || { name: '' }).name.toLowerCase().includes(q)) : curves;
  return html`<div class="curve-list">
    ${curves.length > 8 || onNew ? html`<div class="row">
      ${curves.length > 8 ? html`<${TextInput} value=${query} onInput=${setQuery} placeholder="find a curve or input…" />` : null}
      <span class="spacer"></span>
      ${onNew ? html`<${Button} kind="ghost" onClick=${onNew}>+ new curve<//>` : null}
    </div>` : null}
    ${curves.length ? null : html`<${Empty}>No curves yet.<//>`}
    <div class="tree">
      ${shownCurves.map((c) => {
        const info = inputInfo(store, c.Input);
        const f = factorNow(store, c.id, now);
        const n = uses ? uses(c.id) : null;
        return html`<div key=${c.id} class=${cx('tree-row', 'curve-row', c.id === selected && 'current')} onClick=${() => onSelect(c.id)}
            title=${(info ? 'Reads ' + info.name.toLowerCase() : '') + (n !== null ? ' · used by ' + n + (n === 1 ? ' line' : ' lines') : '')}>
          <span class="tree-label">${c.Name || '#' + c.id}</span>
          <span class="tree-meta">${info ? info.name.toLowerCase() : '?'}</span>
          <${CurveGraph} small keys=${keysOf(store, c.id)} info=${info} x=${f ? f.x : undefined} />
          <span class="curve-factor">${f ? '×' + fmt(f.factor, 2) : ''}</span>
        </div>`;
      })}
    </div>
  </div>`;
}

// --- the editor -------------------------------------------------------------------------------------------------------------

export function CurveEditor({ store, curveId, now, uses, onDelete }) {
  const [hot, setHot] = useState(null);
  const c = curveRow(store, curveId);
  if (!c) return html`<${Empty}>Pick a curve.<//>`;
  const schema = schemaOf(store);
  const info = inputInfo(store, c.Input) || { min: 0, max: 1, wraps: false, name: '?', unit: '' };
  const keys = keysOf(store, c.id);
  const x = inputNow(store, c, now);
  const n = uses || 0;
  const inputOptions = schema.inputs.map((i) => ({ value: i.id, label: i.name + (i.unit && i.unit !== 'h' ? ' (' + i.unit + ')' : ''), group: i.group || 'Inputs', title: i.tooltip,
    disabled: false }));
  const addKey = (at, factor) => store.add('CurveKeys', { Curve: c.id, At: Number(at.toFixed(3)), Factor: Number(factor.toFixed(3)), Ease: 0 });
  const where = now && now.where ? ' - ' + now.where : '';
  return html`<div class="curve-editor">
    <div class="row">
      <label class="row">Name <${TextInput} value=${c.Name} onInput=${(v) => store.set('Curves', c.id, 'Name', v)} /></label>
      <label class="row">Input <${Select} value=${c.Input} options=${inputOptions} onChange=${(v) => store.set('Curves', c.id, 'Input', Number(v))} /></label>
      ${info.liquid ? html`<label class="row" title="Which liquids count (LiquidType's Type)">Liquid <${Select} value=${c.Liquid || 0}
        options=${schema.liquids.map((l) => ({ value: l.id, label: l.name }))} onChange=${(v) => store.set('Curves', c.id, 'Liquid', Number(v))} /></label>` : null}
      <span class="spacer"></span>
      <${Badge}>${n ? 'used by ' + n + (n === 1 ? ' line' : ' lines') : 'unused'}<//>
      ${onDelete ? html`<${Button} kind="danger" disabled=${n > 0} title=${n ? 'In use: take it off its lines first' : 'Delete it and its keys'} onClick=${onDelete}>Delete<//>` : null}
    </div>
    ${info.tooltip ? html`<p class="hint">${info.tooltip}${!schema.provider && info.group && /mod/i.test(info.group) ? ' (no mod provides it now: it reads a neutral value)' : ''}</p>` : null}
    <${CurveGraph} keys=${keys} info=${info} x=${x} hot=${hot} onHot=${setHot}
      onMove=${(id, at, factor) => { store.set('CurveKeys', id, 'At', at); store.set('CurveKeys', id, 'Factor', factor); }}
      onAdd=${addKey} />
    <p class="hint">${x === undefined ? 'Select something that reads it to see where the input is now.'
      : 'Now: ' + inputText(info, x) + ' gives ×' + fmt(evaluate(keys, info, x), 2) + ' (yellow' + (info.local ? ', where the selection is' : '') + ')' + where + '.'}${' '}Drag a key; double-click the graph to add one.</p>
    <div class="curve-keys">
      <div class="curve-key-row head"><span>at (${info.name.toLowerCase()})</span><span>factor</span><span>to the next</span><span></span></div>
      ${keys.map((k) => html`<div key=${k.id} class=${cx('curve-key-row', hot === k.id && 'hot')} onMouseEnter=${() => setHot(k.id)} onMouseLeave=${() => setHot(null)}>
        <${NumberInput} value=${k.At} step=${(info.max - info.min) / 100 || 0.01} onInput=${(v) => store.set('CurveKeys', k.id, 'At', v)} />
        <${NumberInput} value=${k.Factor} step=${0.05} onInput=${(v) => store.set('CurveKeys', k.id, 'Factor', v)} />
        <${Select} value=${k.Ease} options=${EASES} onChange=${(v) => store.set('CurveKeys', k.id, 'Ease', Number(v))} />
        <button class="mini ghost" title="Remove the key" onClick=${() => store.remove('CurveKeys', k.id)}>x</button>
      </div>`)}
    </div>
    <div class="row"><${Button} kind="ghost" onClick=${() => { const last = keys.length ? keys[keys.length - 1].At : info.min; addKey(Math.min(info.max, last + (info.max - info.min) / 10), 1); }}>+ key<//></div>
    <p class="hint">Before the first key and after the last, the curve holds the end factor.${info.wraps ? ' This input wraps: after the last key it runs on to the first.' : ''}</p>
  </div>`;
}

// A new curve with two flat keys over its input's range; its id.
export async function newCurve(store, input) {
  const id = await store.add('Curves', { Name: 'curve ' + (store.rows('Curves').length + 1), Input: input || 6 });
  const info = inputInfo(store, input || 6) || { min: 0, max: 1 };
  await store.add('CurveKeys', { Curve: id, At: info.min, Factor: 1, Ease: 0 });
  await store.add('CurveKeys', { Curve: id, At: info.max, Factor: 1, Ease: 0 });
  return id;
}

// Deletes a curve and its keys (callers check it's unused).
export async function deleteCurve(store, id) {
  for (const k of store.rows('CurveKeys').filter((k) => k.Curve === id)) await store.remove('CurveKeys', k.id);
  await store.remove('Curves', id);
}
