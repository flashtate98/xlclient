#include "Engine/Source/Model2/M2Physics.h"

#include <cstdio>
#include <cstring>

// Not in the original: SXC (kb: item-physics). Format from wowdev's PHYS page and the elune-m2 add-on's reader (read
// for the layout only), checked against the test models' dump (orchestration tools/physdump.py).

namespace M2Physics {
namespace {

struct Reader {
    const uint8_t* p;
    size_t size;
    bool Has(size_t at, size_t n) const { return at <= size && n <= size - at; }
    uint16_t U16(size_t at) const { uint16_t v; std::memcpy(&v, p + at, 2); return v; }
    int16_t I16(size_t at) const { int16_t v; std::memcpy(&v, p + at, 2); return v; }
    uint32_t U32(size_t at) const { uint32_t v; std::memcpy(&v, p + at, 4); return v; }
    int32_t I32(size_t at) const { int32_t v; std::memcpy(&v, p + at, 4); return v; }
    float F(size_t at) const { float v; std::memcpy(&v, p + at, 4); return v; }
    void F3(size_t at, float* out) const { std::memcpy(out, p + at, 12); }
    void FrameAt(size_t at, Frame& f) const { std::memcpy(f.axes, p + at, 36); std::memcpy(f.origin, p + at + 36, 12); }
};

bool Fail(std::string& error, const char* reason) { error = reason; return false; }

// Records of `stride` bytes; a payload that isn't a whole number of them is malformed.
template <typename T, typename F>
bool Records(const Reader& r, size_t stride, std::vector<T>& out, std::string& error, const char* tag, F read) {
    if (r.size % stride) {
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer), "%s: %u bytes, not a whole number of %u-byte records", tag, unsigned(r.size), unsigned(stride));
        error = buffer;
        return false;
    }
    out.resize(r.size / stride);
    for (size_t i = 0; i < out.size(); ++i) read(i * stride, out[i]);
    return true;
}

bool ReadHulls(const Reader& r, std::vector<Hull>& hulls, std::string& error) {
    // A count, then a 0x50-byte header per hull (vertices at +0, faces at +0x10, half-edges at +0x28), then per hull its
    // vertices (12 bytes), face planes (16), a byte per face and the half-edges (4 bytes each).
    if (!r.Has(0, 4)) return Fail(error, "PLYT: no count");
    const uint32_t count = r.U32(0);
    if (count > 4096 || !r.Has(4, size_t(count) * 0x50)) return Fail(error, "PLYT: headers past the chunk");
    hulls.resize(count);
    size_t at = 4 + size_t(count) * 0x50;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t header = 4 + size_t(i) * 0x50;
        const uint32_t vertices = r.U32(header), faces = r.U32(header + 0x10), edges = r.U32(header + 0x28);
        if (vertices > 65536 || faces > 65536 || edges > 262144) return Fail(error, "PLYT: implausible counts");
        const size_t bytes = size_t(vertices) * 12 + size_t(faces) * 17 + size_t(edges) * 4;
        if (!r.Has(at, bytes)) return Fail(error, "PLYT: hull data past the chunk");
        hulls[i].vertices.resize(size_t(vertices) * 3);
        std::memcpy(hulls[i].vertices.data(), r.p + at, size_t(vertices) * 12);
        hulls[i].planes.resize(size_t(faces) * 4);
        std::memcpy(hulls[i].planes.data(), r.p + at + size_t(vertices) * 12, size_t(faces) * 16);
        at += bytes;
    }
    if (at != r.size) return Fail(error, "PLYT: the hulls don't fill the chunk (layout not as known)");
    return true;
}

}

