#include <mod/amlmod.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

MYMOD(net.gw.wallcover, WallCover, 0.15, gw)

#define GAYA "BGUN"       // BGUN / HGUN / MELEE
#define JARAK 0.5f        // jarak dari tembok
#define LAJU 0.07f        // kecepatan meluncur per frame
#define MAJU_BIDIK 2.5f   // maju dari tembok saat bidik

struct CVector { float x, y, z; };
struct CRect { float left, top, right, bottom; };
struct CRGBA { uint8_t r, g, b, a; };
struct RsGlobalT { const char* name; int w, h; };
struct ColPoint { CVector point; float pad; CVector normal; uint8_t rest[64]; };
struct RwMem { uint8_t* start; uint32_t length; };

static void (*DrawRect)(const CRect&, const CRGBA&);
static void* (*FindPlayerPed)(int);
static void* (*FindPlayerVehicle)(int, bool);
static bool (*LineOfSight)(const CVector&, const CVector&, ColPoint&, void*&,
                           bool, bool, bool, bool, bool, bool, bool, bool);
static void* (*GetPad)(int);
static int (*GetTarget)(void*, bool);
static RsGlobalT* rs;
static void* (*GetBlock)(const char*);
static void* (*GetAnim)(const char*, const void*);
static void* (*BlendHier)(void*, void*, int, float);
static void* (*StreamOpen)(int, int, const void*);
static int (*StreamClose)(void*, void*);
static void (*LoadAnim)(void*, bool, const char (*)[32]);

static bool ready = false, inCover = false, nearWall = false;
static bool animOk = true, fileAda = false, membidik = false, sampai = false;
static uint8_t* assoc = nullptr;
static volatile bool tapped = false;
static volatile int stickDX = 0;
static int btnFinger = -1, stickFinger = -1, startX = 0, arah = 1;
static CVector spot, cur, titikBidik;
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
            spot = { hit.x + x * JARAK, hit.y + y * JARAK, p.z };
        }
    }
    return best < 99.0f;
}

// titik keluar saat bidik: lewat ujung tembok, atau maju menjauh
static CVector Peek(float z) {
    CVector hit; float x, y;
    for (float d = 0.4f; d <= 1.4f; d += 0.2f) {
        for (int i = 0; i < 2; i++) {
            int s = i ? -arah : arah;
            float tx = -nY * s, ty = nX * s;
            CVector c = { spot.x + tx * d, spot.y + ty * d, z };
            if (!Probe(c, -nX, -nY, JARAK + 0.45f, hit, x, y) &&
                !Probe(spot, tx, ty, d + 0.6f, hit, x, y))
                return { c.x + tx * 0.6f, c.y + ty * 0.6f, z };
        }
    }
    float maju = MAJU_BIDIK;
    if (Probe(spot, nX, nY, maju + 0.3f, hit, x, y))
        maju = fmaxf(0.0f, hypotf(hit.x - spot.x, hit.y - spot.y) - 0.5f);
    return { spot.x + nX * maju, spot.y + nY * maju, z };
}

