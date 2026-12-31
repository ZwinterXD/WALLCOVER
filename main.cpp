#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

MYMOD(net.gw.wallcover, WallCover, 0.1, gw)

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

static bool inCover = false, nearWall = false;
static int btnFinger = -1;
static CVector spot;
static float heading = 0;

static void Log(const char* text, const char* mode) {
    FILE* f = fopen("/sdcard/Android/data/com.rockstargames.gtasa/files/wallcover.txt", mode);
    if (f) { fprintf(f, "%s\n", text); fclose(f); }
}

// posisi entity (layout GTA SA 32-bit)
static CVector* Position(void* e) {
    uint8_t* base = (uint8_t*)e;
    uint8_t* matrix = *(uint8_t**)(base + 0x14);
    return matrix ? (CVector*)(matrix + 0x30) : (CVector*)(base + 0x04);
}

static CRect Button() {
    float w = (float)rs->w, h = (float)rs->h;
    return { w * 0.62f, h * 0.36f, w * 0.62f + h * 0.13f, h * 0.49f };
}

// cari tembok terdekat di 8 arah
static bool FindWall(const CVector& p, CVector& outSpot, float& outHeading) {
    float best = 99.0f;
    for (int i = 0; i < 8; i++) {
        float a = i * 0.785398f;
        CVector end = { p.x + cosf(a) * 1.2f, p.y + sinf(a) * 1.2f, p.z };
        ColPoint cp; void* ent = nullptr;
        if (!LineOfSight(p, end, cp, ent, true, false, false, true, false, false, false, false)) continue;
        if (fabsf(cp.normal.z) > 0.3f) continue;  // bukan tembok tegak
        float dx = cp.point.x - p.x, dy = cp.point.y - p.y;
        float d = sqrtf(dx * dx + dy * dy);
        if (d >= best) continue;
        best = d;
        outSpot = { cp.point.x + cp.normal.x * 0.35f, cp.point.y + cp.normal.y * 0.35f, p.z };
        outHeading = atan2f(-cp.normal.x, cp.normal.y);  // punggung ke tembok
    }
    return best < 99.0f;
}

static void Face(void* ped, float h) {
    // rotasi CPed 32-bit v2.00: current 0x560, target 0x564
    *(float*)((uint8_t*)ped + 0x560) = h;
    *(float*)((uint8_t*)ped + 0x564) = h;
    SetHeading(ped, h);
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    void* ped = FindPlayerPed(-1);
    if (!ped || FindPlayerVehicle(-1, false)) { inCover = nearWall = false; return; }

    CVector* pos = Position(ped);
    CVector s; float h;
    nearWall = FindWall(*pos, s, h);

    if (inCover) {
        float dx = pos->x - spot.x, dy = pos->y - spot.y;
        if (dx * dx + dy * dy > 9.0f) inCover = false;   // teleport / mati
        else if (!GetTarget(GetPad(0))) {                // lagi bidik = bebas nembak
            pos->x = spot.x;
            pos->y = spot.y;
            Face(ped, heading);
        }
    }

    if (nearWall || inCover) {
        CRGBA color = inCover ? CRGBA{ 40, 200, 90, 200 } : CRGBA{ 0, 0, 0, 150 };
        CRect b = Button();
        DrawRect(b, color);
    }
}

// type: 1 = lepas, 2 = tekan, 3 = geser
DECL_HOOKv(TouchEvent, int type, int finger, int x, int y) {
    if (type == 2 && (nearWall || inCover)) {
        CRect b = Button();
        if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
            btnFinger = finger;
            void* ped = FindPlayerPed(-1);
            if (inCover) inCover = false;
            else if (ped) inCover = FindWall(*Position(ped), spot, heading);
            return;
        }
    }
    if (finger == btnFinger) {
        if (type == 1) btnFinger = -1;
        if (type != 2) return;
    }
    TouchEvent(type, finger, x, y);
}

static void* Sym(void* lib, const char* name) {
    void* p = (void*)aml->GetSym(lib, name);
    if (!p) { Log("tidak ketemu:", "a"); Log(name, "a"); }
    return p;
}

extern "C" void OnModLoad() {
    Log("loaded 0.1", "w");
    void* lib = aml->GetLibHandle("libGTASA.so");
    if (!lib) { Log("lib tidak ketemu", "a"); return; }

    *(void**)&DrawRect = Sym(lib, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
    *(void**)&FindPlayerPed = Sym(lib, "_Z13FindPlayerPedi");
    *(void**)&FindPlayerVehicle = Sym(lib, "_Z17FindPlayerVehicleib");
    *(void**)&LineOfSight = Sym(lib, "_ZN6CWorld18ProcessLineOfSightERK7CVectorS2_R9CColPointRP7CEntitybbbbbbbb");
    *(void**)&SetHeading = Sym(lib, "_ZN10CPlaceable10SetHeadingEf");
    *(void**)&GetPad = Sym(lib, "_ZN4CPad6GetPadEi");
    *(void**)&GetTarget = Sym(lib, "_ZN4CPad9GetTargetEv");
    rs = (RsGlobalT*)Sym(lib, "RsGlobal");
    void* hud = Sym(lib, "_ZN4CHud4DrawEv");
    void* touch = Sym(lib, "_Z14AND_TouchEventiiii");

    if (!DrawRect || !FindPlayerPed || !FindPlayerVehicle || !LineOfSight || !SetHeading ||
        !GetPad || !GetTarget || !rs || !hud || !touch) return;
    HOOK(HudDraw, hud);
    HOOK(TouchEvent, touch);
    Log("hook terpasang", "a");
}
