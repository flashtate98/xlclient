#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our projected-texture vertex shader for retail (MD21) models' projected batches (Vulkan/Pipelines:
// VertexProgram::Projected; SXC::ProjectedShader; kb: modern-model-shaders), in place of the stock Color_Proj_Proj (unlit)
// and Diffuse_Proj_Proj (lit) records, with their maths: the terrain square's or doodad's vertex into the view (c31-c33,
// the projection's world x a camera translation), the projection's box coordinates from the texgen rows c6 / c7 and the
// height within the box from c8 (CM2SceneRender::DrawBatchProj's texMatrix and depthMatrix), the stock fog (c30). Unlit
// the vertex colour (the projection's colour); lit saturate(c28 x saturate(the sun's N.L x c10 + c11) + c29).

layout(constant_id = 0) const int  kTextures = 1;
layout(constant_id = 1) const bool kLit      = false;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outBox;     // the projection's box coordinates (0..1 inside)
layout(location = 2) out float outHeight; // the height within the box (0..1)
layout(location = 3) out float outFog;

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Push.glsl"

// D3D9's pow: 0 at 0.
float DxPow(float x, float y) { return x == 0.0 ? 0.0 : exp2(y * log2(abs(x))); }

void main()
{
    vec4 position = vec4(inPosition, 1.0);
    vec4 view = vec4(dot(regs.v[31], position), dot(regs.v[32], position), dot(regs.v[33], position), 1.0);
    vec4 clip = vec4(dot(regs.v[2], view), dot(regs.v[3], view), dot(regs.v[4], view), dot(regs.v[5], view));
    gl_Position = vec4(clip.x, -clip.y, clip.z, clip.w);

    outFog = min(DxPow(max(view.z * regs.v[30].x + regs.v[30].y, 0.0), regs.v[30].z), 1.0);
    outBox = vec2(dot(regs.v[6], view), dot(regs.v[7], view));
    outHeight = dot(regs.v[8], view);

    if (kLit)
    {
        vec3 n = vec3(dot(regs.v[31].xyz, inNormal), dot(regs.v[32].xyz, inNormal), dot(regs.v[33].xyz, inNormal));
        n = dot(n, n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
        vec3 light = clamp(clamp(dot(-regs.v[12].xyz, n), 0.0, 1.0) * regs.v[10].xyz + regs.v[11].xyz, 0.0, 1.0);
        outColor = clamp(regs.v[28] * vec4(light, 1.0) + regs.v[29], 0.0, 1.0);
    }
    else
    {
        outColor = inColor;
    }
}
