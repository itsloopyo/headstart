// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// A module with a PDB of its own, laid out the way the games' views are, so the
// tests read real dbghelp answers about globals, members, base classes,
// bitfields, arrays, function pointers and calls.

#define FIXTURE __declspec(dllexport)

struct Vec {
    float x, y, z;
};

struct Header {
    int magic;
    static int version;
};
int Header::version = 1;

struct Refdef : Header {
    int x, y;
    float fov_x;
    float vieworg[3];
    float viewangles[3];
    unsigned flags : 3;
    unsigned mode : 5;
    signed delta : 4;
};
typedef Refdef refdef_t;

struct Physent {
    Vec o;
    float yaw, pitch, roll;
};

struct Client {
    int state;
    refdef_t refdef;
    refdef_t* current;
    refdef_t frames[4];
    bool paused;
    double scale;
};

extern "C" FIXTURE Client cl = {};
extern "C" FIXTURE Physent camera = {};
extern "C" FIXTURE Physent* camera1 = &camera;
extern "C" FIXTURE refdef_t* noRefdef = nullptr;

enum ConnState { ca_disconnected, ca_connected = 3, ca_active = 7 };
extern "C" FIXTURE ConnState connState = ca_active;

// Flags in an enum with no name, and slots in a named one. ca_active is also
// a member of a second enum, at another value.
enum { RAY_BB = 2, RAY_POLY = 5, RAY_CLIPMAT = 8 };
extern "C" FIXTURE int raymodes[2] = {RAY_BB, RAY_CLIPMAT | RAY_POLY};
enum TagSlot { TAG_CAMERA, TAG_FLAG, TAG_MUZZLE };
extern "C" FIXTURE TagSlot tagslot = TAG_MUZZLE;
namespace other {
enum Twin { ca_active = 2 };
}
extern "C" FIXTURE other::Twin twinState = other::ca_active;

struct Shadow : Header {
    int magic;
};
extern "C" FIXTURE Shadow shadow = {};

namespace game {
FIXTURE Client* player1 = &cl;
FIXTURE int fovSetting = 90;
FIXTURE int fov() { return fovSetting; }
FIXTURE bool inzoom() { return cl.state == 7; }
FIXTURE float zoomfov() { return 37.5f; }
FIXTURE double scale() { return cl.scale; }
}  // namespace game

namespace hud {
FIXTURE int hasinput(bool pass, bool cursor) { return (pass ? 1 : 0) + (cursor ? 10 : 0) + cl.state * 100; }
FIXTURE short negative(int by) { return static_cast<short>(-by); }
}  // namespace hud

namespace one {
FIXTURE int twin = 1;
}
namespace two {
FIXTURE int twin = 2;
}

FIXTURE void RenderFrameImpl(refdef_t* fd) { fd->x += 1; }
extern "C" FIXTURE void (*R_RenderFrame)(refdef_t* fd) = &RenderFrameImpl;
FIXTURE void SetView(float, int) {}

// What DrawCross was last called with.
struct Drawn {
    int w, h;
    float x, y, blend;
    double scale;
    int tag;
};
extern "C" FIXTURE Drawn drawn = {};
extern "C" FIXTURE void DrawCross(int w, int h, float x, float y, float blend, double scale, int tag) {
    drawn = {w, h, x, y, blend, scale, tag};
}
extern "C" FIXTURE float Mix(int a, float b) { return static_cast<float>(a) + b; }
extern "C" FIXTURE float ByValue(Vec v) { return v.x; }
FIXTURE int Overloaded(int v) { return v; }
FIXTURE int Overloaded(float v) { return static_cast<int>(v); }

