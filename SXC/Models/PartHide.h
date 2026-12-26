#ifndef SXC_MODELS_PARTHIDE_H
#define SXC_MODELS_PARTHIDE_H

#include <cstdint>

class CM2Model;
class CParticleEmitter2;
struct M2Batch;

// FlashWOW: finding which part of a model draws something (spell models first). Two console commands:
//   m2Hide <part of a model's name> <batch | emitter | ribbon> <index[,index...] | all>
//       hides those parts of every model whose file name holds the text (case ignored), until "m2Hide clear";
//       "m2Hide" alone lists what is hidden. Indices are the file's: the skin's batches, the model's emitters / ribbons.
//   m2Parts <part of a model's name>
//       writes how the next drawn model whose name holds the text is drawn to Logs\M2Parts.log: per batch its flags,
//       shader, textures, material and whether it went down the projected path; per emitter its flags, blend,
//       textures and whether our particle shader draws it; per ribbon its textures and material.
// The scene asks while it builds its draw list (CM2Scene). Main thread.
namespace SXC::Models {
    int32_t CCommand_M2Hide(const char* command, const char* arguments);
    int32_t CCommand_M2Parts(const char* command, const char* arguments);

    bool PartsActive();     // anything hidden or a report asked for: the scene's checks below are skipped otherwise
    bool HideBatch(const CM2Model* model, uint32_t batch);
    bool HideEmitter(const CM2Model* model, uint32_t emitter);
    bool HideRibbon(const CM2Model* model, uint32_t ribbon);
    // The report: the scene hands each batch it keeps (projected: drawn by projection), then the model's emitters and
    // ribbons; the report is written once the model's batches are done (PartsModelDone).
    void PartsBatch(const CM2Model* model, uint32_t index, const M2Batch* batch, bool projected, bool transparent);
    void PartsModelDone(const CM2Model* model);
}

#endif
