#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

MYMOD(net.gw.wallcover, WallCover, 0.9, gw)

// Kalau CJ masih menghadap tembok, ganti jadi 0.0f
#define PUTAR 3.14159f

struct CVector { float x, y, z; };
struct CRect { float left, top, right, bottom; };
struct CRGBA { uint8_t r, g, b, a; };
struct RsGlobalT { const char* name; int w, h; };
struct ColPoint { CVector point; float pad; CVector normal; uint8_t rest[64]; };

static void (*DrawRect)(const CRect&, const CRGBA&);
static void* (*FindPlayerPed)(int);
static void* (*FindPlayerVehicle)(int, bool);
static bool (*LineOfSight)(const CVector&, const CVector&, ColPoint&, void*&,
                           bool, bool, bool, bool, bool, bool, bool, bool);
static void* (*GetPad)(int);
static int (*GetTarget)(void*);
static int16_t (*WalkX)(void*);
static int16_t (*WalkY)(void*);
static RsGlobalT* rs;

static void* (*GetBlock)(const char*);
static int (*GetBlockIndex)(const char*);
static void (*RequestModel)(int, int);
static void (*LoadModels)(bool);
static void* (*GetAnim)(const char*, const void*);
static void* (*BlendHier)(void*, void*, int, float);
static void* (*BlendId)(void*, int, unsigned int, float);
static void* (*GetAssoc)(void*, const char*);

static bool ready = false, inCover = false, nearWall = false, animOn = false;
static volatile bool tapped = false;
static int btnFinger = -1;
static CVector spot;
static float heading = 0;

static CVector* Position(void* e) {
    uint8_t* base = (uint8_t*)e;
    uint8_t* matrix = *(uint8_t**)(base + 0x14);
    return matrix ? (CVector*)(matrix + 0x30) : (CVector*)(base + 0x04);
}

static CRect Button() {
    float w = (float)rs->w, h = (float)rs->h;
    return { w * 0.22f, h * 0.04f, w * 0.22f + h * 0.28f, h * 0.14f };
}

static bool FindWall(const CVector& p, CVector& outSpot, float& outHeading) {
    float best = 99.0f;
    for (int i = 0; i < 16; i++) {
        float a = i * 0.392699f;
        CVector end = { p.x + cosf(a) * 1.5f, p.y + sinf(a) * 1.5f, p.z };
        ColPoint cp; void* ent = nullptr;
        if (!LineOfSight(p, end, cp, ent, true, false, false, true, false, false, false, false)) continue;
        if (fabsf(cp.normal.z) > 0.3f) continue;
        float dx = p.x - cp.point.x, dy = p.y - cp.point.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= best || d < 0.01f) continue;
        best = d;
        float nx = dx / d, ny = dy / d;
        outSpot = { cp.point.x + nx * 0.35f, cp.point.y + ny * 0.35f, p.z };
        outHeading = atan2f(-nx, ny) + PUTAR;
    }
    return best < 99.0f;
}

static void Face(void* ped, float h) {
    uint8_t* base = (uint8_t*)ped;
    *(float*)(base + 0x560) = h;
    *(float*)(base + 0x564) = h;
    uint8_t* m = *(uint8_t**)(base + 0x14);
    if (!m) return;
    *(CVector*)(m + 0x00) = { cosf(h), sinf(h), 0.0f };
    *(CVector*)(m + 0x10) = { -sinf(h), cosf(h), 0.0f };
    *(CVector*)(m + 0x20) = { 0.0f, 0.0f, 1.0f };
}

static void PlayLean(void* ped) {
    if (!GetBlock || !GetBlockIndex || !RequestModel || !LoadModels || !GetAnim || !BlendHier) return;
    uint8_t* block = (uint8_t*)GetBlock("gangs");
    if (!block) return;
    if (!block[0x10]) {
        int index = GetBlockIndex("gangs");
        if (index < 0) return;
        RequestModel(25255 + index, 8);
        LoadModels(false);
        if (!block[0x10]) return;
    }
    void* anim = GetAnim("leanIDLE", block);
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (!anim || !clump) return;
    BlendHier(clump, anim, 2, 4.0f);
    animOn = true;
}

static void StopLean(void* ped) {
    if (!animOn) return;
    animOn = false;
    if (!ped) return;
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (!clump) return;
    uint8_t* assoc = GetAssoc ? (uint8_t*)GetAssoc(clump, "leanIDLE") : nullptr;
    if (assoc) {
        *(float*)(assoc + 0x1C) = -8.0f;
        *(uint16_t*)(assoc + 0x2E) |= 0x4;
    }
    if (BlendId) BlendId(clump, 0, 3, 8.0f);
}