bool Parse(const uint8_t* bytes, size_t size, Data& out, std::string& error) {
    out = Data();
    struct Chunk { char tag[5]; Reader r; };
    std::vector<Chunk> chunks;
    for (size_t at = 0; at < size;) {
        if (size - at < 8) {
            // PFDC's payload is padded with zeros to a multiple of 8 (Lorthemar, ram2, the tankard: 6 bytes); a .phys file
            // isn't. Anything else this short is a cut-off chunk.
            for (size_t k = at; k < size; ++k)
                if (bytes[k]) return Fail(error, "truncated chunk header");
            break;
        }
        Chunk c;
        for (int k = 0; k < 4; ++k) c.tag[k] = char(bytes[at + 3 - k]);   // stored reversed
        c.tag[4] = 0;
        uint32_t n; std::memcpy(&n, bytes + at + 4, 4);
        if (n > size - at - 8) return Fail(error, "chunk past the end of the file");
        c.r = Reader{ bytes + at + 8, n };
        chunks.push_back(c);
        if (!out.chunks.empty()) out.chunks += ' ';
        out.chunks += c.tag;
        at += 8 + size_t(n);
    }
    bool phys = false;
    for (const Chunk& c : chunks) {
        if (!std::strcmp(c.tag, "PHYS")) {
            if (!c.r.Has(0, 2)) return Fail(error, "PHYS: no version");
            out.version = c.r.I16(0);
            phys = true;
        }
    }
    if (!phys) return Fail(error, "no PHYS chunk");
    if (out.version < 0 || out.version > 6) return Fail(error, "version past 6");

    for (const Chunk& c : chunks) {
        const Reader& r = c.r;
        const std::string tag = c.tag;
        bool ok = true;
        if (tag == "PHYS") {
        } else if (tag == "PHYT") {
            out.hasPhyt = r.Has(0, 4);
            out.phyt = out.hasPhyt ? r.U32(0) : 0;
        } else if (tag == "BODY" || tag == "BDY2") {
            ok = Records(r, tag == "BODY" ? 28 : 32, out.bodies, error, c.tag, [&](size_t at, Body& b) {
                b.type = BodyType(r.U16(at));
                r.F3(at + 4, b.position);
                b.bone = r.U16(at + 16);
                b.firstShape = uint32_t(r.I32(at + 20));
                b.shapeCount = uint32_t(r.I32(at + 24));
                if (tag == "BDY2") b.gravityScale = r.F(at + 28);
            });
        } else if (tag == "BDY3" || tag == "BDY4") {
            ok = Records(r, tag == "BDY3" ? 44 : 48, out.bodies, error, c.tag, [&](size_t at, Body& b) {
                b.type = BodyType(r.U16(at));
                b.bone = r.U16(at + 2);
                r.F3(at + 4, b.position);
                b.firstShape = r.U16(at + 16);
                b.shapeCount = uint32_t(r.I32(at + 20));
                b.gravityScale = r.F(at + 24); b.inertiaScale = r.F(at + 28);
                b.linearDamping = r.F(at + 32); b.angularDamping = r.F(at + 36);
                if (tag == "BDY4") { b.followFactor = r.F(at + 40); b.attachment = r.U16(at + 44); }
                else b.attachment = r.U16(at + 40);
            });
        } else if (tag == "SHAP" || tag == "SHP2") {
            ok = Records(r, tag == "SHAP" ? 20 : 32, out.shapes, error, c.tag, [&](size_t at, Shape& s) {
                s.type = ShapeType(r.I16(at));
                s.index = uint16_t(r.I16(at + 2));
                s.friction = r.F(at + 8); s.restitution = r.F(at + 12); s.density = r.F(at + 16);
                if (tag == "SHP2") { s.x14 = r.U32(at + 20); s.x18 = r.F(at + 24); s.x1c = r.U16(at + 28); s.x1e = r.U16(at + 30); }
            });
        } else if (tag == "BOXS") {
            ok = Records(r, 60, out.boxes, error, c.tag, [&](size_t at, Box& b) { r.FrameAt(at, b.frame); r.F3(at + 48, b.halfExtents); });
        } else if (tag == "CAPS") {
            ok = Records(r, 28, out.capsules, error, c.tag, [&](size_t at, Capsule& k) { r.F3(at, k.a); r.F3(at + 12, k.b); k.radius = r.F(at + 24); });
        } else if (tag == "SPHS") {
            ok = Records(r, 16, out.spheres, error, c.tag, [&](size_t at, Sphere& s) { r.F3(at, s.center); s.radius = r.F(at + 12); });
        } else if (tag == "PLYT") {
            ok = ReadHulls(r, out.hulls, error);
        } else if (tag == "JOIN") {
            ok = Records(r, 16, out.joints, error, c.tag, [&](size_t at, Joint& j) {
                j.bodyA = r.U32(at); j.bodyB = r.U32(at + 4);
                j.type = JointType(r.I16(at + 12)); j.index = uint16_t(r.I16(at + 14));
            });
        } else if (tag == "WELJ" || tag == "WLJ2" || tag == "WLJ3") {
            const size_t stride = tag == "WELJ" ? 104 : tag == "WLJ2" ? 112 : 116;
            ok = Records(r, stride, out.welds, error, c.tag, [&](size_t at, Weld& w) {
                r.FrameAt(at, w.a); r.FrameAt(at + 48, w.b);
                w.angularHz = r.F(at + 96); w.angularDamping = r.F(at + 100);
                if (stride >= 112) { w.linearHz = r.F(at + 104); w.linearDamping = r.F(at + 108); }
                if (stride >= 116) w.x70 = r.F(at + 112);
            });
        } else if (tag == "SPHJ") {
            ok = Records(r, 28, out.sphericals, error, c.tag, [&](size_t at, Spherical& s) {
                r.F3(at, s.anchorA); r.F3(at + 12, s.anchorB); s.frictionTorque = r.F(at + 24);
            });
        } else if (tag == "SHOJ" || tag == "SHJ2") {
            // SHOJ is 108 bytes before version 2 and 116 from it (a motor); SHJ2 adds the motor's spring (124).
            size_t stride = tag == "SHJ2" ? 124 : out.version < 2 ? 108 : 116;
            if (tag == "SHOJ" && r.size % stride) stride = r.size % 116 == 0 ? 116 : 108;
            ok = Records(r, stride, out.shoulders, error, c.tag, [&](size_t at, Shoulder& s) {
                r.FrameAt(at, s.a); r.FrameAt(at + 48, s.b);
                s.lowerTwist = r.F(at + 96); s.upperTwist = r.F(at + 100); s.cone = r.F(at + 104);
                if (stride >= 116) { s.motorTorque = r.F(at + 108); s.motorMode = r.U32(at + 112); }
                if (stride >= 124) { s.motorHz = r.F(at + 116); s.motorDamping = r.F(at + 120); s.motorSpring = true; }
            });
        } else if (tag == "REVJ" || tag == "REV2") {
            const size_t stride = tag == "REVJ" ? 112 : 120;
            ok = Records(r, stride, out.revolutes, error, c.tag, [&](size_t at, Revolute& v) {
                r.FrameAt(at, v.a); r.FrameAt(at + 48, v.b);
                v.lower = r.F(at + 96); v.upper = r.F(at + 100); v.motorTorque = r.F(at + 104); v.motorMode = r.U32(at + 108);
                if (stride == 120) { v.motorHz = r.F(at + 112); v.motorDamping = r.F(at + 116); v.motorSpring = true; }
            });
        } else if (tag == "PRSJ" || tag == "PRS2") {
            const size_t stride = tag == "PRSJ" ? 120 : 128;
            ok = Records(r, stride, out.prismatics, error, c.tag, [&](size_t at, Prismatic& v) {
                r.FrameAt(at, v.a); r.FrameAt(at + 48, v.b);
                v.lower = r.F(at + 96); v.upper = r.F(at + 100); v.x68 = r.F(at + 104);
                v.motorForce = r.F(at + 108); v.x70 = r.F(at + 112); v.motorMode = r.U32(at + 116);
                if (stride == 128) { v.motorHz = r.F(at + 120); v.motorDamping = r.F(at + 124); v.motorSpring = true; }
            });
        } else if (tag == "DSTJ") {
            ok = Records(r, 28, out.distances, error, c.tag, [&](size_t at, Distance& d) {
                r.F3(at, d.anchorA); r.F3(at + 12, d.anchorB); d.factor = r.F(at + 24);
            });
        }
        else if (tag == "PHYV" && r.Has(0, 24)) {
            out.hasPhyv = true;
            for (int k = 0; k < 6; ++k) out.phyv[k] = r.F(k * 4);   // the first entry (the shipped files hold one)
        }
        // Anything newer: not needed by the simulation, skipped.
        if (!ok) return false;
    }
    return true;
}

