#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <time.h>

MYMOD(net.gw.wallcover, WallCover, 1.0, gw)

#define JARAK 0.55f    // nembus = naikkan, melayang = turunkan
#define LANGKAH 0.020f // kecepatan badan
#define KAKI 0.25f     // kecepatan kaki
#define HALUS 0.12f    // kelembutan (0.05 - 0.3)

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
static RsGlobalT* rs;
static void* (*GetBlock)(const char*);
static int (*GetBlockIndex)(const char*);
static void (*RequestModel)(int, int);
static void (*LoadModels)(bool);
static void* (*GetAnim)(const char*, const void*);
static void* (*BlendHier)(void*, void*, int, float);
static void (*UpdateRwFrame)(void*);
static void* theCamera;

static bool ready = false, inCover = false, nearWall = false, membidik = false;
static bool animOk = true, kameraHook = false;
static const char* blokAktif = nullptr;
static const char* namaAktif = nullptr;
static volatile bool tapped = false, bidik = false;
static volatile int stickDX = 0;
static int btnFinger = -1, stickFinger = -1, aimFinger = -1, startX = 0;
static int arahStick = 0, tepiPakai = 0, tepiBaru = 0, tepiHitung = 0;
static CVector spot, cur, titikTepi;
static float nX = 0, nY = 0, laju = 0, hadap = 0;

static long Ms() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static CVector* Position(void* e) {
    uint8_t* base = (uint8_t*)e;
    uint8_t* m = *(uint8_t**)(base + 0x14);
    return m ? (CVector*)(m + 0x30) : (CVector*)(base + 0x04);
}

static CRect Button() {
    float w = (float)rs->w, h = (float)rs->h;
    return { w * 0.02f, h * 0.27f, w * 0.02f + h * 0.12f, h * 0.39f };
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
            spot = { hit.x + x * JARAK, hit.y + y * JARAK, p.z };
        }
    }
    return best < 99.0f;
}

// jaga jarak dari bagian tembok yang paling menonjol
static void Rapatkan(float porsi) {
    const float tinggi[4] = { -0.75f, -0.4f, 0.0f, 0.4f };
    float celah = 99.0f, x, y;
    for (int i = 0; i < 4; i++) {
        CVector q = { spot.x, spot.y, spot.z + tinggi[i] }, hit;
        if (Probe(q, -nX, -nY, JARAK + 0.5f, hit, x, y))
            celah = fminf(celah, (q.x - hit.x) * nX + (q.y - hit.y) * nY);
    }
    if (celah > 90.0f) return;
    float e = JARAK - celah;
    if (fabsf(e) < 0.03f) return;        // sudah pas, jangan digoyang
    float k = e > 0 ? porsi : porsi * 0.3f;
    spot.x += nX * e * k;
    spot.y += nY * e * k;
}

static int CariTepi(float z, CVector& out) {
    for (float d = 0.3f; d <= 0.9f; d += 0.15f) {
        for (int s = -1; s <= 1; s += 2) {
            float tx = -nY * s, ty = nX * s, x, y;
            CVector hit;
            CVector c = { spot.x + tx * d, spot.y + ty * d, z };
            if (!Probe(c, -nX, -nY, JARAK + 0.45f, hit, x, y) &&
                !Probe(spot, tx, ty, d + 0.35f, hit, x, y)) {
                out = { c.x + tx * 0.35f, c.y + ty * 0.35f, z };
                return s;
            }
        }
    }
    return 0;
}

static void Glide(CVector* pos, const CVector& to) {
    float dx = to.x - cur.x, dy = to.y - cur.y, d = hypotf(dx, dy);
    float step = fminf(0.06f, fmaxf(0.006f, d * HALUS * 1.5f));
    if (d <= step) { cur.x = to.x; cur.y = to.y; }
    else { cur.x += dx / d * step; cur.y += dy / d * step; }
    pos->x = cur.x; pos->y = cur.y;
}

static void Face(void* ped, float h) {
    uint8_t* base = (uint8_t*)ped;
    *(float*)(base + 0x558) = h;
    *(float*)(base + 0x55C) = h;
    uint8_t* m = *(uint8_t**)(base + 0x14);
    if (!m) return;
    *(CVector*)(m + 0x00) = { cosf(h), sinf(h), 0.0f };
    *(CVector*)(m + 0x10) = { -sinf(h), cosf(h), 0.0f };
    *(CVector*)(m + 0x20) = { 0.0f, 0.0f, 1.0f };
}

static void Putar(void* ped, float target) {
    float beda = atan2f(sinf(target - hadap), cosf(target - hadap));
    hadap += beda * HALUS;
    Face(ped, hadap);
}

static void Diam(void* ped) {
    float* v = (float*)((uint8_t*)ped + 0x48);
    v[0] = v[1] = 0.0f;
}

