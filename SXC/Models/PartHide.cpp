// FlashWOW: m2Hide / m2Parts (SXC/Models/PartHide.h).

#include "SXC/Models/PartHide.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "Engine/Source/ConsoleBase/IConsole.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include "SXC/ModelShader/ParticleShader.h"

namespace SXC::Models {
namespace {
    enum class Kind { Batch, Emitter, Ribbon };

    struct Rule {
        std::string name;           // lower case
        Kind kind = Kind::Batch;
        bool all = false;
        std::vector<uint32_t> indices;
    };

    std::vector<Rule> s_rules;
    std::string s_report;           // lower case; empty: none asked for
    const CM2Model* s_reportModel = nullptr;
    std::ostringstream s_batches;

    // m2Models: 0 none asked for, 1 asked (the next frame is listed), 2 listing this frame.
    int s_listState = 0;
    struct Seen {
        const CM2Model* model;
        float distance;
        std::string line;
    };
    std::vector<Seen> s_seen;
    // Several scenes build draw lists each frame (the world's, portraits, previews): every list built over a short window
    // is taken, each model once.
    std::chrono::steady_clock::time_point s_listStart;

    std::string Lower(std::string text) {
        for (char& c : text) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    bool NameHolds(const CM2Model* model, const std::string& part) {
        if (!model || !model->m_shared || !model->m_shared->m_fileName) return false;
        return Lower(model->m_shared->m_fileName).find(part) != std::string::npos;
    }

    bool Hidden(const CM2Model* model, Kind kind, uint32_t index) {
        for (const Rule& rule : s_rules) {
            if (rule.kind != kind || !NameHolds(model, rule.name)) continue;
            if (rule.all) return true;
            for (uint32_t i : rule.indices) if (i == index) return true;
        }
        return false;
    }

    const char* KindName(Kind kind) {
        return kind == Kind::Batch ? "batch" : kind == Kind::Emitter ? "emitter" : "ribbon";
    }

    std::vector<std::string> Words(const char* arguments) {
        std::istringstream in(arguments ? arguments : "");
        std::vector<std::string> words;
        for (std::string word; in >> word;) words.push_back(word);
        return words;
    }
}

int32_t CCommand_M2Hide(const char*, const char* arguments) {
    const auto words = Words(arguments);
    if (words.empty()) {
        if (s_rules.empty()) ConsolePrintf("m2Hide: nothing hidden. Usage: m2Hide <part of a model name> <batch|emitter|ribbon> <0,1,... | all>; m2Hide clear");
        for (const Rule& rule : s_rules) {
            std::string list;
            for (uint32_t i : rule.indices) list += (list.empty() ? "" : ",") + std::to_string(i);
            ConsolePrintf("m2Hide: %s: %s %s", rule.name.c_str(), KindName(rule.kind), rule.all ? "all" : list.c_str());
        }
        return 1;
    }
    if (Lower(words[0]) == "clear") {
        s_rules.clear();
        ConsolePrintf("m2Hide: everything shown again");
        return 1;
    }
    if (words.size() < 3) {
        ConsolePrintf("Usage: m2Hide <part of a model name> <batch|emitter|ribbon> <0,1,... | all>; m2Hide clear");
        return 1;
    }
    Rule rule;
    rule.name = Lower(words[0]);
    const std::string kind = Lower(words[1]);
    if (kind.rfind("batch", 0) == 0) rule.kind = Kind::Batch;
    else if (kind.rfind("emitter", 0) == 0 || kind.rfind("particle", 0) == 0) rule.kind = Kind::Emitter;
    else if (kind.rfind("ribbon", 0) == 0) rule.kind = Kind::Ribbon;
    else {
        ConsolePrintf("m2Hide: \"%s\": batch, emitter or ribbon", words[1].c_str());
        return 1;
    }
    if (Lower(words[2]) == "all") {
        rule.all = true;
    } else {
        for (const char* c = words[2].c_str(); *c;) {
            if (!std::isdigit(static_cast<unsigned char>(*c))) { ++c; continue; }
            char* end = nullptr;
            rule.indices.push_back(static_cast<uint32_t>(std::strtoul(c, &end, 10)));
            c = end;
        }
        if (rule.indices.empty()) {
            ConsolePrintf("m2Hide: no indices in \"%s\"", words[2].c_str());
            return 1;
        }
    }
    s_rules.push_back(rule);
    ConsolePrintf("m2Hide: hiding %s %s of models named *%s* (m2Hide clear shows them again)", KindName(rule.kind),
        words[2].c_str(), rule.name.c_str());
    return 1;
}

int32_t CCommand_M2Parts(const char*, const char* arguments) {
    const auto words = Words(arguments);
    if (words.empty()) {
        ConsolePrintf("Usage: m2Parts <part of a model name>: how the next drawn model so named is drawn (Logs\\M2Parts.log)");
        return 1;
    }
    s_report = Lower(words[0]);
    s_reportModel = nullptr;
    s_batches.str(std::string());
    ConsolePrintf("m2Parts: waiting for a drawn model named *%s* (cast the spell)", s_report.c_str());
    return 1;
}

int32_t CCommand_M2Models(const char*, const char*) {
    s_listState = 1;
    ConsolePrintf("m2Models: listing the models drawn over the next frames (Logs\\M2Models.log)");
    return 1;
}

bool PartsActive() {
    return !s_rules.empty() || !s_report.empty() || s_listState != 0;
}

void PartsFrameBegin() {
    if (s_listState == 1) {
        s_seen.clear();
        s_listState = 2;
        s_listStart = std::chrono::steady_clock::now();
        return;
    }
    if (s_listState != 2 || std::chrono::steady_clock::now() - s_listStart < std::chrono::milliseconds(100)) return;
    s_listState = 0;
    std::sort(s_seen.begin(), s_seen.end(), [](const Seen& a, const Seen& b) { return a.distance < b.distance; });
    std::error_code ignored;
    std::filesystem::create_directories("Logs", ignored);
    std::ofstream log("Logs/M2Models.log", std::ios::trunc);
    log << "m2Models: " << s_seen.size() << " model(s) drawn, nearest the camera first\n";
    for (const Seen& seen : s_seen) log << seen.line;
    ConsolePrintf("m2Models: %u model(s) written to Logs\\M2Models.log", static_cast<uint32_t>(s_seen.size()));
    s_seen.clear();
}

void PartsModelSeen(const CM2Model* model, float cameraX, float cameraY, float cameraZ) {
    if (s_listState != 2 || !model || !model->m_shared || !model->m_shared->m_fileName || !model->m_shared->m_data) return;
    for (const Seen& seen : s_seen) if (seen.model == model) return;
    const CM2Shared* shared = model->m_shared;
    const C44Matrix& m = model->m_matrixF4;
    const float dx = m.d0 - cameraX, dy = m.d1 - cameraY, dz = m.d2 - cameraZ;
    Seen seen;
    seen.model = model;
    seen.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    char line[512];
    snprintf(line, sizeof(line), "  %7.1f yd  %s [%s] batches %u, emitters %u, ribbons %u\n", seen.distance, shared->m_fileName,
        shared->SxcReadNatively() ? "native" : shared->m_sxcRetail ? "converter" : "3.3.5",
        shared->m_skinData ? shared->m_skinData->m_batches.m_count : 0u, shared->m_data->m_particles.m_count,
        shared->m_data->m_ribbons.m_count);
    seen.line = line;
    s_seen.push_back(std::move(seen));
}

bool HideBatch(const CM2Model* model, uint32_t batch) { return !s_rules.empty() && Hidden(model, Kind::Batch, batch); }
bool HideEmitter(const CM2Model* model, uint32_t emitter) { return !s_rules.empty() && Hidden(model, Kind::Emitter, emitter); }
bool HideRibbon(const CM2Model* model, uint32_t ribbon) { return !s_rules.empty() && Hidden(model, Kind::Ribbon, ribbon); }

void PartsBatch(const CM2Model* model, uint32_t index, const M2Batch* batch, bool projected, bool transparent) {
    if (s_report.empty() || (s_reportModel && s_reportModel != model) || !batch) return;
    if (!s_reportModel) {
        if (!NameHolds(model, s_report)) return;
        s_reportModel = model;
    }
    const M2Data* data = model->m_shared->m_data;
    char line[512];
    std::string textures;
    for (uint32_t k = 0; k < batch->m_textureCount; ++k) {
        const uint32_t combo = k + batch->m_textureComboIndex;
        const uint32_t texture = combo < data->m_textureCombos.m_count ? data->m_textureCombos[combo] : 0xFFFF;
        const std::string name = texture < data->m_textures.m_count ? model->m_shared->SxcTextureName(texture) : std::string();
        textures += (textures.empty() ? "" : ", ") + std::to_string(texture) + (name.empty() ? "" : " (" + name + ")");
    }
    const M2Material* material = batch->m_materialIndex < data->m_materials.m_count ? &data->m_materials[batch->m_materialIndex] : nullptr;
    snprintf(line, sizeof(line), "  batch %u: flags 0x%02X, shader 0x%04X, %u texture(s) [%s], material %u (blend %u, flags 0x%X)%s%s\n",
        index, batch->m_flags, batch->m_shader, batch->m_textureCount, textures.c_str(), batch->m_materialIndex,
        material ? material->m_blendMode : 0, material ? material->m_flags : 0,
        projected ? ", PROJECTED onto the ground" : ", drawn as a mesh", transparent ? ", transparent" : "");
    s_batches << line;
}

void PartsModelDone(const CM2Model* model) {
    if (s_report.empty() || !s_reportModel || s_reportModel != model) return;
    const CM2Shared* shared = model->m_shared;
    const M2Data* data = shared->m_data;
    std::error_code ignored;
    std::filesystem::create_directories("Logs", ignored);
    std::ofstream log("Logs/M2Parts.log", std::ios::trunc);
    log << "m2Parts: " << shared->m_fileName << (shared->SxcReadNatively() ? " (read natively)" : "") << "\n";
    log << "Batches as drawn (hidden ones and those of switched-off geosets left out):\n" << s_batches.str();
    log << "Emitters:\n";
    for (uint32_t i = 0; i < data->m_particles.m_count; ++i) {
        const M2Particle& particle = data->m_particles[i];
        const CParticleEmitter2* emitter = model->m_particleEmitters ? model->m_particleEmitters[i] : nullptr;
        char line[512];
        snprintf(line, sizeof(line), "  emitter %u: file flags 0x%08X, blend %u, type %u, texture field 0x%04X%s%s%s\n", i, particle.m_flags,
            particle.m_blendMode, particle.m_emitterType, particle.m_textureIndex,
            // As CM2SceneRender::DrawParticle decides it when it draws (m_sxcRetail.shader is set only then).
            emitter && emitter->m_sxcRetail.retail && CShaderEffect::s_enableShaders && SXC::ParticleShader::OurShader()
                ? ", our particle shader" : ", stock particle path",
            emitter && emitter->m_sxcRetail.multi ? ", multi-texture" : "", HideEmitter(model, i) ? ", HIDDEN" : "");
        log << line;
    }
    log << "Ribbons:\n";
    for (uint32_t i = 0; i < data->m_ribbons.m_count; ++i) {
        const M2Ribbon& ribbon = data->m_ribbons[i];
        log << "  ribbon " << i << ": " << ribbon.m_textureIndices.m_count << " texture(s), " << ribbon.m_materialIndices.m_count
            << " material(s)" << (HideRibbon(model, i) ? ", HIDDEN" : "") << "\n";
    }
    ConsolePrintf("m2Parts: %s written to Logs\\M2Parts.log", shared->m_fileName);
    s_report.clear();
    s_reportModel = nullptr;
}

}