bool Check(const Data& d, const std::vector<uint32_t>& boneFlags, std::string& error, std::string& notes) {
    char buffer[160];
    auto fail = [&](const char* format, unsigned a, unsigned b) {
        std::snprintf(buffer, sizeof(buffer), format, a, b);
        error = buffer;
        return false;
    };
    notes.clear();
    unsigned unflagged = 0, keyed = 0;
    for (size_t i = 0; i < d.bodies.size(); ++i) {
        const Body& b = d.bodies[i];
        if (b.bone >= boneFlags.size()) return fail("body %u: bone %u past the model's bones", unsigned(i), b.bone);
        if (size_t(b.firstShape) + b.shapeCount > d.shapes.size()) return fail("body %u: shapes past the shape list (%u)", unsigned(i), unsigned(d.shapes.size()));
        if (b.type > BodyKinematic) return fail("body %u: unknown type %u", unsigned(i), b.type);
        if (b.type == BodyDynamic) {
            if (!(boneFlags[b.bone] & 0x400)) ++unflagged;
            if (boneFlags[b.bone] & 0x200) ++keyed;
        }
    }
    for (size_t i = 0; i < d.shapes.size(); ++i) {
        const Shape& s = d.shapes[i];
        const size_t n = s.type == ShapeBox ? d.boxes.size() : s.type == ShapeCapsule ? d.capsules.size()
            : s.type == ShapeSphere ? d.spheres.size() : s.type == ShapeHull ? d.hulls.size() : 0;
        if (s.index >= n) return fail("shape %u: record %u past its list", unsigned(i), s.index);
    }
    for (size_t i = 0; i < d.joints.size(); ++i) {
        const Joint& j = d.joints[i];
        if (j.bodyA >= d.bodies.size() || j.bodyB >= d.bodies.size()) return fail("joint %u: body past the body list (%u)", unsigned(i), unsigned(d.bodies.size()));
        const size_t n = j.type == JointSpherical ? d.sphericals.size() : j.type == JointShoulder ? d.shoulders.size()
            : j.type == JointWeld ? d.welds.size() : j.type == JointRevolute ? d.revolutes.size()
            : j.type == JointPrismatic ? d.prismatics.size() : j.type == JointDistance ? d.distances.size() : 0;
        if (j.index >= n) return fail("joint %u: record %u past its list", unsigned(i), j.index);
    }
    if (unflagged || keyed) {
        std::snprintf(buffer, sizeof(buffer), "%u dynamic bod%s on bones without 0x400, %u on keyed bones (0x200)",
            unflagged, unflagged == 1 ? "y" : "ies", keyed);
        notes = buffer;
    }
    return true;
}

