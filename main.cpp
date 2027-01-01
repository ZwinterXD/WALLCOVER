#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

MYMOD(net.gw.wallcover, WallCover, 0.20, gw)

#define GAYA "BGUN"
#define JARAK 0.5f
#define LANGKAH 0.035f
#define LAJU 0.12f
#define MAJU_BIDIK 2.5f

struct CVector { float x, y, z; };
struct CRect { float left, top, right, bottom; };
struct CRGBA { uint8_t r, g, b, a; };
struct RsGlobalT { const char* name; int w, h; };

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
    const CVector&, const CVector&, ColPoint&, void*&,
    bool, bool, bool, bool, bool, bool, bool, bool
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
static bool animOk = false;
static bool kameraHook = false;

static uint8_t* assoc = nullptr;

static volatile bool tapped = false;
static volatile bool bidik = false;
static volatile int stickDX = 0;

static int btnFinger = -1;
static int stickFinger = -1;
static int startX = 0;
static int arah = 1;

static CVector spot = {};
static CVector cur = {};
static CVector titikBidik = {};

static float nX = 0.0f;
static float nY = 0.0f;

static char currentAnim[32] = "";

static CVector* Position(void* e) {
    if (!e) return nullptr;

    uint8_t* base = (uint8_t*)e;
    uint8_t* m = *(uint8_t**)(base + 0x14);

    return m
        ? (CVector*)(m + 0x30)
        : (CVector*)(base + 0x04);
}

static float Distance2D(
    const CVector& a,
    const CVector& b
) {
    return hypotf(a.x - b.x, a.y - b.y);
}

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

// ==================================================
// WALL DETECTION
// ==================================================

static bool Probe(
    const CVector& p,
    float dirX,
    float dirY,
    float len,
    CVector& hit,
    float& outX,
    float& outY
) {
    if (!LineOfSight) return false;

    CVector end = {
        p.x + dirX * len,
        p.y + dirY * len,
        p.z
    };

    ColPoint cp = {};
    void* ent = nullptr;

    if (!LineOfSight(
        p, end, cp, ent,
        true, false, false, true,
        false, false, false, false
    )) return false;

    if (fabsf(cp.normal.z) > 0.3f)
        return false;

    float x = cp.normal.x;
    float y = cp.normal.y;

    float l = hypotf(x, y);

    if (l < 0.01f)
        return false;

    x /= l;
    y /= l;

    if (
        x * (p.x - cp.point.x) +
        y * (p.y - cp.point.y) < 0.0f
    ) {
        x = -x;
        y = -y;
    }

    hit = cp.point;
    outX = x;
    outY = y;

    return true;
}

static bool FindWall(const CVector& p) {
    float best = 99.0f;

    float bestX = nX;
    float bestY = nY;

    CVector bestHit = {};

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
        )) continue;

        float d = hypotf(
            hit.x - p.x,
            hit.y - p.y
        );

        if (d >= best) continue;

        best = d;
        bestX = x;
        bestY = y;
        bestHit = hit;
    }

    if (best >= 99.0f)
        return false;

    if (!inCover) {
        nX += (bestX - nX) * 0.35f;
        nY += (bestY - nY) * 0.35f;

        float l = hypotf(nX, nY);

        if (l > 0.001f) {
            nX /= l;
            nY /= l;
        }

        spot = {
            bestHit.x + nX * JARAK,
            bestHit.y + nY * JARAK,
            p.z
        };
    }

    return true;
}

// ==================================================
// POSITION MOVEMENT
// ==================================================

static bool Glide(
    CVector* pos,
    const CVector& target
) {
    if (!pos) return false;

    float dx = target.x - cur.x;
    float dy = target.y - cur.y;

    float d = hypotf(dx, dy);

    if (d <= LAJU || d < 0.0001f) {
        cur.x = target.x;
        cur.y = target.y;
    }
    else {
        float step = LAJU / d;

        cur.x += dx * step;
        cur.y += dy * step;
    }

    cur.z = target.z;

    pos->x = cur.x;
    pos->y = cur.y;

    return Distance2D(cur, target) < 0.001f;
}

// ==================================================
// CHARACTER ROTATION
// ==================================================

static void Face(void* ped) {
    if (!ped) return;

    uint8_t* base = (uint8_t*)ped;

    float h = atan2f(-nX, nY);

    *(float*)(base + 0x558) = h;
    *(float*)(base + 0x55C) = h;

    uint8_t* m = *(uint8_t**)(base + 0x14);

    if (!m) return;

    *(CVector*)(m + 0x00) = {
        cosf(h), sinf(h), 0.0f
    };

    *(CVector*)(m + 0x10) = {
        -sinf(h), cosf(h), 0.0f
    };

    *(CVector*)(m + 0x20) = {
        0.0f, 0.0f, 1.0f
    };
}

// ==================================================
// ANIMATION
// ==================================================

static void Stop() {
    if (assoc) {
        *(float*)(assoc + 0x1C) = -8.0f;
        *(uint16_t*)(assoc + 0x2E) |= 0x4;

        assoc = nullptr;
    }

    currentAnim[0] = '\0';
    animOk = false;
}

