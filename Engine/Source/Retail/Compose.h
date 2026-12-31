#ifndef ENGINE_SOURCE_RETAIL_COMPOSE_H
#define ENGINE_SOURCE_RETAIL_COMPOSE_H

#include "Engine/Source/Retail/Appearance.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Retail {

// Straight (non-premultiplied) RGBA, row 0 at the top.
struct Image {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

// Decodes mip 0 of a BLP2 (palette, DXT1/3/5 or raw BGRA).
bool DecodeBlp(const std::vector<uint8_t>& blp, Image& out, std::string& error);

// Raw BGRA BLP2 with a full mip chain, in the form the client's texture cache loads.
// FlashWOW: the helper threads the calling thread may use for painting and mips (BuildBlp, PaintImage,
// ComposeTextures). `limit` caps them (0: every core) and `start` runs first on each helper, so a background
// caller (the look worker) can keep its helpers below the game's main thread. Per calling thread.
void SetHelperThreads(uint32_t limit, void (*start)());

void BuildBlp(const Image& image, std::vector<uint8_t>& blp);
// FlashWOW: the same chain DXT-compressed (DXT5, or DXT1 when every texel is opaque): a quarter of the size or less,
// for what the main thread uploads and the video memory holds. Slower to build (its blocks are encoded on the helpers).
void BuildBlpCompressed(const Image& image, std::vector<uint8_t>& blp);

// Stretches `src` over a rectangle of `dst` (bilinear) with a retail blend mode (alpha-over for most modes).
void PaintImage(Image& dst, const Image& src, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t blend);

// One composed model texture: `textureType` is the M2 texture type (1 body skin, 6 hair, 19 eyes ...).
struct ComposedTexture {
    uint32_t textureType = 0;
    Image image;
};

// Builds every texture the layers paint (the body sheet at the model's layout size). `fetch` returns the bytes of a retail BLP by FileDataID;
// layers whose file cannot be fetched are skipped and named in `warnings`.
using BlpFetch = bool (*)(uint32_t fileDataId, std::vector<uint8_t>& bytes, void* context);
// Where ComposeTextures spends its time, in milliseconds, for the timing log.
struct ComposeStats {
    double fetch = 0, decode = 0, paint = 0;
    uint32_t files = 0;     // files read and decoded
    uint32_t cached = 0;    // decoded images an ImageFetch already had
    // What was painted: layers (and of those, drawn at another size than their own), and the texels
    // drawn against the texels their sources have, in millions.
    uint32_t layers = 0, scaled = 0;
    double drawn = 0, source = 0;
};

bool ComposeTextures(uint32_t chrModel, const std::vector<Appearance::TextureLayer>& layers, BlpFetch fetch, void* context,
    std::vector<ComposedTexture>& out, std::string& warnings, ComposeStats* stats = nullptr);

// The same with decoded images from the caller, who may keep them between calls (FlashWOW: a randomize reads the
// same base skin, underwear and eye files for every look). Returns null for a file it cannot give; it adds its own
// read and decode time, and its cache hits, to `stats` when given.
using ImageFetch = std::shared_ptr<const Image> (*)(uint32_t fileDataId, void* context, ComposeStats* stats);
bool ComposeTextures(uint32_t chrModel, const std::vector<Appearance::TextureLayer>& layers, ImageFetch fetch, void* context,
    std::vector<ComposedTexture>& out, std::string& warnings, ComposeStats* stats = nullptr);

}
#endif
