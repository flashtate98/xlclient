// The Data view on the stand-in client (index.html?fake&table=ModelBones&row=1; kb: web-ui): the physics and particle
// fixtures' tables together. For layout work without the game; nothing reaches it.
import { fakePhysics } from './physics.fake.js';
import { fakeParticles } from './particles.fake.js';

export function fakeTables() {
  return {
    tables: { ...fakePhysics().tables, ...fakeParticles().tables },
    readouts: { player: () => ({ inWorld: true, zone: 'Darkshore', subzone: 'Auberdine', position: [6412.3, 512.8, 8.6], map: 1 }) },
    commands: {}
  };
}