static uint8_t* Blend(void* ped, const char* blok, const char* name) {
    uint8_t* block = (uint8_t*)GetBlock(blok);
    if (!block || !GetBlockIndex || !RequestModel || !LoadModels) return nullptr;
    if (!block[0x10]) {
        int index = GetBlockIndex(blok);
        if (index < 0) return nullptr;
        RequestModel(25575 + index, 8);
        LoadModels(false);
        if (!block[0x10]) return nullptr;
    }
    void* anim = GetAnim(name, block);
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (!anim || !clump) return nullptr;
    return (uint8_t*)BlendHier(clump, anim, 2, 3.0f);
}

static void Play(void* ped, const char* blok, const char* name, float speed) {
    uint8_t* a = Blend(ped, blok, name);
    animOk = a != nullptr;
    if (!a) return;
    *(float*)(a + 0x24) = speed;
    float bobot = *(float*)(a + 0x18) + 0.10f;
    *(float*)(a + 0x18) = bobot > 1.0f ? 1.0f : bobot;
    *(float*)(a + 0x1C) = 0.0f;
    *(uint16_t*)(a + 0x2E) = (*(uint16_t*)(a + 0x2E) & ~0x4) | 0x3;
    blokAktif = blok; namaAktif = name;
}

static void Stop(void* ped) {
    if (!namaAktif || !ped) return;
    uint8_t* a = Blend(ped, blokAktif, namaAktif);
    namaAktif = nullptr;
    if (!a) return;
    *(float*)(a + 0x1C) = -4.0f;
    *(uint16_t*)(a + 0x2E) |= 0x4;
}

// kiri/kanan mengikuti arah layar, dikunci selama analog ditahan
static int ArahLayar(const CVector* pos, int mentah) {
    if (!mentah) { arahStick = 0; return 0; }
    if (!arahStick) {
        arahStick = 1;
        if (theCamera) {
            CVector* cam = Position(theCamera);
            float vx = pos->x - cam->x, vy = pos->y - cam->y;
            if (vy * -nY + -vx * nX < 0) arahStick = -1;
        }
    }
    return mentah * arahStick;
}

static void Update() {
    void* ped = FindPlayerPed(-1);
    bool driving = FindPlayerVehicle && FindPlayerVehicle(-1, false);
    if (!ped || driving) {
        inCover = nearWall = membidik = false;
        bidik = false; tapped = false;
        namaAktif = nullptr; laju = 0;
        return;
    }
    CVector* pos = Position(ped);
    nearWall = FindWall(*pos);

    if (tapped) {
        tapped = false;
        if (inCover) {
            inCover = membidik = false; bidik = false; laju = 0;
            Stop(ped);
        } else if (nearWall) {
            inCover = true; bidik = false; cur = *pos; laju = 0;
            arahStick = tepiPakai = tepiBaru = tepiHitung = 0;
            hadap = *(float*)((uint8_t*)ped + 0x558);
            Rapatkan(1.0f);
        }
    }
    if (inCover && hypotf(pos->x - cur.x, pos->y - cur.y) > 3.0f) {
        inCover = membidik = false; bidik = false; laju = 0;
        Stop(ped);
    }
    if (!inCover) return;

    if (bidik) {
        if (!membidik) {
            membidik = true;
            cur = *pos; laju = 0;
            Stop(ped);
            tepiPakai = CariTepi(pos->z, titikTepi);
            if (tepiPakai) Face(ped, atan2f(nX, -nY));
        }
        if (tepiPakai) { Glide(pos, titikTepi); Diam(ped); }
        else cur = *pos;
        if (UpdateRwFrame) UpdateRwFrame(ped);
        return;
    }

    if (membidik) {
        membidik = false;
        cur = *pos;
        arahStick = 0;
        hadap = *(float*)((uint8_t*)ped + 0x558);
    }
    int dx = stickDX, batas = rs->h / 20;
    int side = ArahLayar(pos, dx > batas ? 1 : dx < -batas ? -1 : 0);

    laju += (side * LANGKAH - laju) * HALUS;
    bool geser = false;
    if (fabsf(laju) > 0.004f) {
        CVector next = { spot.x - nY * laju, spot.y + nX * laju, pos->z };
        CVector hit; float x, y;
        if (Probe(next, -nX, -nY, JARAK + 0.45f, hit, x, y)) {
            nX += (x - nX) * 0.08f; nY += (y - nY) * 0.08f;
            float l = hypotf(nX, nY);
            nX /= l; nY /= l;
            spot = next;
            geser = true;
        } else {
            laju = 0;
        }
    }
    spot.z = pos->z;
    Rapatkan(0.15f);
    Glide(pos, spot);
    Diam(ped);
    Putar(ped, atan2f(-nX, nY));

    if (geser) {
        float kaki = KAKI * fmaxf(0.6f, fabsf(laju) / LANGKAH);
        Play(ped, "brs_cover", laju > 0 ? "BGUN_L" : "BGUN_R", kaki);
    } else {
        CVector tmp;
        int tepi = CariTepi(pos->z, tmp);
        // ganti pose hanya kalau hasilnya stabil
        if (tepi != tepiBaru) { tepiBaru = tepi; tepiHitung = 0; }
        else if (tepiHitung < 12) tepiHitung++;
        else tepiPakai = tepi;
        if (tepiPakai) Play(ped, "brs_cover", tepiPakai > 0 ? "PEEK_L" : "PEEK_R", 1.0f);
        if (!tepiPakai || !animOk) Play(ped, "gangs", "leanIDLE", 1.0f);
    }
    if (UpdateRwFrame) UpdateRwFrame(ped);
}