std::string Summary(const Data& d) {
    unsigned types[3] = { 0, 0, 0 }, kinds[4] = { 0, 0, 0, 0 }, joints[6] = { 0, 0, 0, 0, 0, 0 };
    for (const Body& b : d.bodies) if (b.type <= BodyKinematic) ++types[b.type];
    for (const Shape& s : d.shapes) if (s.type >= 0 && s.type <= ShapeHull) ++kinds[s.type];
    for (const Joint& j : d.joints) if (j.type >= 0 && j.type <= JointDistance) ++joints[j.type];
    char buffer[400];
    std::snprintf(buffer, sizeof(buffer),
        "version %d; %u bodies (%u animated, %u dynamic, %u kinematic); %u shapes (%u capsule, %u hull, %u box, %u sphere); "
        "%u joints (%u shoulder, %u weld, %u revolute, %u spherical, %u prismatic, %u distance); chunks %s",
        d.version, unsigned(d.bodies.size()), types[0], types[1], types[2],
        unsigned(d.shapes.size()), kinds[ShapeCapsule], kinds[ShapeHull], kinds[ShapeBox], kinds[ShapeSphere],
        unsigned(d.joints.size()), joints[JointShoulder], joints[JointWeld], joints[JointRevolute], joints[JointSpherical],
        joints[JointPrismatic], joints[JointDistance], d.chunks.c_str());
    return buffer;
}

}
