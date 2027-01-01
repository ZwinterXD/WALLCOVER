#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

MYMOD(net.gw.wallcover, WallCover, 0.12, gw)

// BGUN = senjata panjang, HGUN = pistol, MELEE = tangan kosong
#define GAYA "BGUN"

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
static RsGlobalT* rs;
static void* (*GetBlock)(const char*);
static int (*GetBlockIndex)(const char*);
static void (*RequestModel)(int, int);
static void (*LoadModels)(bool);
static void* (*GetAnim)(const char*, const void*);
static void* (*BlendHier)(void*, void*, int, float);
static void* (*BlendId)(void*, int, unsigned int, float);

static bool ready = false, inCover = false, nearWall = false, animOn = false, animOk = true;
static volatile bool tapped = false;
static volatile int stickDX = 0, stickDY = 0;
static int btnFinger = -1, stickFinger = -1, startX = 0, startY = 0;
static CVector spot;
static float nX = 0, nY = 0;

static CVector* Position(void* e) {
    uint8_t* base = (uint8_t*)e;
    uint8_t* m = *(uint8_t**)(base + 0x14);
    return m ? (CVector*)(m + 0x30) : (CVector*)(base + 0x04);
}

static CRect Button() {
    float w = (float)rs->w, h = (float)rs->h;
    return { w * 0.22f, h * 0.04f, w * 0.22f + h * 0.28f, h * 0.14f };
}

static bool Probe(const CVector& p, float dirX, float dirY, float len,
                  CVector& hit, float& outX, float& outY) {
    CVector end = { p.x + dirX * len, p.y + dirY * len, p.z };
    ColPoint cp; void* ent = nullptr;
    if (!LineOfSight(p, end, cp, ent, true, false, false, true, false, false, false, false)) return false;
    if (fabsf(cp.normal.z) > 0.3f) return false;
    float x = cp.normal.x, y = cp.normal.y;
    float l = sqrtf(x * x + y * y);
    if (l < 0.01f) return false;
    x /= l; y /= l;
    if (x * (p.x - cp.point.x) + y * (p.y - cp.point.y) < 0) { x = -x; y = -y; }
    hit = cp.point; outX = x; outY = y;
    return true;
}

static bool FindWall(const CVector& p) {
    float best = 99.0f;
    for (int i = 0; i < 16; i++) {
        float a = i * 0.392699f, x, y;
        CVector hit;
        if (!Probe(p, cosf(a), sinf(a), 1.5f, hit, x, y)) continue;
        float d = hypotf(hit.x - p.x, hit.y - p.y);
        if (d >= best) continue;
        best = d;
        if (!inCover) {
            nX = x; nY = y;
            spot = { hit.x + x * 0.35f, hit.y + y * 0.35f, p.z };
        }
    }
    return best < 99.0f;
}

static void Face(void* ped) {
    uint8_t* base = (uint8_t*)ped;
    float h = atan2f(-nX, nY);
    *(float*)(base + 0x558) = h;
    *(float*)(base + 0x55C) = h;
    uint8_t* m = *(uint8_t**)(base + 0x14);
    if (!m) return;
    *(CVector*)(m + 0x00) = { cosf(h), sinf(h), 0.0f };
    *(CVector*)(m + 0x10) = { -sinf(h), cosf(h), 0.0f };
    *(CVector*)(m + 0x20) = { 0.0f, 0.0f, 1.0f };
}

static void Play(void* ped, const char* name) {
    animOk = false;
    uint8_t* block = (uint8_t*)GetBlock("brs_cover");
    if (!block) return;
    if (!block[0x10]) {
        int index = GetBlockIndex("brs_cover");
        if (index < 0) return;
        RequestModel(25575 + index, 8);
        LoadModels(false);
        if (!block[0x10]) return;
    }
    void* anim = GetAnim(name, block);
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (!anim || !clump) return;
    BlendHier(clump, anim, 2, 4.0f);
    animOk = animOn = true;
}

static void Stop(void* ped) {
    if (!animOn) return;
    animOn = false;
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (clump) BlendId(clump, 0, 3, 8.0f);
}

