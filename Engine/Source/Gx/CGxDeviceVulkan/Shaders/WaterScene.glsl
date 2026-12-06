// SXC: our water's set 2 parameters (Vulkan/Water.cpp's Params, std140), shared by Water.vert and
// Water.frag: where the draws lie on the target and the target's size, the waves, the depth conversion's
// terms (the debug view's self-test), the sky's bodies, the look grid.
layout(std140, set = 2, binding = 2) uniform WaterScene {
    vec4 viewport;    // the draws' viewport on the target (x, y, width, height)
    vec4 extent;      // the target (width, height, 1 / width, 1 / height)
    vec4 waveSizes;   // the cascades' world sizes (yd); w 1 when the waves run
    vec4 waveLook;    // how far cascades 1 and 2 reach (yd); z, w unused (the look carries foam and movement)
    vec4 depthProj;   // the capture's projection terms (P22, P32, P23, P33) and
    vec4 depthRange;  // depth range (min, max): the debug view's self-test; w how many sky bodies follow
    vec4 bodyDir[4];  // the sky's bodies as drawn this frame: direction toward each, angular radius (rad)
    vec4 bodyColour[4];
    // The look grid (SXC/Water/Surface.h): 64 x 64 terrain chunks around the player from the chunk
    // (lookGrid.x, .y) (the client's counting: x along world -y, y along world -x), a byte per chunk (four
    // to a uint) indexing lookPalette's looks, five vec4s each (Water.vert's look); lookGrid.z 1 when filled.
    vec4 lookGrid;
    uvec4 lookIndex[256];
    vec4 lookPalette[320];
    vec4 shoreGrid;   // the shore field's first cell (global, x along world -y), z 1 when filled, w the cell (yd)
    vec4 shoreLook;   // the shore's foam, wave height (yd), wavelength (yd), how far out the shore waves begin (yd)
    vec4 shoreWind;   // the waves' direction (unit x, y), the wind speed (yd / s), 0
    vec4 underGlow;   // the underwater medium's glow (rgb; SXC/Water/Medium.h), w 1 while it draws
    vec4 rippleGrid;  // the ripple field (Vulkan/Ripples.cpp): its window's first cell x, y, cells per side, the cell (yd)
    vec4 rippleLook;  // its current layer, 1 when stepped this frame, the strength, how far it shows (yd)
    // The sky's dome as the client draws it this frame (DayNight's DNSky): the seven rows' elevations (their
    // sines, zenith first; domeRows[1].w 1 when drawn), and the vertices' colours: the zenith, four rings of
    // 24, the fog ring at the horizon, the nadir.
    vec4 domeRows[2];
    vec4 domeColour[122];
    vec4 mirror;      // the world drawn mirrored at the water (SXC/View; binding 9): x 1 when drawn this frame, y its plane (world z), z its share (fading in)
    // The water and the liquid windows (SXC/Water/Portals.h): x 1 when the camera is inside a hull with liquid
    // windows and dry (no world water in its rooms), y unused, z bit 0 an Underwater Map and bit 1 the hulls'
    // handling on ([Liquid] DryHulls), w 1 when this frame's glass is there to read (WaterGlass.glsl).
    vec4 portal;
    vec4 hullBox[3];   // the camera's hull (while x is 1): world to its WMO's box as a unit cube
} scene;

// Whether a world point lies in the camera's hull's box (scene.hullBox).
bool InCameraHull(vec3 p)
{
    vec3 u = vec3(dot(scene.hullBox[0].xyz, p) + scene.hullBox[0].w, dot(scene.hullBox[1].xyz, p) + scene.hullBox[1].w,
                  dot(scene.hullBox[2].xyz, p) + scene.hullBox[2].w);
    return all(greaterThanEqual(u, vec3(0.0))) && all(lessThanEqual(u, vec3(1.0)));
}
