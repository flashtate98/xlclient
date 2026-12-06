#include "SXC/Sxc.h"

#include "Engine/Source/Event/Event.h"
#include "SXC/Conditions/Curves.h"
#include "SXC/Data/Data.h"
#include "SXC/Particles/ParticleOverrides.h"
#include "SXC/Models/ModelBones.h"
#include "SXC/Particles/ParticleView.h"
#include "SXC/Physics/PhysicsEditView.h"
#include "SXC/Physics/PhysicsEdits.h"
#include "SXC/Settings/Settings.h"
#include "SXC/Terrain/TextureParams.h"
#include "SXC/Water/Medium.h"
#include "SXC/Water/Surface.h"
#include "SXC/Web/Web.h"

namespace SXC::Api {
    void Keep();
}

namespace {
    // Every frame, in the glue screens as in the world, whatever the renderer.
    int32_t Idle(const void* data, void* param) {
        SXC::Settings::Tick();
        SXC::Data::Tick();
        SXC::Web::Tick();   // the web tools' server: requests answered here, on the main thread
        SXC::ModelBones::Tick();     // an edit of ModelBones / ModelBoneRules re-applies them (before the physics on them)
        SXC::PhysicsEdits::Tick();   // an edit of the physics editor's tables rebuilds the models it names
        return 1;
    }
}

namespace SXC {
    void Startup() {
        static bool s_started;

        if (s_started) {
            return;
        }

        s_started = true;
        // The services mods reach through the sxc.bridge mod (SXC/Api): keep their object linked.
        Api::Keep();
        Terrain::Register();
        Water::RegisterSurface();  // the LiquidSurface table
        Water::RegisterMedium();   // the UnderwaterMedium table
        Curves::Register();              // the Curves and CurveKeys tables (values from the world; world-conditions)
        ParticleOverrides::Register();   // the ParticleOverrides, ParticleRoles, ParticleEmitterRoles tables (the particle editor)
        ParticleView::Register();        // its web page's readouts and commands
        ModelBones::Register();          // the ModelBones and ModelBoneRules tables (bones added to models)
        PhysicsEdits::Register();        // the PhysicsBodies and PhysicsJoints tables (the physics editor)
        PhysicsEditView::Register();     // its web page's readouts and commands
        Data::Start();
        EventRegister(EVENT_ID_IDLE, Idle);
    }
}
