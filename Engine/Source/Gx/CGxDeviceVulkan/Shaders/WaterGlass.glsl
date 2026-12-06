// SXC: the liquid windows' glass (Vulkan/WmoWindows: drawn right after the water's scene copy, before any water):
// per pixel the view's w where it enters a window (the nearest glass facing the camera), where it leaves one (the
// nearest facing away), and where it enters the next one after leaving the first, each packed into the four bytes
// of a colour target; 0 where there is none. Read by the water (no world water inside a hull: kb
// features/render/underwater, Next 4) and the windows (their rim). Set 2 of the water draws; valid this frame while
// scene.portal.w is 1. (The FAR build draws the third and reads the first two.)
layout(set = 2, binding = 10) uniform sampler2D glassEntry;
layout(set = 2, binding = 11) uniform sampler2D glassExit;
#if !defined(FAR)
layout(set = 2, binding = 12) uniform sampler2D glassNext;
#endif

float GlassAt(sampler2D glass, ivec2 pixel)
{
    return uintBitsToFloat(packUnorm4x8(texelFetch(glass, pixel, 0)));
}
