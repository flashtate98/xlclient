// node --test SXC/Web/www/lib/ - the store against the stand-in client (kb: web-ui).
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { createStore } from './store.js';
import { fakeClient } from './fake.js';

const tick = (ms) => new Promise((resolve) => setTimeout(resolve, ms || 60));

function setup() {
  const client = fakeClient({
    tables: {
      Bones: {
        fields: [{ name: 'ID', type: 'id' }, { name: 'Name', type: 'string' }, { name: 'Pivot', type: 'float', count: 3 }, { name: 'Mode', type: 'enum' }],
        rows: [[1, 'Lamp', [0, 0, 1], 0]]
      },
      Rules: {
        fields: [{ name: 'ID', type: 'id' }, { name: 'Bone', type: 'reference', target: 'Bones' }, { name: 'Radius', type: 'float' }],
        rows: []
      }
    },
    readouts: { 'models': (arg) => ({ models: [arg] }) },
    commands: { 'show': (arg) => ({ ok: true, arg }) }
  });
  const store = createStore(client, { tables: ['Bones', 'Rules'], ui: { selected: 0 } });
  return { client, store };
}

test('loads its tables as row objects with ids', async () => {
  const { store } = setup();
  await store.start();
  assert.equal(store.rows('Bones').length, 1);
  assert.equal(store.row('Bones', 1).Name, 'Lamp');
  assert.deepEqual(store.row('Bones', 1).Pivot, [0, 0, 1]);
});

test('set changes the row at once and reaches the client', async () => {
  const { store, client } = setup();
  await store.start();
  store.set('Bones', 1, 'Name', 'Lantern');
  assert.equal(store.row('Bones', 1).Name, 'Lantern');
  store.set('Bones', 1, 'Pivot', 2.5, 2);
  assert.equal(store.row('Bones', 1).Pivot[2], 2.5);
  await tick();
  assert.equal(client.tables.Bones.rows[0][1], 'Lantern');
  assert.equal(client.tables.Bones.rows[0][2][2], 2.5);
});

test('changes made elsewhere arrive through the events', async () => {
  const { store, client } = setup();
  await store.start();
  await client.post('/api/table/set', { name: 'Bones', id: 1, field: 'Mode', value: 2 });
  await tick();
  assert.equal(store.row('Bones', 1).Mode, 2);
});

test('add returns the id with its values set; remove takes it away', async () => {
  const { store } = setup();
  await store.start();
  const id = await store.add('Bones', { Name: 'Hook', Pivot: [1, 2, 3] });
  assert.equal(store.row('Bones', id).Name, 'Hook');
  assert.deepEqual(store.row('Bones', id).Pivot, [1, 2, 3]);
  await store.remove('Bones', id);
  assert.equal(store.row('Bones', id), null);
  await tick();
  assert.equal(store.row('Bones', id), null);
});

test('undo restores the edited table; save clears its changes', async () => {
  const { store } = setup();
  await store.start();
  store.set('Bones', 1, 'Name', 'Lantern');
  await tick();
  assert.deepEqual(store.changes(), ['Bones']);
  assert.ok(store.canUndo());
  await store.undo();
  await tick();
  assert.equal(store.row('Bones', 1).Name, 'Lamp');
  await store.save();
  await tick();
  assert.deepEqual(store.changes(), []);
});

test('an action over two tables undoes and redoes as one', async () => {
  const { store } = setup();
  await store.start();
  const ids = await store.addMany([{ table: 'Bones', ref: 'b', values: { Name: 'Hook', Pivot: [1, 2, 3] } }, { table: 'Rules', ref: 'r', values: { Bone: { ref: 'b' }, Radius: 0.2 } }]);
  assert.equal(store.row('Rules', ids.r).Bone, ids.b);
  assert.deepEqual(store.row('Bones', ids.b).Pivot, [1, 2, 3]);
  await store.undo();
  await tick();
  assert.equal(store.row('Bones', ids.b), null);
  assert.equal(store.row('Rules', ids.r), null);
  assert.equal(store.row('Bones', 1).Name, 'Lamp');
  await store.redo();
  await tick();
  assert.equal(store.row('Bones', ids.b).Name, 'Hook');
  assert.equal(store.row('Rules', ids.r).Bone, ids.b);
});

test('setMany is one step', async () => {
  const { store } = setup();
  await store.start();
  await store.setMany('Bones', 1, { Name: 'Lantern', Mode: 2, Pivot: [5, 5, 5] });
  await store.undo();
  await tick();
  assert.equal(store.row('Bones', 1).Name, 'Lamp');
  assert.deepEqual(store.row('Bones', 1).Pivot, [0, 0, 1]);
});

test('subscribers hear one batched change per burst', async () => {
  const { store } = setup();
  await store.start();
  await tick();
  let calls = 0;
  store.subscribe(() => calls++);
  store.setUi({ selected: 1 });
  store.setUi({ selected: 2 });
  store.setUi({ selected: 3 });
  await tick(10);
  assert.equal(calls, 1);
  assert.equal(store.state.ui.selected, 3);
});

test('readouts poll into the store; commands answer; errors are kept, not thrown', async () => {
  const { store } = setup();
  const p = store.poll('m', 'models', () => 'near', 1000);
  await tick();
  assert.deepEqual(store.state.readouts.m, { models: ['near'] });
  p.stop();
  assert.deepEqual(await store.command('show', 'x'), { ok: true, arg: 'x' });
  const bad = await store.command('nope', '');
  assert.ok(bad.error);
  assert.match(store.state.error, /no command/);
});