static bool Glide(CVector* pos, const CVector& to) {
    float dx = to.x - cur.x, dy = to.y - cur.y, d = hypotf(dx, dy);
    bool tiba = d <= LAJU;
    if (tiba) { cur.x = to.x; cur.y = to.y; }
    else { cur.x += dx / d * LAJU; cur.y += dy / d * LAJU; }
    pos->x = cur.x; pos->y = cur.y;
    return tiba;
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

// baca .ifp ke memori, lalu serahkan ke game
static void LoadIfp() {
    char pkg[128] = { 0 }, path[300];
    FILE* f = fopen("/proc/self/cmdline", "r");
    if (!f) return;
    fread(pkg, 1, sizeof(pkg) - 1, f);
    fclose(f);

    const char* pola[2] = {
        "/storage/emulated/0/Android/data/%s/files/wallcover/ifp/brs_cover.ifp",
        "/storage/emulated/0/Android/data/%s/files/wallcover/brs_cover.ifp"
    };
    f = nullptr;
    for (int i = 0; i < 2 && !f; i++) {
        snprintf(path, sizeof(path), pola[i], pkg);
        f = fopen(path, "rb");
    }
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = n > 0 ? (uint8_t*)malloc(n) : nullptr;
    if (data && fread(data, 1, n, f) == (size_t)n) {
        fileAda = true;
        RwMem mem = { data, (uint32_t)n };
        void* s = StreamOpen(3, 1, &mem);   // 3 = dari memori
        if (s) { LoadAnim(s, true, nullptr); StreamClose(s, nullptr); }
    }
    free(data);
    fclose(f);
}

static void Play(void* ped, const char* name) {
    animOk = false;
    static bool dicoba = false;
    if (!dicoba && StreamOpen && StreamClose && LoadAnim) { dicoba = true; LoadIfp(); }
    uint8_t* block = (uint8_t*)GetBlock("brs_cover");
    if (!block || !block[0x10]) return;
    void* anim = GetAnim(name, block);
    void* clump = *(void**)((uint8_t*)ped + 0x18);
    if (!anim || !clump) return;
    assoc = (uint8_t*)BlendHier(clump, anim, 2, 4.0f);
    if (assoc) *(uint16_t*)(assoc + 0x2E) |= 0x3;   // jalan + berulang
    animOk = true;
}

static void Stop() {
    if (!assoc) return;
    *(float*)(assoc + 0x1C) = -8.0f;
    *(uint16_t*)(assoc + 0x2E) |= 0x4;
    assoc = nullptr;
}

static void Keluar() { inCover = membidik = false; Stop(); }

DECL_HOOK(int16_t, WalkX, void* pad) { return inCover ? 0 : WalkX(pad); }
DECL_HOOK(int16_t, WalkY, void* pad) { return inCover ? 0 : WalkY(pad); }

DECL_HOOKv(TouchEvent, int type, int finger, int x, int y) {
    if (ready) {
        if (type == 2) {
            CRect b = Button();
            if (x >= b.left && x <= b.right && y >= b.top && y <= b.bottom) {
                btnFinger = finger;
                tapped = true;
                return;
            }
            if (x < rs->w * 0.4f && y > rs->h * 0.4f) { stickFinger = finger; startX = x; }
        }
        if (finger == btnFinger && type != 2) {
            if (type == 1) btnFinger = -1;
            return;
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
    void* ped = FindPlayerPed ? FindPlayerPed(-1) : nullptr;
    bool driving = FindPlayerVehicle && FindPlayerVehicle(-1, false);
    bool aiming = false;

    if (ready && ped && !driving) {
        CVector* pos = Position(ped);
        nearWall = FindWall(*pos);
        void* pad = GetPad ? GetPad(0) : nullptr;
        aiming = pad && GetTarget && GetTarget(pad, false);

        if (tapped) {
            tapped = false;
            if (inCover) Keluar();
            else if (nearWall) { inCover = true; cur = *pos; }
        }
        // pengaman kalau CJ dipindah jauh
        if (inCover && !membidik && hypotf(pos->x - cur.x, pos->y - cur.y) > 3.0f) Keluar();

        if (inCover && aiming) {
            if (!membidik) {
                membidik = true;
                sampai = false;
                cur = *pos;
                titikBidik = Peek(pos->z);
                Stop();
            }
            if (!sampai) sampai = Glide(pos, titikBidik);
        } else if (inCover) {
            if (membidik) { membidik = false; cur = *pos; }
            int dx = stickDX, batas = rs->h / 20;
            int side = dx > batas ? 1 : dx < -batas ? -1 : 0;
            bool geser = false;
            if (side) {
                arah = side;
                CVector next = { spot.x - nY * side * 0.02f, spot.y + nX * side * 0.02f, pos->z };
                CVector hit; float x, y;
                if (Probe(next, -nX, -nY, JARAK + 0.45f, hit, x, y)) {
                    nX = x; nY = y;
                    spot = { hit.x + x * JARAK, hit.y + y * JARAK, pos->z };
                    geser = true;
                }
            }
            float gx = spot.x - cur.x, gy = spot.y - cur.y;
            const char* anim = GAYA "_IDLE";
            if (geser) anim = side > 0 ? GAYA "_L" : GAYA "_R";
            else if (hypotf(gx, gy) > 0.1f)
                anim = (gx * -nY + gy * nX) >= 0 ? GAYA "_L" : GAYA "_R";
            Glide(pos, spot);
            Face(ped);
            Play(ped, anim);
        }
    } else {
        inCover = nearWall = membidik = false;
        assoc = nullptr;
        tapped = false;
    }

    CRGBA hijau = { 40, 200, 90, 220 }, merah = { 220, 40, 40, 220 };
    CRGBA color = !ready ? merah
                : inCover ? hijau
                : nearWall ? CRGBA{ 0, 0, 0, 220 }
                           : CRGBA{ 0, 0, 0, 130 };
    CRect b = Button();
    DrawRect(b, color);

    float u = rs->h * 0.04f;
    if (aiming) {   // kotak biru = bidikan terdeteksi
        CRect k = { b.right + u * 0.3f, b.top, b.right + u * 1.3f, b.top + u };
        DrawRect(k, CRGBA{ 40, 120, 255, 230 });
    }
    if (!animOk) {  // 1: file terbaca, 2: fungsi lengkap
        bool cek[2] = { fileAda, StreamOpen && StreamClose && LoadAnim };
        for (int i = 0; i < 2; i++) {
            float x = b.left + i * u * 1.3f;
            CRect k = { x, b.bottom + u, x + u, b.bottom + u * 2.0f };
            DrawRect(k, cek[i] ? hijau : merah);
        }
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
    if (!GetTarget) LOAD(GetTarget, "_ZN4CPad9GetTargetEb");
    LOAD(rs, "RsGlobal");
    LOAD(GetBlock, "_ZN12CAnimManager17GetAnimationBlockEPKc");
    LOAD(GetAnim, "_ZN12CAnimManager12GetAnimationEPKcPK10CAnimBlock");
    LOAD(BlendHier, "_ZN12CAnimManager14BlendAnimationEP7RpClumpP19CAnimBlendHierarchyif");
    LOAD(StreamOpen, "_Z12RwStreamOpen12RwStreamType18RwStreamAccessTypePKv");
    LOAD(StreamClose, "_Z13RwStreamCloseP8RwStreamPv");
    LOAD(LoadAnim, "_ZN12CAnimManager12LoadAnimFileEP8RwStreambPA32_c");

    void* hud = (void*)aml->GetSym(lib, "_ZN4CHud4DrawEv");
    void* touch = (void*)aml->GetSym(lib, "_Z14AND_TouchEventiiii");
    void* wx = (void*)aml->GetSym(lib, "_ZN4CPad19GetPedWalkLeftRightEv");
    void* wy = (void*)aml->GetSym(lib, "_ZN4CPad16GetPedWalkUpDownEv");
    ready = DrawRect && FindPlayerPed && LineOfSight && rs && GetBlock && GetAnim && BlendHier;

    if (wx) HOOK(WalkX, wx);
    if (wy) HOOK(WalkY, wy);
    if (touch) HOOK(TouchEvent, touch);
    if (DrawRect && rs && hud) HOOK(HudDraw, hud);
}
