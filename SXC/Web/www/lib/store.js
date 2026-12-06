// The page's one store (kb: web-ui): everything a page knows lives here - the tables it uses, the readouts it polls,
// its own state (selection, toggles) - and nothing else holds data. Views are drawn from it on every change.
//
// Edits go to the client: set() updates the row here at once (typing feels instant) and sends it; the client's change
// event comes back, the table is read again and confirms or corrects it. Rows changed elsewhere (ImGui, another tab,
// undo) arrive the same way. The client's events say which tables changed, not which rows: a changed table is read
// again whole (the tables are small).

export function createStore(client, options) {
  const o = options || {};
  const state = {
    link: false,          // the client is there
    error: '',            // the last thing that went wrong (shown in the toolbar)
    tables: {},           // name -> { name, fields, rows: [row objects, .id], generation, changes, undo, redo }
    readouts: {},         // key -> the readout's last reply ({ error } when it failed)
    ui: { ...(o.ui || {}) }
  };
  const listeners = new Set();
  const names = [...(o.tables || [])];
  let lastTable = names[0] || '';
  let scheduled = false;

  // --- change notification (batched: one redraw per frame) -----------------------------------------------------------

  const later = typeof requestAnimationFrame === 'function' ? requestAnimationFrame : (f) => setTimeout(f, 0);
  function changed() {
    if (scheduled) return;
    scheduled = true;
    later(() => { scheduled = false; for (const f of [...listeners]) f(state); });
  }
  function subscribe(f) { listeners.add(f); return () => listeners.delete(f); }
  function fail(e) { state.error = e && e.message ? e.message : String(e); changed(); }

  // --- tables ---------------------------------------------------------------------------------------------------------

  const loading = new Map();   // name -> a promise; asked again while loading: once more after it

  function toTable(d) {
    const idField = (d.fields.find((f) => f.type === 'id') || d.fields[0]).name;
    const rows = d.rows.map((r) => { const row = {}; d.fields.forEach((f, i) => { row[f.name] = r[i]; }); row.id = row[idField]; return row; });
    return { name: d.name, fields: d.fields, rows, generation: d.generation, changes: d.changes, undo: d.undo, redo: d.redo, description: d.description };
  }

  function load(name) {
    if (loading.has(name)) { loading.get(name).again = true; return loading.get(name).promise; }
    const entry = { again: false };
    entry.promise = (async () => {
      try {
        do {
          entry.again = false;
          state.tables[name] = toTable(await client.get('/api/table', { name }));
          changed();
        } while (entry.again);
      } catch (e) { fail(e); } finally { loading.delete(name); }
    })();
    loading.set(name, entry);
    return entry.promise;
  }

  function table(name) { return state.tables[name] || null; }
  function rows(name) { const t = state.tables[name]; return t ? t.rows : []; }
  function row(name, id) { return rows(name).find((r) => r.id === id) || null; }
  function field(name, fieldName) { const t = state.tables[name]; return t ? t.fields.find((f) => f.name === fieldName) || null : null; }

  function setLocal(name, id, fieldName, value, element) {
    const r = row(name, id);
    const f = field(name, fieldName);
    if (!r || !f) return;
    const v = f.type === 'string' || f.type === 'text' || f.type === 'path' ? String(value) : Number(value);
    if (Array.isArray(r[fieldName])) r[fieldName][element || 0] = v; else r[fieldName] = v;
  }

  function send(name, id, fieldName, value, element) {
    return client.post('/api/table/set', { name, id, field: fieldName, element: element || 0, value }).catch((e) => { fail(e); load(name); });
  }

  // At most one send per 33 ms per field, always the last value (a dragged number, typing).
  const throttles = new Map();
  function throttled(key, fn) {
    let t = throttles.get(key);
    if (!t) {
      t = { timer: null, pending: null, last: 0 };
      throttles.set(key, t);
    }
    t.pending = fn;
    if (t.timer) return;
    t.timer = setTimeout(() => { t.timer = null; t.last = Date.now(); const f = t.pending; t.pending = null; f(); }, Math.max(0, t.last + 33 - Date.now()));
  }

  // --- the page's undo history: one entry per action, undone as it was done ---------------------------------------------
  // The client keeps an undo step per table; an action of the page may touch several tables (a bone and its rule) as
  // one step each (a batch). Undo takes back the last action's steps in every table it touched. Quick edits of one
  // table join one entry, as the client joins them (600 ms).
  const history = [], future = [];
  function record(tables, kind) {
    const now = Date.now();
    const last = history[history.length - 1];
    const one = tables.length === 1 ? tables[0] : null;
    if (kind === 'set' && last && last.kind === 'set' && last.tables.length === 1 && last.tables[0] === one && now - last.at < 600) last.at = now;
    else history.push({ tables: [...new Set(tables)], kind, at: now });
    if (history.length > 100) history.shift();
    future.length = 0;
    lastTable = tables[tables.length - 1];
  }

  // One field (one element of a vector) of a row.
  function set(name, id, fieldName, value, element) {
    record([name], 'set');
    setLocal(name, id, fieldName, value, element);
    changed();
    throttled(name + '/' + id + '/' + fieldName + '/' + (element || 0), () => send(name, id, fieldName, value, element));
  }

  // --- batches: several edits, one request, one undo step per table ------------------------------------------------------

  // ops: ['add', table, ref] | ['set', table, id | '@ref', field, element, value] | ['setref', table, id | '@ref', field,
  // element, ref] | ['remove', table, id | '@ref']. Resolves to { ref: id } for the rows added.
  async function batch(ops) {
    if (!ops.length) return {};
    const tables = [...new Set(ops.map((o) => o[1]))];
    record(tables, 'batch');
    try {
      const r = await client.post('/api/batch', { ops: ops.map((o) => o.map((x) => encodeURIComponent(String(x))).join('\t')).join('\n') });
      return r.ids || {};
    } catch (e) { fail(e); throw e; } finally { await Promise.all(tables.map(load)); }
  }

  // The lines that add a row with its values: an array sets each element, { ref } sets another new row's id.
  function addOps(name, ref, values) {
    const ops = [['add', name, ref]];
    for (const [f, v] of Object.entries(values || {})) {
      if (v && typeof v === 'object' && !Array.isArray(v) && v.ref) ops.push(['setref', name, '@' + ref, f, 0, v.ref]);
      else if (Array.isArray(v)) v.forEach((x, e) => ops.push(['set', name, '@' + ref, f, e, x]));
      else ops.push(['set', name, '@' + ref, f, 0, v]);
    }
    return ops;
  }

  // Several fields of a row at once (an array value sets each element): one step.
  async function setMany(name, id, values) {
    const ops = [];
    for (const [f, v] of Object.entries(values)) {
      if (Array.isArray(v)) v.forEach((x, e) => { setLocal(name, id, f, x, e); ops.push(['set', name, id, f, e, x]); });
      else { setLocal(name, id, f, v, 0); ops.push(['set', name, id, f, 0, v]); }
    }
    changed();
    await batch(ops);
  }

  // A new row with its values; its id.
  async function add(name, values) {
    return (await batch(addOps(name, 'row', values))).row;
  }

  // Several new rows at once, which may name each other ({ ref: 'name' }): [{ table, ref, values }]; { ref: id }.
  const addMany = (list, more) => batch([...list.flatMap((x) => addOps(x.table, x.ref, x.values)), ...(more || [])]);

  async function remove(name, id) {
    const t = state.tables[name];
    if (t) { t.rows = t.rows.filter((r) => r.id !== id); changed(); }
    await batch([['remove', name, id]]).catch(() => {});
  }

  // Undo and redo the page's last action (the table edited last when the history is empty: an edit made elsewhere).
  async function undo() {
    const e = history.pop();
    if (!e) return client.post('/api/table/undo', { name: lastTable }).catch(fail);
    for (const n of [...e.tables].reverse()) await client.post('/api/table/undo', { name: n }).catch(fail);
    future.push(e);
    changed();
  }
  async function redo() {
    const e = future.pop();
    if (!e) return client.post('/api/table/redo', { name: lastTable }).catch(fail);
    for (const n of e.tables) await client.post('/api/table/redo', { name: n }).catch(fail);
    history.push(e);
    changed();
  }
  async function save() {
    for (const n of names) {
      if (state.tables[n] && state.tables[n].changes) await client.post('/api/table/save', { name: n }).catch(fail);
    }
  }
  const changes = () => names.filter((n) => state.tables[n] && state.tables[n].changes);
  const canUndo = () => history.length > 0 || !!(state.tables[lastTable] && state.tables[lastTable].undo);
  const canRedo = () => future.length > 0 || !!(state.tables[lastTable] && state.tables[lastTable].redo);

  // --- readouts and commands ----------------------------------------------------------------------------------------------

  // Every `ms`, the readout `name` with arg() into readouts[key]; arg() returning null skips (and clears it).
  function poll(key, name, arg, ms) {
    let busy = false;
    const tick = async () => {
      const a = typeof arg === 'function' ? arg() : arg;
      if (a === null || a === undefined) { if (state.readouts[key]) { delete state.readouts[key]; changed(); } return; }
      if (busy) return;
      busy = true;
      try { state.readouts[key] = await client.get('/api/readout', { name, arg: a }); } catch (e) { state.readouts[key] = { error: e.message }; }
      busy = false;
      changed();
    };
    tick();
    const timer = setInterval(tick, ms);
    return { now: tick, stop: () => clearInterval(timer) };
  }

  const readout = (name, arg) => client.get('/api/readout', { name, arg: arg || '' });
  const command = (name, arg) => client.post('/api/command', { name, arg: arg || '' }).catch((e) => { fail(e); return { error: e.message }; });

  // --- the page's own state -------------------------------------------------------------------------------------------------

  function setUi(patch) { Object.assign(state.ui, patch); changed(); }

  // A table to follow from now on (a page that opens tables as it goes: the Data view, a reference's target).
  function watch(name) {
    if (!names.includes(name)) names.push(name);
    return state.tables[name] ? Promise.resolve() : load(name);
  }

  // Every table the client has (name, rows, changes, description...): /api/tables, then kept by the events.
  async function loadTableList() {
    try { state.tableList = await client.get('/api/tables'); changed(); } catch (e) { fail(e); }
  }

  // --- start ----------------------------------------------------------------------------------------------------------------

  async function start() {
    client.connect({
      link: (up) => { if (state.link !== up) { state.link = up; changed(); if (up) for (const n of names) load(n); } },
      tables: (events) => {
        if (state.tableList) {
          if (Object.keys(events).length > state.tableList.length) loadTableList();
          for (const t of state.tableList) if (events[t.name]) Object.assign(t, events[t.name]);
          changed();
        }
        for (const n of names) {
          const e = events[n];
          const t = state.tables[n];
          if (!e || !t) continue;
          if (e.generation !== t.generation) load(n);
          else if (e.changes !== t.changes || e.undo !== t.undo || e.redo !== t.redo) { Object.assign(t, { changes: e.changes, undo: e.undo, redo: e.redo }); changed(); }
        }
      }
    });
    await Promise.all(names.map(load));
  }

  return {
    state, subscribe, changed, fail, start,
    load, watch, loadTableList, table, rows, row, field, set, setMany, add, addMany, batch, remove, undo, redo, save, changes, canUndo, canRedo,
    poll, readout, command, setUi,
    // An action the client did to tables itself (a command that adds rows): into the history, so Undo takes it back.
    recordAction: (tables) => record(tables, 'batch'),
    client
  };
}
