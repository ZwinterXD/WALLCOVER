#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

MYMOD(net.gw.wallcover, WallCover, 0.4, gw)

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
static void (*SetHeading)(void*, float);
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

static void (*FontScale)(float);
static void (*FontColor)(CRGBA);
static void (*FontStyle)(uint8_t);
static void (*FontAlign)(uint8_t);
static void (*FontPrint)(float, float, uint16_t*);
static void (*ToGxt)(const char*, uint16_t*);

static bool ready = false, inCover = false, nearWall = false, animOn = false;
static volatile bool tapped = false;
static int btnFinger = -1;
static CVector spot;
static float heading = 0;

static void Log(const char* text, const char* mode) {
    FILE* f = fopen("/sdcard/Android/data/com.rockstargames.gtasa/files/wallcover.txt", mode);
    if (f) { fprintf(f, "%s\n", text); fclose(f); }
}

static void Step(const char* s) {
    static int n = 0;
    if (n < 14) { Log(s, "a"); n++; }
}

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
        float dx = cp.point.x - p.x, dy = cp.point.y - p.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= best) continue;
        best = d;
        outSpot = { cp.point.x + cp.normal.x * 0.35f, cp.point.y + cp.normal.y * 0.35f, p.z };
        outHeading = atan2f(-cp.normal.x, cp.normal.y);
    }
    return best < 99.0f;
}

static void Face(void* ped, float h) {
    *(float*)((uint8_t*)ped + 0x560) = h;
    *(float*)((uint8_t*)ped + 0x564) = h;
    SetHeading(ped, h);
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
    if (!ped || !BlendId) return;
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (clump) BlendId(clump, 0, 3, 8.0f);
}

static void Label(const char* text) {
    if (!FontScale || !FontColor || !FontStyle || !FontAlign || !FontPrint || !ToGxt) return;
    uint16_t gxt[32] = { 0 };
    ToGxt(text, gxt);
    CRect b = Button();
    CRGBA white = { 255, 255, 255, 255 };
    FontScale(rs->h / 900.0f);
    FontColor(white);
    FontStyle(1);
    FontAlign(1);
    FontPrint(b.left + rs->h * 0.02f, b.top + rs->h * 0.03f, gxt);
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    Step("1 masuk");
    void* ped = FindPlayerPed ? FindPlayerPed(-1) : nullptr;
    bool driving = FindPlayerVehicle && FindPlayerVehicle(-1, false);

    if (ready && ped && !driving) {
        Step("2 ped ok");
        CVector* pos = Position(ped);
        CVector s; float h;
        Step("3 posisi ok");
        nearWall = FindWall(*pos, s, h);
        Step("4 wall ok");
        if (tapped) {
            tapped = false;
            if (inCover) { inCover = false; StopLean(ped); }
            else if (nearWall) inCover = FindWall(*pos, spot, heading);
        }
        if (inCover) {
            float dx = pos->x - spot.x, dy = pos->y - spot.y;
            bool aiming = GetPad && GetTarget && GetTarget(GetPad(0));
            if (dx * dx + dy * dy > 9.0f) { inCover = false; StopLean(ped); }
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
    Step("5 rect");
    DrawRect(b, color);
    Step("6 label");
    Label(inCover ? "KELUAR" : "WALLCOVER");
    Step("7 selesai");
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

static void* Sym(void* lib, const char* name) {
    void* p = (void*)aml->GetSym(lib, name);
    if (!p) { Log("tidak ketemu:", "a"); Log(name, "a"); }
    return p;
}

#define LOAD(var, name) *(void**)&var = Sym(lib, name)

extern "C" void OnModLoad() {
    Log("loaded 0.4", "w");
    Log(sizeof(void*) == 8 ? "64-bit" : "32-bit", "a");
    void* lib = aml->GetLibHandle("libGTASA.so");
    if (!lib) { Log("lib tidak ketemu", "a"); return; }

    LOAD(DrawRect, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
    LOAD(FindPlayerPed, "_Z13FindPlayerPedi");
    LOAD(FindPlayerVehicle, "_Z17FindPlayerVehicleib");
    LOAD(LineOfSight, "_ZN6CWorld18ProcessLineOfSightERK7CVectorS2_R9CColPointRP7CEntitybbbbbbbb");
    LOAD(SetHeading, "_ZN10CPlaceable10SetHeadingEf");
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
    LOAD(FontScale, "_ZN5CFont8SetScaleEf");
    LOAD(FontColor, "_ZN5CFont8SetColorE5CRGBA");
    LOAD(FontStyle, "_ZN5CFont12SetFontStyleEh");
    LOAD(FontAlign, "_ZN5CFont14SetOrientationEh");
    LOAD(FontPrint, "_ZN5CFont11PrintStringEffPt");
    LOAD(ToGxt, "_Z14AsciiToGxtCharPKcPt");

    void* hud = Sym(lib, "_ZN4CHud4DrawEv");
    void* touch = Sym(lib, "_Z14AND_TouchEventiiii");
    ready = FindPlayerPed && LineOfSight && SetHeading && touch && rs;

    if (DrawRect && rs && hud) HOOK(HudDraw, hud);
    if (touch) HOOK(TouchEvent, touch);
    Log(ready ? "siap" : "ada fungsi hilang", "a");
}
