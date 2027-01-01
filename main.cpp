
#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>

MYMOD(net.gw.wallcover, WallCover, 0.21, gw)

#define GAYA "BGUN"
#define JARAK 0.5f
#define LANGKAH 0.035f
#define LAJU 0.12f
#define MAJU_BIDIK 2.5f

struct CVector {
    float x, y, z;
};

struct CRect {
    float left, top, right, bottom;
};

struct CRGBA {
    uint8_t r, g, b, a;
};

struct RsGlobalT {
    const char* name;
    int w, h;
};

struct ColPoint {
    CVector point;
    float pad;
    CVector normal;
    uint8_t rest[64];
};

static void (*DrawRect)(const CRect&, const CRGBA&);
static void* (*FindPlayerPed)(int);
static void* (*FindPlayerVehicle)(int, bool);

static bool (*LineOfSight)(
    const CVector&,
    const CVector&,
    ColPoint&,
    void*&,
    bool, bool, bool, bool,
    bool, bool, bool, bool
);

static RsGlobalT* rs;

static void* (*GetBlock)(const char*);
static int (*GetBlockIndex)(const char*);
static void (*RequestModel)(int, int);
static void (*LoadModels)(bool);
static void* (*GetAnim)(const char*, const void*);
static void* (*BlendHier)(void*, void*, int, float);
static void (*UpdateRwFrame)(void*);

static bool ready = false;
static bool inCover = false;
static bool nearWall = false;
static bool membidik = false;
static bool sampai = false;
static bool animOk = true;
static bool kameraHook = false;

static uint8_t* assoc = nullptr;

static volatile bool tapped = false;
static volatile bool bidik = false;
static volatile int stickDX = 0;

static int btnFinger = -1;
static int stickFinger = -1;
static int startX = 0;
static int arah = 1;

static CVector spot;
static CVector cur;
static CVector titikBidik;

static float nX = 0.0f;
static float nY = 0.0f;

// =====================================================
// POSITION
// =====================================================

static CVector* Position(void* e) {
    uint8_t* base = (uint8_t*)e;
    uint8_t* matrix = *(uint8_t**)(base + 0x14);

    return matrix
        ? (CVector*)(matrix + 0x30)
        : (CVector*)(base + 0x04);
}

// =====================================================
// BUTTON
// =====================================================

static CRect Button() {
    float w = (float)rs->w;
    float h = (float)rs->h;

    return {
        w * 0.22f,
        h * 0.04f,
        w * 0.22f + h * 0.28f,
        h * 0.14f
    };
}

// =====================================================
// WALL PROBE
// =====================================================

static bool Probe(
    const CVector& p,
    float dirX,
    float dirY,
    float len,
    CVector& hit,
    float& outX,
    float& outY
) {
    CVector end = {
        p.x + dirX * len,
        p.y + dirY * len,
        p.z
    };

    ColPoint cp;
    void* ent = nullptr;

    if (!LineOfSight(
        p,
        end,
        cp,
        ent,
        true,
        false,
        false,
        true,
        false,
        false,
        false,
        false
    )) {
        return false;
    }

    if (fabsf(cp.normal.z) > 0.3f)
        return false;

    float x = cp.normal.x;
    float y = cp.normal.y;

    float l = sqrtf(x * x + y * y);

    if (l < 0.01f)
        return false;

    x /= l;
    y /= l;

    if (x * (p.x - cp.point.x) +
        y * (p.y - cp.point.y) < 0.0f) {
        x = -x;
        y = -y;
    }

    hit = cp.point;
    outX = x;
    outY = y;

    return true;
}

// =====================================================
// FIND WALL
// =====================================================

static bool FindWall(const CVector& p) {
    float best = 99.0f;

    for (int i = 0; i < 16; i++) {
        float a = i * 0.392699f;

        float x, y;
        CVector hit;

        if (!Probe(
            p,
            cosf(a),
            sinf(a),
            1.5f,
            hit,
            x,
            y
        )) {
            continue;
        }

        float d = hypotf(
            hit.x - p.x,
            hit.y - p.y
        );

        if (d >= best)
            continue;

        best = d;

        if (!inCover) {
            nX = x;
            nY = y;

            spot = {
                hit.x + x * JARAK,
                hit.y + y * JARAK,
                p.z
            };
        }
    }

    return best < 99.0f;
}