// A wall across x = 10 facing -x, for a line cast that takes its vectors by
// reference and answers a distance:
// how far the line went, or `radius` when it met nothing.
extern "C" FIXTURE Vec hitnormal = {};
extern "C" FIXTURE int raymode = 0, raysize = -1;
extern "C" FIXTURE void* raylist = &raymode;
extern "C" FIXTURE float Raycast(const Vec& o, const Vec& ray, float radius, int mode, int size, int* t) {
    raymode = mode, raysize = size, raylist = t;
    if (!(ray.x > 0)) return radius;
    const float d = (10 - o.x) / ray.x;
    if (d < 0 || d >= radius) return radius;
    hitnormal = {-1, 0, 0};
    return d;
}
extern "C" FIXTURE float CastWithInt(const Vec& o, const Vec& ray, int radius) { return o.x + ray.x + static_cast<float>(radius); }

// The same wall for a cast that fills in the result it is handed and takes
// its vectors as pointers to three floats. The
// result has a fraction and a plane normal, as the profile's paths read them.
struct Plane {
    float normal[3];
    float distance;
};
struct TraceResult {
    int allSolid, startSolid;
    float fraction;
    float end[3];
    Plane plane;
    void* hit;
};
extern "C" FIXTURE int boxmask = 0;
extern "C" FIXTURE void BoxTrace(TraceResult* result, const float* start, const float* boxMin, const float* boxMax,
                                 const float* end, int mask) {
    boxmask = mask;
    result->fraction = 1;
    result->allSolid = boxMin[0] != 0 || boxMin[1] != 0 || boxMin[2] != 0 || boxMax[0] != 0 || boxMax[1] != 0 || boxMax[2] != 0;
    if (!(end[0] > start[0]) || end[0] < 10 || start[0] > 10) return;
    result->fraction = (10 - start[0]) / (end[0] - start[0]);
    result->plane.normal[0] = -1;
}

struct Cvar {
    const char* name;
    int integer;
};
extern "C" FIXTURE Cvar ch_x = {"ch_x", 0};

// A light placed from `from` towards `to` for the thing that owns it.
struct Light {
    Light* parent;
    void* owner;
    Vec from, to;
};
extern "C" FIXTURE void* torch = nullptr;
extern "C" FIXTURE Light placed = {};
extern "C" FIXTURE void PlaceLight(Light* l) { placed = *l; }

struct Emitter {
    Vec from;
    int emitted;
    FIXTURE void Emit(float scale) { emitted += static_cast<int>(scale); }
    FIXTURE static int Count(int n) { return n; }
};
extern "C" FIXTURE Emitter emitter = {};

// A view matrix built from camera, and a held weapon drawn in passes of its
// own, through a pass that sets its scale and one that places its tags.
extern "C" FIXTURE float cammatrix[16] = {}, invcamprojmatrix[16] = {};
extern "C" FIXTURE float fovy = 60, avatarfov = 70;
extern "C" FIXTURE double wideview[4] = {};
extern "C" FIXTURE int avatarpasses = 0;
extern "C" FIXTURE void SetCamMatrix() { cammatrix[12] = -camera.o.x; }
extern "C" FIXTURE void AvatarScale(float fov, float zscale) { avatarpasses += static_cast<int>(fov + zscale); }
extern "C" FIXTURE void AvatarTags(Client* d) { d->state += 1; }
extern "C" FIXTURE void DrawAvatar() {
    AvatarScale(avatarfov, 0.25f);
    AvatarTags(&cl);
}

// A ring drawn around the crosshair at (sx, sy), a map that draws one of its
// own, and the HUD's size and warp they are drawn with.
struct Ring {
    int shape;
};
extern "C" FIXTURE float ringx = 0, ringy = 0;
extern "C" FIXTURE int ringsurface = 0, ringwarp = 0;
extern "C" FIXTURE float ringcurve = 0.08f;
extern "C" FIXTURE float hudw = 16.0f / 9.0f, hudh = 1;
extern "C" FIXTURE void DrawRing(Ring*, float sx, float sy) {
    ringx = sx;
    ringy = sy;
}
extern "C" FIXTURE void DrawMap(Ring* r) { DrawRing(r, 0.25f, 0.5f); }
