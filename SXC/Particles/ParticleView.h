#pragma once

// The Particles panel (Models module, kb: particle-editor): the models with particle emitters near you, their emitters
// marked over the world, and the selected emitter's settings - only those changed, added from a list - as rows of
// ParticleOverrides (SXC/Particles/ParticleOverrides). Restore deletes an emitter's rows; disable keeps them unapplied.
namespace SXC::ParticleView {
    void DrawPanel(void* user);

    // SXC::Startup: the web page's readouts and commands (particles.*) and the in-game marker of its selection.
    void Register();
}