// =====================================================
// PEEK POSITION
// =====================================================

static CVector Peek(float z) {
    CVector hit;
    float x, y;

    for (float d = 0.4f; d <= 1.4f; d += 0.2f) {
        for (int i = 0; i < 2; i++) {
            int s = i ? -arah : arah;

            float tx = -nY * s;
            float ty = nX * s;

            CVector c = {
                spot.x + tx * d,
                spot.y + ty * d,
                z
            };

            if (
                !Probe(
                    c,
                    -nX,
                    -nY,
                    JARAK + 0.45f,
                    hit,
                    x,
                    y
                ) &&
                !Probe(
                    spot,
                    tx,
                    ty,
                    d + 0.6f,
                    hit,
                    x,
                    y
                )
            ) {
                return {
                    c.x + tx * 0.6f,
                    c.y + ty * 0.6f,
                    z
                };
            }
        }
    }

    float maju = MAJU_BIDIK;

    if (Probe(
        spot,
        nX,
        nY,
        maju + 0.3f,
        hit,
        x,
        y
    )) {
        maju = fmaxf(
            0.0f,
            hypotf(
                hit.x - spot.x,
                hit.y - spot.y
            ) - 0.5f
        );
    }

    return {
        spot.x + nX * maju,
        spot.y + nY * maju,
        z
    };
}

// =====================================================
// GLIDE
// =====================================================

static bool Glide(CVector* pos, const CVector& to) {
    float dx = to.x - cur.x;
    float dy = to.y - cur.y;

    float d = hypotf(dx, dy);

    bool tiba = d <= LAJU;

    if (tiba) {
        cur.x = to.x;
        cur.y = to.y;
    } else if (d > 0.001f) {
        cur.x += dx / d * LAJU;
        cur.y += dy / d * LAJU;
    }

    pos->x = cur.x;
    pos->y = cur.y;

    return tiba;
}

// =====================================================
// FACE WALL
// =====================================================

static void Face(void* ped) {
    uint8_t* base = (uint8_t*)ped;

    float h = atan2f(-nX, nY);

    *(float*)(base + 0x558) = h;
    *(float*)(base + 0x55C) = h;

    uint8_t* matrix = *(uint8_t**)(base + 0x14);

    if (!matrix)
        return;

    *(CVector*)(matrix + 0x00) = {
        cosf(h),
        sinf(h),
        0.0f
    };

    *(CVector*)(matrix + 0x10) = {
        -sinf(h),
        cosf(h),
        0.0f
    };

    *(CVector*)(matrix + 0x20) = {
        0.0f,
        0.0f,
        1.0f
    };
}

// =====================================================
// ANIMATION - V0.17 SYSTEM
// =====================================================

static void Play(void* ped, const char* name) {
    animOk = false;

    uint8_t* block = (uint8_t*)GetBlock("brs_cover");

    if (!block ||
        !GetBlockIndex ||
        !RequestModel ||
        !LoadModels) {
        return;
    }

    if (!block[0x10]) {
        int index = GetBlockIndex("brs_cover");

        if (index < 0)
            return;

        RequestModel(25575 + index, 8);
        LoadModels(false);

        if (!block[0x10])
            return;
    }

    void* anim = GetAnim(name, block);

    void* clump = *(void**)((uint8_t*)ped + 0x18);

    if (!anim || !clump)
        return;

    assoc = (uint8_t*)BlendHier(
        clump,
        anim,
        2,
        4.0f
    );

    if (assoc) {
        *(float*)(assoc + 0x24) = 1.3f;
        *(uint16_t*)(assoc + 0x2E) |= 0x3;
    }

    animOk = true;
}

static void Stop() {
    if (!assoc)
        return;

    *(float*)(assoc + 0x1C) = -8.0f;
    *(uint16_t*)(assoc + 0x2E) |= 0x4;

    assoc = nullptr;
}

// =====================================================
// EXIT COVER
// =====================================================

static void Keluar() {
    inCover = false;
    membidik = false;
    bidik = false;

    Stop();
}