DECL_HOOKv(TouchEvent, int type, int finger, int x, int y) {
    if (type == 2 && ready && rs) {
        CRect b = Button();
        if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
            btnFinger = finger;
            tapped = true;
            return;
        }
    }
    if (finger == btnFinger && type != 2) {
        if (type == 1) btnFinger = -1;
        return;
    }
    TouchEvent(type, finger, x, y);
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    void* ped = FindPlayerPed ? FindPlayerPed(-1) : nullptr;
    bool driving = FindPlayerVehicle && FindPlayerVehicle(-1, false);

    if (ready && ped && !driving) {
        CVector* pos = Position(ped);
        CVector s; float h;
        nearWall = FindWall(*pos, s, h);
        if (tapped) {
            tapped = false;
            if (inCover) { inCover = false; StopLean(ped); }
            else if (nearWall) inCover = FindWall(*pos, spot, heading);
        }
        if (inCover) {
            void* pad = GetPad ? GetPad(0) : nullptr;
            bool moving = pad && WalkX && WalkY && (abs(WalkX(pad)) > 40 || abs(WalkY(pad)) > 40);
            bool aiming = pad && GetTarget && GetTarget(pad);
            float dx = pos->x - spot.x, dy = pos->y - spot.y;
            if (moving || dx * dx + dy * dy > 9.0f) { inCover = false; StopLean(ped); }
            else if (aiming) StopLean(ped);
            else { pos->x = spot.x; pos->y = spot.y; Face(ped, heading); PlayLean(ped); }
        }
    } else {
        inCover = nearWall = animOn = false;
        tapped = false;
    }

    CRGBA color = !ready ? CRGBA{ 220, 40, 40, 220 }
                : inCover ? CRGBA{ 40, 200, 90, 220 }
                : nearWall ? CRGBA{ 0, 0, 0, 220 }
                           : CRGBA{ 0, 0, 0, 130 };
    CRect b = Button();
    DrawRect(b, color);

    float sz = rs->h * 0.06f;
    CRect k = { b.left, b.bottom + sz * 0.3f, b.left + sz, b.bottom + sz * 1.3f };
    DrawRect(k, GetAssoc ? CRGBA{ 40, 200, 90, 255 } : CRGBA{ 220, 40, 40, 255 });
}

#define LOAD(var, name) *(void**)&var = (void*)aml->GetSym(lib, name)

extern "C" void OnModLoad() {
    void* lib = aml->GetLibHandle("libGTASA.so");
    if (!lib) return;

    LOAD(DrawRect, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
    LOAD(FindPlayerPed, "_Z13FindPlayerPedi");
    LOAD(FindPlayerVehicle, "_Z17FindPlayerVehicleib");
    LOAD(LineOfSight, "_ZN6CWorld18ProcessLineOfSightERK7CVectorS2_R9CColPointRP7CEntitybbbbbbbb");
    LOAD(GetPad, "_ZN4CPad6GetPadEi");
    LOAD(GetTarget, "_ZN4CPad9GetTargetEv");
    LOAD(WalkX, "_ZN4CPad19GetPedWalkLeftRightEv");
    LOAD(WalkY, "_ZN4CPad16GetPedWalkUpDownEv");
    LOAD(rs, "RsGlobal");
    LOAD(GetBlock, "_ZN12CAnimManager17GetAnimationBlockEPKc");
    LOAD(GetBlockIndex, "_ZN12CAnimManager22GetAnimationBlockIndexEPKc");
    LOAD(RequestModel, "_ZN10CStreaming12RequestModelEii");
    LOAD(LoadModels, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    LOAD(GetAnim, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock");
    LOAD(BlendHier, "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif");
    LOAD(BlendId, "_ZN12CAnimManager14BlendAnimationEP7RpClumpijf");
    LOAD(GetAssoc, "_Z28RpAnimBlendClumpGetAssociationP7RpClumpPKc");

    void* hud = (void*)aml->GetSym(lib, "_ZN4CHud4DrawEv");
    void* touch = (void*)aml->GetSym(lib, "_Z14AND_TouchEventiiii");
    ready = FindPlayerPed && LineOfSight && touch && rs;

    if (touch) HOOK(TouchEvent, touch);
    if (DrawRect && rs && hud) HOOK(HudDraw, hud);
}