static void Play(void* ped, const char* name) {
    if (!ped || !name) return;

    // Jangan blend ulang animasi yang sama.
    if (
        assoc &&
        strcmp(currentAnim, name) == 0
    ) {
        animOk = true;
        return;
    }

    void* blockPtr = GetBlock
        ? GetBlock("brs_cover")
        : nullptr;

    if (!blockPtr) {
        animOk = false;
        return;
    }

    uint8_t* block = (uint8_t*)blockPtr;

    if (!block[0x10]) {
        if (
            !GetBlockIndex ||
            !RequestModel ||
            !LoadModels
        ) {
            animOk = false;
            return;
        }

        int index = GetBlockIndex("brs_cover");

        if (index < 0) {
            animOk = false;
            return;
        }

        RequestModel(25575 + index, 8);
        LoadModels(false);

        if (!block[0x10]) {
            animOk = false;
            return;
        }
    }

    if (!GetAnim || !BlendHier) {
        animOk = false;
        return;
    }

    void* anim = GetAnim(name, block);

    void* clump = *(void**)(
        (uint8_t*)ped + 0x18
    );

    if (!anim || !clump) {
        animOk = false;
        return;
    }

    Stop();

    uint8_t* newAssoc = (uint8_t*)BlendHier(
        clump,
        anim,
        2,
        4.0f
    );

    if (!newAssoc) {
        animOk = false;
        return;
    }

    assoc = newAssoc;

    *(float*)(assoc + 0x24) = 1.3f;
    *(uint16_t*)(assoc + 0x2E) |= 0x3;

    strncpy(
        currentAnim,
        name,
        sizeof(currentAnim) - 1
    );

    currentAnim[sizeof(currentAnim) - 1] = '\0';

    animOk = true;
}

// ==================================================
// COVER EXIT
// ==================================================

static void Keluar() {
    inCover = false;
    membidik = false;
    bidik = false;
    sampai = false;

    stickDX = 0;

    Stop();
}

// ==================================================
// UPDATE
// ==================================================

static void Update() {
    if (!ready || !rs) return;

    void* ped = FindPlayerPed(-1);

    bool driving =
        FindPlayerVehicle &&
        FindPlayerVehicle(-1, false);

    if (!ped || driving) {
        Keluar();
        nearWall = false;
        tapped = false;
        return;
    }

    CVector* pos = Position(ped);

    if (!pos) return;

    nearWall = FindWall(*pos);

    if (tapped) {
        tapped = false;

        if (inCover) {
            Keluar();
        }
        else if (nearWall) {
            inCover = true;
            membidik = false;
            bidik = false;

            cur = *pos;
            sampai = false;
        }
    }

    if (!inCover)
        return;

    if (
        !membidik &&
        Distance2D(*pos, cur) > 3.0f
    ) {
        Keluar();
        return;
    }

    // MODE BIDIK
    if (bidik) {
        if (!membidik) {
            membidik = true;
            sampai = false;

            cur = *pos;

            Stop();
        }

        return;
    }

    if (membidik) {
        membidik = false;
        sampai = false;
        cur = *pos;
    }

    // MOVEMENT
    int dx = stickDX;
    int batas = rs->h / 20;

    int side =
        dx > batas ? 1 :
        dx < -batas ? -1 : 0;

    bool geser = false;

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

            geser = true;
        }
    }

    float gx = spot.x - cur.x;
    float gy = spot.y - cur.y;

    const char* anim = GAYA "_IDLE";

    if (geser) {
        anim = side > 0
            ? GAYA "_L"
            : GAYA "_R";
    }
    else if (hypotf(gx, gy) > 0.15f) {
        anim = (gx * -nY + gy * nX) >= 0
            ? GAYA "_L"
            : GAYA "_R";
    }

    Glide(pos, spot);

    Face(ped);

    Play(ped, anim);

    if (UpdateRwFrame)
        UpdateRwFrame(ped);
}

// ==================================================
// INPUT HOOKS
// ==================================================

DECL_HOOK(int16_t, WalkX, void* pad) {
    return inCover ? 0 : WalkX(pad);
}

DECL_HOOK(int16_t, WalkY, void* pad) {
    return inCover ? 0 : WalkY(pad);
}

// ==================================================
// CAMERA
// ==================================================

DECL_HOOKv(CamProcess, void* cam) {
    if (ready)
        Update();

    CamProcess(cam);
}

// ==================================================
// TOUCH
// ==================================================

DECL_HOOKv(
    TouchEvent,
    int type,
    int finger,
    int x,
    int y
) {
    if (ready && rs) {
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

        if (
            finger == btnFinger &&
            type != 2
        ) {
            if (type == 1)
                btnFinger = -1;

            return;
        }

        if (finger == stickFinger) {
            if (type == 1) {
                stickFinger = -1;
                stickDX = 0;
            }
            else {
                stickDX = x - startX;
            }
        }
    }

    TouchEvent(type, finger, x, y);
}

// ==================================================
// HUD
// ==================================================

DECL_HOOKv(HudDraw) {
    HudDraw();

    if (ready && !kameraHook)
        Update();

    if (!rs || !DrawRect)
        return;

    CRGBA hijau = { 40, 200, 90, 220 };
    CRGBA merah = { 220, 40, 40, 220 };

    CRGBA color =
        !ready ? merah :
        inCover ? hijau :
        nearWall ? CRGBA{ 0, 0, 0, 220 } :
                   CRGBA{ 0, 0, 0, 130 };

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
            CRGBA{ 40, 120, 255, 230 }
        );
    }

    if (!animOk && inCover) {
        CRect k = {
            b.left,
            b.bottom + u,
            b.left + u,
            b.bottom + u * 2.0f
        };

        DrawRect(k, merah);
    }
}

// ==================================================
// LOAD SYMBOL
// ==================================================

#define LOAD(var, name) \
    *(void**)&var = (void*)aml->GetSym(lib, name)

// ==================================================
// INITIALIZATION
// ==================================================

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
