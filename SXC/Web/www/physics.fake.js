// The physics page on the stand-in client (physics.html?fake; kb: web-ui): the four tables with their schemas as the
// client sends them (trimmed), a hanging lamp near you, its islands. For layout work and checking the page without the
// game; nothing reaches it.
const id = { name: 'ID', type: 'id' };
const v3 = (name, group, tooltip) => ({ name, type: 'float', count: 3, vector: true, group, tooltip });
const flags = { name: 'Flags', type: 'flags', bits: [{ value: 1, name: 'disabled (kept, not applied)' }] };
const comment = { name: 'Comment', type: 'text', tooltip: 'Free text for the editor; never read.' };
const LAMP = 'world\\expansion06\\doodads\\nightelf\\7ne_druid_hanginglamp04.m2';

export function fakePhysics() {
  return {
    tables: {
      ModelBones: {
        fields: [id, { name: 'Name', type: 'string', group: 'Bone' }, { name: 'Model', type: 'path', group: 'Bone' },
          { name: 'ParentBone', type: 'int', group: 'Bone', tooltip: 'The file\'s bone it hangs from.' },
          { name: 'ParentNew', type: 'reference', target: 'ModelBones', display: 'Name', group: 'Bone' },
          { name: 'PivotMode', type: 'enum', group: 'Pivot', tooltip: 'Where the bone turns.', values: [{ value: 0, name: 'the top of what it takes' }, { value: 1, name: 'the centre of what it takes' }, { value: 2, name: 'the defined Pivot point' }] },
          v3('Pivot', 'Pivot', 'Model space, yd.'), { name: 'KeyBone', type: 'int', group: 'Game', default: -1 }, { name: 'NameCrc', type: 'uint', group: 'Game' }, { ...flags, group: 'Bone' }, comment],
        rows: [[1, 'Lamp', LAMP, 0, 0, 0, [0, 0, 0], -1, 0, 0, ''], [2, 'Lamp hook', LAMP, 0, 1, 0, [0, 0, 0], -1, 0, 0, ''], [3, 'Rope', LAMP, 0, 0, 2, [0, 0, 4], -1, 0, 0, '']]
      },
      ModelBoneRules: {
        fields: [id, { name: 'Bone', type: 'reference', target: 'ModelBones', display: 'Name', group: 'Rule' },
          { name: 'Kind', type: 'enum', group: 'Rule', values: [{ value: 0, name: 'submesh (by geoset id)' }, { value: 1, name: 'island (a connected piece)' }, { value: 2, name: 'sphere' }, { value: 3, name: 'capsule' }, { value: 4, name: 'box' }] },
          { name: 'Mode', type: 'enum', group: 'Rule', values: [{ value: 0, name: 'add' }, { value: 1, name: 'cut out' }] },
          { name: 'Geoset', type: 'uint', group: 'Rule' }, v3('A', 'Shape', 'The island\'s point, a sphere\'s or box\'s centre, a capsule\'s first end.'), v3('B', 'Shape', 'A capsule\'s second end; a box\'s half sizes.'),
          { name: 'Radius', type: 'float', group: 'Shape' }, { name: 'Falloff', type: 'float', group: 'Shape' }, { name: 'OnlyBone', type: 'int', group: 'Rule', default: -1 }, { ...flags, group: 'Rule' }, comment],
        rows: [[1, 1, 2, 0, 0, [0, 0, 1.5], [0, 0, 0], 0.8, 0, -1, 0, ''], [2, 1, 1, 1, 0, [-0.56, -1.64, 3.17], [0.1, 0.1, 0.1], 0, 0, -1, 0, ''],
          [3, 2, 1, 0, 0, [0.06, -0.01, 2], [0, 0, 0], 0, 0, -1, 0, ''], [4, 3, 4, 0, 0, [0, 0, 3], [0.1, 0.1, 1], 0, 0.1, -1, 0, '']]
      },
      PhysicsBodies: {
        fields: [id, { name: 'Name', type: 'string', group: 'Body' }, { name: 'Model', type: 'path', group: 'Body' }, { name: 'Bone', type: 'uint', group: 'Body' },
          { name: 'Type', type: 'enum', group: 'Body', values: [{ value: 0, name: 'following its bone' }, { value: 1, name: 'simulated' }] },
          { name: 'Shape', type: 'enum', group: 'Shape', values: [{ value: 0, name: 'capsule' }, { value: 1, name: 'sphere' }, { value: 2, name: 'box' }] },
          v3('A', 'Shape'), v3('B', 'Shape'), { name: 'Radius', type: 'float', group: 'Shape' }, { name: 'Density', type: 'float', group: 'Material' },
          { name: 'Friction', type: 'float', group: 'Material' }, { name: 'Restitution', type: 'float', group: 'Material' }, { name: 'GravityScale', type: 'float', group: 'Motion' },
          { name: 'LinearDamping', type: 'float', group: 'Motion' }, { name: 'AngularDamping', type: 'float', group: 'Motion' }, { name: 'FollowFactor', type: 'float', group: 'Motion' },
          { ...flags, group: 'Body' }, comment, { name: 'ModelBone', type: 'reference', target: 'ModelBones', display: 'Name', group: 'Body' }],
        rows: [[1, 'Lamp', LAMP, 5, 1, 0, [0, 0, -0.1], [0, 0, -0.5], 0.3, 1000, 0.7, 0.1, 1, 0.5, 0.5, 0.9, 0, '', 1],
          [2, 'Rope', LAMP, 7, 1, 0, [0, 0, 0], [0, 0, -1.8], 0.09, 1000, 0.7, 0.1, 1, 0.5, 0.5, 0.9, 0, '', 3],
          [3, 'Stale', LAMP, 9, 1, 0, [0, 0, 0], [0, 0, -1], 0.1, 1000, 0.7, 0.1, 1, 0.5, 0.5, 0.9, 0, '', 0]]
      },
      PhysicsJoints: {
        fields: [id, { name: 'Model', type: 'path', group: 'Joint' }, { name: 'BodyA', type: 'reference', target: 'PhysicsBodies', display: 'Name', group: 'Joint' },
          { name: 'BodyB', type: 'reference', target: 'PhysicsBodies', display: 'Name', group: 'Joint' },
          { name: 'Type', type: 'enum', group: 'Joint', values: [{ value: 0, name: 'shoulder' }, { value: 1, name: 'hinge' }, { value: 2, name: 'weld' }, { value: 3, name: 'ball' }] },
          v3('Anchor', 'Frame'), v3('Axis', 'Frame'), { name: 'Limits', type: 'float', count: 2, vector: true, group: 'Limits' }, { name: 'Cone', type: 'float', group: 'Limits' },
          { name: 'Spring', type: 'float', count: 4, vector: true, group: 'Springs' }, { name: 'Motor', type: 'float', count: 3, vector: true, group: 'Motor' },
          { name: 'Target', type: 'enum', group: 'Motor', values: [{ value: 0, name: 'the rest pose' }, { value: 1, name: 'the animation' }] },
          { ...flags, group: 'Joint' }, comment, { name: 'HangBone', type: 'uint', group: 'Joint' }, { name: 'HangNew', type: 'reference', target: 'ModelBones', display: 'Name', group: 'Joint' }],
        rows: [[1, LAMP, 2, 1, 0, [0, 0, 0.03], [0, 0, -1], [-15, 15], 30, [0, 0, 0, 0], [0.5, 0.5, 0], 0, 0, '', 0, 0],
          [2, LAMP, 0, 2, 0, [0, 0, 0], [0, 0, -1], [-15, 15], 30, [0, 0, 0, 0], [0.5, 0.5, 0], 0, 0, '', 1, 0]]
      }
    },
    readouts: {
      'physics.models': () => ({ inWorld: true, models: [
        { id: 'a1', name: '7ne_druid_hanginglamp04.m2', key: LAMP, distance: 4.2, bones: 18, physics: 'editor' },
        { id: 'b2', name: '7az_ivybush_a03.m2', key: 'world\\expansion06\\doodads\\aszuna\\7az_ivybush_a03.m2', distance: 9.8, bones: 12, physics: 'none' }] }),
      'physics.model': (arg) => (arg !== 'a1' ? { error: 'the model is gone (out of range, or unloaded)' } : {
        id: 'a1', name: '7ne_druid_hanginglamp04.m2', path: LAMP, key: LAMP, physics: 'editor',
        added: { loaded: true, original: 4, total: 17, used: 3, waiting: 0, retail: false },
        geosets: [{ id: 0, vertices: 1830 }],
        bones: [
          { index: 0, parent: -1, keyBone: -1, flags: 0, animated: false, vertices: 900, added: false, row: 0, pivot: [0, 0, 0] },
          { index: 1, parent: 0, keyBone: -1, flags: 0x200, animated: true, vertices: 420, added: false, row: 0, pivot: [0, 0, 3.9] },
          { index: 2, parent: 1, keyBone: -1, flags: 0, animated: false, vertices: 0, added: false, row: 0, pivot: [0, 0, 2.1] },
          { index: 3, parent: 0, keyBone: 26, flags: 0, animated: false, vertices: 12, added: false, row: 0, pivot: [0, 0, 1.2] },
          { index: 4, parent: 0, keyBone: -1, flags: 0, animated: false, vertices: 300, added: true, row: 1, pivot: [0, 0, 1.9] },
          { index: 5, parent: 4, keyBone: -1, flags: 0, animated: false, vertices: 40, added: true, row: 2, pivot: [0.06, 0, 2] },
          { index: 6, parent: 0, keyBone: -1, flags: 0, animated: false, vertices: 150, added: true, row: 3, pivot: [0, 0, 4] },
          ...Array.from({ length: 10 }, (_, i) => ({ index: 7 + i, parent: 0, keyBone: -1, flags: 0, animated: false, vertices: 0, added: true, row: 0, pivot: [0, 0, 0] }))
        ] }),
      'physics.islands': () => ({ islands: [
        { vertices: 64, bone: 6, geoset: 0, centre: [0, 0, 3.6], top: [0, 0.02, 4.05] },
        { vertices: 24, bone: 1, geoset: 0, centre: [0, 0, 2.9], top: [0.01, 0, 3.1] },
        { vertices: 410, bone: 4, geoset: 0, centre: [0, 0, 1.5], top: [0.2, 0.2, 2.02] },
        { vertices: 36, bone: 5, geoset: 0, centre: [0.06, 0, 1.98], top: [0.06, -0.01, 2] }] }),
      'player': () => ({ inWorld: true, zone: 'Darkshore', subzone: 'Auberdine' })
    },
    commands: {
      'physics.select': () => ({ ok: true }), 'physics.show': () => ({ ok: true }), 'physics.snap': (arg) => ({ at: arg.split(':')[1].split(',').map(Number) }),
      'physics.add': () => ({ error: 'the stand-in client can\'t fit bodies' }), 'physics.refit': () => ({ ok: true })
    }
  };
}
