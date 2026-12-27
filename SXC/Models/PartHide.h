#ifndef SXC_MODELS_PARTHIDE_H
#define SXC_MODELS_PARTHIDE_H

#include <cstdint>

class CM2Model;
class CParticleEmitter2;
class M2Batch;

// FlashWOW: finding which part of a model draws something (spell models first). Two console commands:
//   m2Hide <part of a model's name> <batch | emitter | ribbon> <index[,index...] | all>
//       hides those parts of every model whose file name holds the text (case ignored), until "m2Hide clear";
//       "m2Hide" alone lists what is hidden. Indices are the file's: the skin's batches, the model's emitters / ribbons.
//   m2Parts <part of a model's name>
//       writes how the next drawn model whose name holds the text is drawn to Logs\M2Parts.log: per batch its flags,
//       shader, textures, material and whether it went down the projected path; per emitter its flags, blend,
//       textures and whether our particle shader draws it; per ribbon its textures and material.
//   m2Models
//       writes every model drawn in the next frame to Logs\M2Models.log, nearest the camera first: its file name, its
//       distance, how it was read, its batch, emitter and ribbon counts. For finding the model that draws something
//       when its name isn't known (a spell's visual kit spawns several).
// The scene asks while it builds its draw list (CM2Scene). Main thread.
namespace SXC::Models {
    int32_t CCommand_M2Hide(const char* command, const char* arguments);
    int32_t CCommand_M2Parts(const char* command, const char* arguments);
    int32_t CCommand_M2Models(const char* command, const char* arguments);

    bool PartsActive();     // anything hidden or a report asked for: the scene's checks below are skipped otherwise
    bool HideBatch(const CM2Model* model, uint32_t batch);
    bool HideEmitter(const CM2Model* model, uint32_t emitter);
    bool HideRibbon(const CM2Model* model, uint32_t ribbon);
    // The report: the scene hands each batch it keeps (projected: drawn by projection), then the model's emitters and
    // ribbons; the report is written once the model's batches are done (PartsModelDone).
    void PartsBatch(const CM2Model* model, uint32_t index, const M2Batch* batch, bool projected, bool transparent);
    void PartsModelDone(const CM2Model* model);
    // m2Models: the scene's draw list starts (once a frame), then each drawable model in it.
    void PartsFrameBegin();
    void PartsModelSeen(const CM2Model* model, float cameraX, float cameraY, float cameraZ);
}

#endif