DECL_HOOKv(TouchEvent, int type, int finger, int x, int y) {
    if (ready) {
        if (type == 2) {
            CRect b = Button();
            if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
                btnFinger = finger;
                tapped = true;
                return;
            }
            if (x < rs->w * 0.4f && y > rs->h * 0.4f) {
                stickFinger = finger; startX = x; startY = y;
            }
        }
        if (finger == btnFinger && type != 2) {
            if (type == 1) btnFinger = -1;
            return;
        }
        if (finger == stickFinger) {
            if (type == 1) { stickFinger = -1; stickDX = stickDY = 0; }
            else { stickDX = x - startX; stickDY = y - startY; }
        }
    }
    TouchEvent(type, finger, x, y);
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    void* ped = FindPlayerPed ? FindPlayerPed(-1) : nullptr;
    bool driving = FindPlayerVehicle && FindPlayerVehicle(-1, false);

    if (ready && ped && !driving) {
        CVector* pos = Position(ped);
        nearWall = FindWall(*pos);
        if (tapped) {
            tapped = false;
            if (inCover) { inCover = false; Stop(ped); }
            else inCover = nearWall;
        }
        if (inCover) {
            int dx = stickDX, dy = stickDY;
            int batas = rs->h / 20;
            void* pad = GetPad ? GetPad(0) : nullptr;
            bool aiming = pad && GetTarget && GetTarget(pad);
            bool keluar = dy > batas * 2 && dy > abs(dx);

            if (keluar || hypotf(pos->x - spot.x, pos->y - spot.y) > 3.0f) {
                inCover = false; Stop(ped);
            } else if (aiming) {
                Stop(ped);
            } else {
                const char* anim = GAYA "_IDLE";
                int side = dx > batas ? 1 : dx < -batas ? -1 : 0;
                if (side) {
                    CVector next = { spot.x - nY * side * 0.02f, spot.y + nX * side * 0.02f, pos->z };
                    CVector hit; float x, y;
                    if (Probe(next, -nX, -nY, 0.8f, hit, x, y)) {
                        nX = x; nY = y;
                        spot = { hit.x + x * 0.35f, hit.y + y * 0.35f, pos->z };
                        anim = side > 0 ? GAYA "_L" : GAYA "_R";
                    }
                }
                pos->x = spot.x; pos->y = spot.y;
                Face(ped);
                Play(ped, anim);
            }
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

    float u = rs->h * 0.04f;
    if (!ready) {   // diagnosis fungsi yang hilang
        void* cek[9] = { (void*)GetBlock, (void*)GetBlockIndex, (void*)RequestModel,
                         (void*)LoadModels, (void*)GetAnim, (void*)BlendHier,
                         (void*)BlendId, (void*)FindPlayerPed, (void*)LineOfSight };
        for (int i = 0; i < 9; i++) {
            float x = b.left + i * u * 1.3f;
            CRect k = { x, b.bottom + u, x + u, b.bottom + u * 2.0f };
            DrawRect(k, cek[i] ? CRGBA{ 40, 200, 90, 255 } : CRGBA{ 220, 40, 40, 255 });
        }
    } else if (!animOk) {   // satu kotak merah = animasi gagal dimuat
        CRect k = { b.left, b.bottom + u, b.left + u, b.bottom + u * 2.0f };
        DrawRect(k, CRGBA{ 220, 40, 40, 255 });
    }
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
    LOAD(rs, "RsGlobal");
    LOAD(GetBlock, "_ZN12CAnimManager17GetAnimationBlockEPKc");
    LOAD(GetBlockIndex, "_ZN12CAnimManager22GetAnimationBlockIndexEPKc");
    LOAD(RequestModel, "_ZN10CStreaming12RequestModelEii");
    LOAD(LoadModels, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    LOAD(GetAnim, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock");
    LOAD(BlendHier, "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif");
    LOAD(BlendId, "_ZN12CAnimManager14BlendAnimationEP7RpClumpijf");

    void* hud = (void*)aml->GetSym(lib, "_ZN4CHud4DrawEv");
    void* touch = (void*)aml->GetSym(lib, "_Z14AND_TouchEventiiii");
    ready = DrawRect && FindPlayerPed && LineOfSight && rs && GetBlock && GetBlockIndex &&
            RequestModel && LoadModels && GetAnim && BlendHier && BlendId;

    if (touch) HOOK(TouchEvent, touch);
    if (DrawRect && rs && hud) HOOK(HudDraw, hud);
}