// =====================================================
// MAIN UPDATE
// =====================================================

static void Update() {
    void* ped = FindPlayerPed(-1);

    bool driving =
        FindPlayerVehicle &&
        FindPlayerVehicle(-1, false);

    if (!ped || driving) {
        inCover = false;
        nearWall = false;
        membidik = false;

        bidik = false;
        tapped = false;
        assoc = nullptr;

        return;
    }

    CVector* pos = Position(ped);

    nearWall = FindWall(*pos);

    if (tapped) {
        tapped = false;

        if (inCover) {
            Keluar();
        } else if (nearWall) {
            inCover = true;
            bidik = false;
            cur = *pos;
        }
    }

    if (
        inCover &&
        !membidik &&
        hypotf(
            pos->x - cur.x,
            pos->y - cur.y
        ) > 3.0f
    ) {
        Keluar();
    }

    if (!inCover)
        return;

    // AIM MODE
    if (bidik) {
        if (!membidik) {
            membidik = true;
            sampai = false;

            cur = *pos;
            titikBidik = Peek(pos->z);

            Stop();
        }

        if (!sampai) {
            sampai = Glide(pos, titikBidik);

            if (UpdateRwFrame)
                UpdateRwFrame(ped);
        }

        return;
    }

    if (membidik) {
        membidik = false;
        cur = *pos;
    }

    // JOYSTICK
    int dx = stickDX;
    int batas = rs->h / 20;

    int side =
        dx > batas ? 1 :
        dx < -batas ? -1 :
        0;

    if (side) {
        arah = side;

        CVector next = {
            spot.x - nY * side * LANGKAH,
            spot.y + nX * side * LANGKAH,
            pos->z
        };

        CVector hit;
        float x, y;

        if (Probe(
            next,
            -nX,
            -nY,
            JARAK + 0.45f,
            hit,
            x,
            y
        )) {
            nX += (x - nX) * 0.2f;
            nY += (y - nY) * 0.2f;

            float l = hypotf(nX, nY);

            if (l > 0.001f) {
                nX /= l;
                nY /= l;
            }

            float jarak =
                (next.x - hit.x) * x +
                (next.y - hit.y) * y;

            spot = {
                next.x + x * (JARAK - jarak),
                next.y + y * (JARAK - jarak),
                pos->z
            };
        }
    }

    float gx = spot.x - cur.x;
    float gy = spot.y - cur.y;

    const char* anim = GAYA "_IDLE";

    // Keep directional animation while joystick is held.
    if (side != 0) {
        anim = side > 0
            ? GAYA "_L"
            : GAYA "_R";
    } else if (hypotf(gx, gy) > 0.15f) {
        anim = (gx * -nY + gy * nX) >= 0.0f
            ? GAYA "_L"
            : GAYA "_R";
    }

    Glide(pos, spot);

    Face(ped);

    Play(ped, anim);

    if (UpdateRwFrame)
        UpdateRwFrame(ped);
}

// =====================================================
// WALK HOOKS
// =====================================================

DECL_HOOK(int16_t, WalkX, void* pad) {
    return inCover ? 0 : WalkX(pad);
}

DECL_HOOK(int16_t, WalkY, void* pad) {
    return inCover ? 0 : WalkY(pad);
}

// =====================================================
// CAMERA HOOK
// =====================================================

DECL_HOOKv(CamProcess, void* cam) {
    if (ready)
        Update();

    CamProcess(cam);
}

// =====================================================
// TOUCH EVENT
// =====================================================

DECL_HOOKv(
    TouchEvent,
    int type,
    int finger,
    int x,
    int y
) {
    if (ready) {
        if (type == 2) {
            CRect b = Button();

            if (
                x >= b.left &&
                x <= b.right &&
                y >= b.top &&
                y <= b.bottom
            ) {
                btnFinger = finger;
                tapped = true;
                return;
            }

            if (
                inCover &&
                x > rs->w * 0.90f &&
                y > rs->h * 0.61f &&
                y < rs->h * 0.77f
            ) {
                bidik = !bidik;
            }

            if (
                x < rs->w * 0.4f &&
                y > rs->h * 0.4f
            ) {
                stickFinger = finger;
                startX = x;
            }
        }

        if (finger == btnFinger && type != 2) {
            if (type == 1)
                btnFinger = -1;

            return;
        }

        if (finger == stickFinger) {
            if (type == 1) {
                stickFinger = -1;
                stickDX = 0;
            } else {
                stickDX = x - startX;
            }
        }
    }

    TouchEvent(type, finger, x, y);
}

