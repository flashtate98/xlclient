// The particles page on the stand-in client (particles.html?fake&model=f1&emitter=0; kb: web-ui): the five tables, a
// campfire near you with two emitters, the inputs. For layout work without the game; nothing reaches it.
const id = { name: 'ID', type: 'id' };
const FIRE = 'world\\generic\\passivedoodads\\campfire\\campfire01.m2';
const inputs = [
  { id: 1, name: 'Wind', min: 0, max: 1, wraps: false, local: true, tooltip: 'The wind\'s strength at the spot.', unit: '', group: 'Air', liquid: false },
  { id: 3, name: 'Time of day', min: 0, max: 24, wraps: true, local: false, tooltip: 'Hours on the sky\'s clock.', unit: 'h', group: 'Sky', liquid: false },
  { id: 6, name: 'Rain', min: 0, max: 1, wraps: false, local: true, tooltip: 'Rain\'s intensity where it falls.', unit: '', group: 'Weather', liquid: false },
  { id: 10, name: 'Air temperature', min: -30, max: 45, wraps: false, local: true, tooltip: 'degC, from the mod.', unit: 'degC', group: 'From the mod', liquid: false },
  { id: 20, name: 'Liquid depth', min: 0, max: 5, wraps: false, local: true, tooltip: 'yd below a liquid\'s surface.', unit: 'yd', group: 'Liquids', liquid: true }
];
const fields = [
  { id: 1, name: 'Off', values: 1, tooltip: '1: off.' }, { id: 2, name: 'Gravity', values: 1, tooltip: 'Down speed.' },
  { id: 5, name: 'Emission rate', values: 1, tooltip: 'Particles per second.' }, { id: 7, name: 'Lifespan', values: 1, tooltip: 'Seconds.' },
  { id: 9, name: 'Speed', values: 1, tooltip: 'Start speed.' }, { id: 22, name: 'Colour', values: 3, tooltip: 'RGB multiplier.' }
];
const emitter = (index, texture, own) => ({
  index, texture, bone: 2, live: 40, wind: 'static', role: 0, position: [0, 0, 0],
  now: own, own, nowAll: { 22: [1, 0.8, 0.6] }, ownAll: { 22: [1, 1, 1] },
  inputs: { 1: 0.35, 3: 21.5, 6: 0.6, 10: 12, 20: 0 }, place: { object: true, interior: false, underwaterMap: false, liquid: false, category: 0, liquidType: 0, surface: 0 }
});

export function fakeParticles() {
  return {
    tables: {
      ParticleOverrides: {
        fields: [id, { name: 'Model', type: 'path' }, { name: 'Emitter', type: 'int' }, { name: 'Field', type: 'uint' }, { name: 'Value', type: 'float', count: 4 },
          { name: 'Flags', type: 'flags', bits: [{ value: 1, name: 'off' }] }, { name: 'Kind', type: 'uint' }, { name: 'Curve', type: 'reference', target: 'Curves', display: 'Name' },
          { name: 'Role', type: 'reference', target: 'ParticleRoles', display: 'Name' }],
        rows: [[1, FIRE, 0, 5, [12, 0, 0, 0], 0, 0, 0, 0], [2, FIRE, 0, 5, [1, 0, 0, 0], 0, 4, 1, 0], [3, '', 0, 7, [1.5, 0, 0, 0], 0, 1, 0, 1], [4, '', 0, 1, [1, 0, 0, 0], 0, 4, 2, 1]]
      },
      ParticleRoles: { fields: [id, { name: 'Name', type: 'string' }], rows: [[1, 'Smoke Wind']] },
      ParticleEmitterRoles: { fields: [id, { name: 'Model', type: 'path' }, { name: 'Emitter', type: 'int' }, { name: 'Role', type: 'reference', target: 'ParticleRoles', display: 'Name' }], rows: [[1, FIRE, 1, 1]] },
      Curves: {
        fields: [id, { name: 'Name', type: 'string' }, { name: 'Input', type: 'uint' }, { name: 'Liquid', type: 'uint' }],
        rows: [[1, 'fade in rain', 6, 0], [2, 'only at night', 3, 0], [3, 'wind gusts', 1, 0]]
      },
      CurveKeys: {
        fields: [id, { name: 'Curve', type: 'reference', target: 'Curves', display: 'Name' }, { name: 'At', type: 'float' }, { name: 'Factor', type: 'float' }, { name: 'Ease', type: 'uint' }],
        rows: [[1, 1, 0, 1, 0], [2, 1, 0.8, 0.1, 1], [3, 2, 6, 1, 2], [4, 2, 20, 0, 2], [5, 3, 0, 1, 0], [6, 3, 1, 2.6, 1]]
      }
    },
    readouts: {
      'particles.schema': () => ({ fields, inputs }),
      'curves.inputs': () => ({ inputs, liquids: [{ id: 0, name: 'all water', categories: [0, 1, 3] }, { id: 1, name: 'any', categories: [0, 1, 2, 3] }], provider: true }),
      'particles.models': () => ({ inWorld: true, selected: { model: '', emitter: -1 }, models: [
        { id: 'f1', name: 'campfire01.m2', key: FIRE, distance: 3.1, emitters: 2, lines: 2 },
        { id: 'g2', name: 'brazier02.m2', key: 'world\\generic\\brazier02.m2', distance: 11.4, emitters: 1, lines: 0 }] }),
      'particles.emitters': (arg) => (arg !== 'f1' ? { error: 'the model is gone (out of range, or unloaded)' } : {
        id: 'f1', name: 'campfire01.m2', key: FIRE,
        emitters: [emitter(0, 'spells\\fire_smoke.blp', { 1: 0, 2: 0.4, 5: 8, 7: 2.2, 9: 1.1, 22: 1 }), emitter(1, 'spells\\ember.blp', { 1: 0, 2: 1, 5: 20, 7: 0.8, 9: 3, 22: 1 })] }),
      'player': () => ({ inWorld: true, zone: 'Elwynn Forest', subzone: 'Goldshire' })
    },
    commands: { 'particles.select': () => ({ ok: true }) }
  };
}