DECL_HOOK(int16_t, WalkX, void* pad) { return inCover ? 0 : WalkX(pad); }
DECL_HOOK(int16_t, WalkY, void* pad) { return inCover ? 0 : WalkY(pad); }

DECL_HOOKv(CamProcess, void* cam) {
    if (ready) Update();
    CamProcess(cam);
}

DECL_HOOKv(TouchEvent, int type, int finger, int x, int y) {
    if (ready) {
        bool diBidik = x > rs->w * 0.90f && y > rs->h * 0.61f && y < rs->h * 0.77f;
        if (type == 2) {
            CRect b = Button();
            if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
                btnFinger = finger;
                static long terakhir = 0;
                if (Ms() - terakhir > 500) { terakhir = Ms(); tapped = true; }
                return;
            }
            if (inCover && diBidik) aimFinger = finger;
            if (x < rs->w * 0.4f && y > rs->h * 0.4f) { stickFinger = finger; startX = x; }
        }
        if (finger == btnFinger && type != 2) {
            if (type == 1) btnFinger = -1;
            return;
        }
        if (type == 1 && finger == aimFinger) {   // ganti saat jari diangkat
            aimFinger = -1;
            if (inCover && diBidik) bidik = !bidik;
        }
        if (finger == stickFinger) {
            if (type == 1) { stickFinger = -1; stickDX = 0; }
            else stickDX = x - startX;
        }
    }
    TouchEvent(type, finger, x, y);
}

DECL_HOOKv(HudDraw) {
    HudDraw();
    if (!ready) return;
    if (!kameraHook) Update();

    CRGBA dasar = inCover ? CRGBA{ 40, 200, 90, 200 }
                : nearWall ? CRGBA{ 0, 0, 0, 200 }
                           : CRGBA{ 0, 0, 0, 100 };
    CRGBA putih = { 255, 255, 255, 230 };
    CRect b = Button();
    DrawRect(b, dasar);

    // ikon pagar (#)
    float s = b.right - b.left, t = s * 0.08f;
    for (int i = 0; i < 2; i++) {
        float f = i ? 0.62f : 0.30f;
        CRect tegak = { b.left + s * f, b.top + s * 0.18f, b.left + s * f + t, b.bottom - s * 0.18f };
        CRect datar = { b.left + s * 0.18f, b.top + s * f, b.right - s * 0.18f, b.top + s * f + t };
        DrawRect(tegak, putih);
        DrawRect(datar, putih);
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
    LOAD(rs, "RsGlobal");
    LOAD(GetBlock, "_ZN12CAnimManager17GetAnimationBlockEPKc");
    LOAD(GetBlockIndex, "_ZN12CAnimManager22GetAnimationBlockIndexEPKc");
    LOAD(RequestModel, "_ZN10CStreaming12RequestModelEii");
    LOAD(LoadModels, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    LOAD(GetAnim, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock");
    LOAD(BlendHier, "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif");
    LOAD(UpdateRwFrame, "_ZN7CEntity13UpdateRwFrameEv");
    LOAD(theCamera, "TheCamera");

    void* hud = (void*)aml->GetSym(lib, "_ZN4CHud4DrawEv");
    void* cam = (void*)aml->GetSym(lib, "_ZN7CCamera7ProcessEv");
    void* touch = (void*)aml->GetSym(lib, "_Z14AND_TouchEventiiii");
    void* wx = (void*)aml->GetSym(lib, "_ZN4CPad19GetPedWalkLeftRightEv");
    void* wy = (void*)aml->GetSym(lib, "_ZN4CPad16GetPedWalkUpDownEv");
    ready = DrawRect && FindPlayerPed && LineOfSight && rs && GetBlock && GetAnim && BlendHier;

    if (wx) HOOK(WalkX, wx);
    if (wy) HOOK(WalkY, wy);
    if (cam) { HOOK(CamProcess, cam); kameraHook = true; }
    if (touch) HOOK(TouchEvent, touch);
    if (DrawRect && rs && hud) HOOK(HudDraw, hud);
}