// =====================================================
// HUD DRAW
// =====================================================

DECL_HOOKv(HudDraw) {
    HudDraw();

    if (ready && !kameraHook)
        Update();

    CRGBA hijau = {
        40, 200, 90, 220
    };

    CRGBA merah = {
        220, 40, 40, 220
    };

    CRGBA color =
        !ready
            ? merah
            : inCover
                ? hijau
                : nearWall
                    ? CRGBA{0, 0, 0, 220}
                    : CRGBA{0, 0, 0, 130};

    CRect b = Button();

    DrawRect(b, color);

    float u = rs->h * 0.04f;

    if (bidik) {
        CRect k = {
            b.right + u * 0.3f,
            b.top,
            b.right + u * 1.3f,
            b.top + u
        };

        DrawRect(
            k,
            CRGBA{40, 120, 255, 230}
        );
    }

    if (!animOk) {
        CRect k = {
            b.left,
            b.bottom + u,
            b.left + u,
            b.bottom + u * 2.0f
        };

        DrawRect(k, merah);
    }
}

// =====================================================
// LOAD SYMBOL
// =====================================================

#define LOAD(var, name) \
    *(void**)&var = (void*)aml->GetSym(lib, name)

// =====================================================
// MOD LOAD
// =====================================================

extern "C" void OnModLoad() {
    void* lib = aml->GetLibHandle("libGTASA.so");

    if (!lib)
        return;

    LOAD(
        DrawRect,
        "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA"
    );

    LOAD(
        FindPlayerPed,
        "_Z13FindPlayerPedi"
    );

    LOAD(
        FindPlayerVehicle,
        "_Z17FindPlayerVehicleib"
    );

    LOAD(
        LineOfSight,
        "_ZN6CWorld18ProcessLineOfSightERK7CVectorS2_R9CColPointRP7CEntitybbbbbbbb"
    );

    LOAD(rs, "RsGlobal");

    LOAD(
        GetBlock,
        "_ZN12CAnimManager17GetAnimationBlockEPKc"
    );

    LOAD(
        GetBlockIndex,
        "_ZN12CAnimManager22GetAnimationBlockIndexEPKc"
    );

    LOAD(
        RequestModel,
        "_ZN10CStreaming12RequestModelEii"
    );

    LOAD(
        LoadModels,
        "_ZN10CStreaming22LoadAllRequestedModelsEb"
    );

    LOAD(
        GetAnim,
        "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock"
    );

    LOAD(
        BlendHier,
        "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif"
    );

    LOAD(
        UpdateRwFrame,
        "_ZN7CEntity13UpdateRwFrameEv"
    );

    void* hud = (void*)aml->GetSym(
        lib,
        "_ZN4CHud4DrawEv"
    );

    void* cam = (void*)aml->GetSym(
        lib,
        "_ZN7CCamera7ProcessEv"
    );

    void* touch = (void*)aml->GetSym(
        lib,
        "_Z14AND_TouchEventiiii"
    );

    void* wx = (void*)aml->GetSym(
        lib,
        "_ZN4CPad19GetPedWalkLeftRightEv"
    );

    void* wy = (void*)aml->GetSym(
        lib,
        "_ZN4CPad16GetPedWalkUpDownEv"
    );

    ready =
        DrawRect &&
        FindPlayerPed &&
        LineOfSight &&
        rs &&
        GetBlock &&
        GetAnim &&
        BlendHier;

    if (wx)
        HOOK(WalkX, wx);

    if (wy)
        HOOK(WalkY, wy);

    if (cam) {
        HOOK(CamProcess, cam);
        kameraHook = true;
    }

    if (touch)
        HOOK(TouchEvent, touch);

    if (DrawRect && rs && hud)
        HOOK(HudDraw, hud);
}
