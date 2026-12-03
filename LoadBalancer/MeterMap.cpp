#include "MeterMap.h"
#include "Workers.h"
#include "HashMap.h"
#include "FifoList.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MARK_BUCKETS_PER_STEP 256   // koliko kanti se obradi u jednom zakljucavanju

// Jedno brojilo u mapi. Brojilo se racuna u s_meterCount[target]: kod brojila
// koje miruje target == owner, a kod brojila u seobi to je WR kome ono ide.
typedef struct {
    uint32_t   owner;   // WR koji sada cuva ocitavanja
    uint32_t   home;    // kucni WR = meterId % N
    uint32_t   target;  // kome brojilo pripada posle seobe (== owner kad miruje)
    MeterState state;
} MeterEntry;

static HashMap          s_map;                      // meterId -> MeterEntry*
static FifoList         s_parking;                  // LbMsg* za brojila u seobi, redom kojim su stigli
static CRITICAL_SECTION s_cs;                       // stiti s_map, s_parking i s_meterCount
static uint32_t         s_meterCount[MAX_WORKERS];  // broj brojila po WR-u (za izbor najmanje opterecenog)
static bool             s_ready = false;

// Merenje najduzeg drzanja kriticne sekcije (QueryPerformanceCounter).
static LARGE_INTEGER    s_freq;
static LARGE_INTEGER    s_lockedAt;
static LONGLONG         s_maxHoldTicks = 0;

// ---------------------------------------------------------------------------
// Pomocne funkcije (sve se zovu pod kriticnom sekcijom mape)
// ---------------------------------------------------------------------------

// Zakljuca mapu i zapamti trenutak zakljucavanja.
static void mapLock(void) {
    EnterCriticalSection(&s_cs);
    QueryPerformanceCounter(&s_lockedAt);
}

// Izracuna koliko je mapa bila zakljucana, zapamti najduze, pa otkljuca.
// Vraca koliko je ovo drzanje trajalo, u milisekundama.
static double mapUnlock(void) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LONGLONG held = now.QuadPart - s_lockedAt.QuadPart;
    if (held > s_maxHoldTicks) s_maxHoldTicks = held;
    LeaveCriticalSection(&s_cs);
    return (double)held * 1000.0 / (double)s_freq.QuadPart;
}

// Da li se brojilo upravo seli ili vraca (tada zahtevi za njega idu u parking).
static bool inMigration(const MeterEntry* e) {
    return e->state == METER_MOVING || e->state == METER_RETURNING;
}

// Aktivni WR sa najmanje brojila (pri jednakom broju, manji id). -1 ako nema aktivnog.
static int leastLoadedWorker(void) {
    int best = -1;
    for (uint32_t i = 0; i < g_workerCount; i++) {
        if (workerState(i) != SLOT_ACTIVE) continue;
        if (best < 0 || s_meterCount[i] < s_meterCount[best]) best = (int)i;
    }
    return best;
}

// Vlasnik za brojilo bez vlasnika: kucni WR ako je aktivan, inace najmanje opterecen.
static int pickOwner(uint32_t home) {
    if (workerState(home) == SLOT_ACTIVE) return (int)home;
    return leastLoadedWorker();
}

// Brojilo (koje miruje) prelazi kod WR-a owner.
static void settleAt(MeterEntry* e, uint32_t owner) {
    s_meterCount[e->target]--;
    e->owner = owner;
    e->target = owner;
    e->state = owner == e->home ? METER_HOME : METER_BORROWED;
    s_meterCount[owner]++;
}

// Zahtev koji ne moze nigde da ode: korisnik dobija ERROR preko pendingComplete
// (dozvoljeno dok se drzi mapa, vidi Dogovor.h). Preuzima poruku.
static void failRequest(LbMsg* msg, uint32_t code) {
    uint32_t lbId = msg->hdr.requestId;
    lbMsgFree(msg);
    char* b = (char*)malloc(sizeof(ErrorBody));
    if (b == NULL) return;
    ErrorBody e = { code };
    memcpy(b, &e, sizeof(e));
    MsgHeader h = { MSG_ERROR, 0, lbId, sizeof(ErrorBody) };
    LbMsg* err = lbMsgNew(&h, b);
    if (err == NULL) { freeBody(b); return; }
    pendingComplete(lbId, err);
}

// Rasporedi zahtev (isto sto i meterRoute, ali se mapa vec drzi).
static RouteResult routeLocked(uint32_t meterId, LbMsg* msg) {
    MeterEntry* e = (MeterEntry*)hmGet(&s_map, meterId);

    // Novo brojilo: kucni WR, ili najmanje optereceni ako kucni nije tu.
    if (e == NULL) {
        int owner = pickOwner(meterId % g_workerCount);
        if (owner < 0) return ROUTE_NO_WORKER;

        e = (MeterEntry*)malloc(sizeof(MeterEntry));
        if (e == NULL || !hmPut(&s_map, meterId, e)) {
            free(e);
            return ROUTE_NO_WORKER;   // nema memorije: korisnik dobije ERROR
        }
        e->home = meterId % g_workerCount;
        e->owner = e->target = (uint32_t)owner;
        e->state = e->owner == e->home ? METER_HOME : METER_BORROWED;
        s_meterCount[owner]++;
    }

    // Brojilo se seli: zahtev ceka u parkingu dok seoba ne zavrsi.
    if (inMigration(e))
        return flPush(&s_parking, msg) ? ROUTE_PARKED : ROUTE_NO_WORKER;

    // Najvise dva pokusaja: ako vlasnik bas tad nestane (pad WR-a), izabere se novi.
    for (int attempt = 0; attempt < 2; attempt++) {
        SlotState st = workerState(e->owner);
        if (st != SLOT_ACTIVE && st != SLOT_LEAVING) {
            int owner = pickOwner(e->home);
            if (owner < 0) break;
            settleAt(e, (uint32_t)owner);
        }

        // Upis u zapis na cekanju PRE stavljanja u red (vidi Dogovor.h).
        pendingSetWorker(msg->hdr.requestId, e->owner);
        if (workerEnqueue(e->owner, msg)) return ROUTE_SENT;
    }
    return ROUTE_NO_WORKER;
}

// Posle seobe: svaki parkirani zahtev ide novom vlasniku, redom kojim je stigao.
// Zahtev za brojilo koje je i dalje u seobi vraca se u parking (redosled ostaje isti).
static void drainParking(void) {
    FifoList old = s_parking;
    flInit(&s_parking);
    LbMsg* m;
    while ((m = (LbMsg*)flPop(&old)) != NULL) {
        uint32_t meterId;
        memcpy(&meterId, m->body, sizeof(meterId));   // WRITE i QUERY pocinju sa meterId
        if (routeLocked(meterId, m) == ROUTE_NO_WORKER) failRequest(m, ERR_NO_WORKERS);
    }
}

// ---------------------------------------------------------------------------
// Pravljenje, gasenje, rasporedjivanje
// ---------------------------------------------------------------------------

bool meterMapInit(void) {
    if (!hmInit(&s_map, 1024)) return false;
    flInit(&s_parking);
    InitializeCriticalSection(&s_cs);
    QueryPerformanceFrequency(&s_freq);
    for (int i = 0; i < MAX_WORKERS; i++) s_meterCount[i] = 0;
    s_maxHoldTicks = 0;
    s_ready = true;
    return true;
}

// Oslobadja jedan zapis (za obilazak pri meterMapFree).
static bool freeEntry(uint32_t key, void* value, void* ctx) {
    (void)key; (void)ctx;
    free(value);
    return true;
}

void meterMapFree(void) {
    if (!s_ready) return;
    printf("[LB] Mapa brojila: %zu brojila, najduze drzanje sekcije %.3f ms\n",
        hmCount(&s_map), meterMapMaxHoldMs());
    for (uint32_t i = 0; i < g_workerCount; i++)
        if (s_meterCount[i] > 0) printf("[LB]   WR %u: %u brojila\n", i, s_meterCount[i]);

    LbMsg* m;
    while ((m = (LbMsg*)flPop(&s_parking)) != NULL) lbMsgFree(m);
    flFree(&s_parking);
    hmForEachRange(&s_map, 0, hmBucketCount(&s_map), freeEntry, NULL);
    hmFree(&s_map);
    DeleteCriticalSection(&s_cs);
    s_ready = false;
}

RouteResult meterRoute(uint32_t meterId, LbMsg* msg) {
    mapLock();
    RouteResult r = routeLocked(meterId, msg);
    mapUnlock();
    return r;
}

// Obilazak pri padu WR-a: izbaci brojila koja su kod njega ili idu ka njemu.
static bool dropIfWorker(uint32_t key, void* value, void* ctx) {
    MeterEntry* e = (MeterEntry*)value;
    uint32_t w = *(uint32_t*)ctx;
    if (e->owner == w || e->target == w) {
        if (e->target != w) s_meterCount[e->target]--;   // brojac palog WR-a se nulira posle
        hmRemove(&s_map, key);   // dozvoljeno za trenutni kljuc (HashMap.h)
        free(e);
    }
    return true;
}

void meterMapDropWorker(uint32_t workerId) {
    mapLock();
    size_t before = hmCount(&s_map);
    hmForEachRange(&s_map, 0, hmBucketCount(&s_map), dropIfWorker, &workerId);
    size_t dropped = before - hmCount(&s_map);
    s_meterCount[workerId] = 0;
    drainParking();   // parkirani zahtevi za izbacena brojila dobijaju novog vlasnika
    mapUnlock();
    printf("[LB] WR %u je pao: %zu brojila izbaceno iz mape (podaci izgubljeni).\n",
        workerId, dropped);
}

double meterMapMaxHoldMs(void) {
    if (s_freq.QuadPart == 0) return 0.0;
    return (double)s_maxHoldTicks * 1000.0 / (double)s_freq.QuadPart;
}

// ---------------------------------------------------------------------------
// Seoba: obelezavanje u delovima, vracanje, zavrsetak
// ---------------------------------------------------------------------------

bool meterMapMarkInit(MarkCtx* c, MarkKind kind, uint32_t worker) {
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->worker = worker;
    bool ok1 = daInit(&c->ids, sizeof(uint32_t), 0);
    bool ok2 = daInit(&c->owners, sizeof(uint32_t), 0);
    return ok1 && ok2;
}

void meterMapMarkFree(MarkCtx* c) {
    daFree(&c->ids);
    daFree(&c->owners);
}

// Obilazak pri obelezavanju jednog dela mape.
static bool markVisit(uint32_t key, void* value, void* ctx) {
    MeterEntry* e = (MeterEntry*)value;
    MarkCtx* c = (MarkCtx*)ctx;
    if (inMigration(e)) return true;   // vec obelezeno (npr. u prvom prolazu)

    if (c->kind == MARK_LEAVE) {
        if (e->owner != c->worker) return true;
        int t = leastLoadedWorker();   // WR koji odlazi je SLOT_LEAVING, pa ga nema medju kandidatima
        if (t < 0 || !daPush(&c->ids, &key)) { c->failed = true; return false; }
        s_meterCount[e->target]--;
        e->target = (uint32_t)t;
        e->state = METER_MOVING;
        s_meterCount[t]++;
    }
    else {
        if (e->home != c->worker || e->owner == c->worker) return true;
        if (!daPush(&c->ids, &key)) { c->failed = true; return false; }
        if (!daPush(&c->owners, &e->owner)) { daRemoveAt(&c->ids, daCount(&c->ids) - 1); c->failed = true; return false; }
        s_meterCount[e->target]--;
        e->target = c->worker;
        e->state = METER_RETURNING;
        s_meterCount[c->worker]++;
    }
    return true;
}

bool meterMapMarkStep(MarkCtx* c) {
    mapLock();
    if (!c->started || hmResizeCount(&s_map) != c->resizeSeen) {
        // Prvi deo, ili se mapa povecala pa je raspored kanti drugaciji: ispocetka.
        c->started = true;
        c->nextBucket = 0;
        c->resizeSeen = hmResizeCount(&s_map);
        c->passes++;
    }
    size_t end = c->nextBucket + MARK_BUCKETS_PER_STEP;
    hmForEachRange(&s_map, c->nextBucket, end, markVisit, c);
    c->nextBucket = end;
    c->steps++;
    bool done = c->failed || c->nextBucket >= hmBucketCount(&s_map);
    double held = mapUnlock();
    if (held > c->maxStepMs) c->maxStepMs = held;
    return done;
}

void meterMapMarkRevert(MarkCtx* c) {
    mapLock();
    for (size_t i = 0; i < daCount(&c->ids); i++) {
        uint32_t id = *(uint32_t*)daGet(&c->ids, i);
        MeterEntry* e = (MeterEntry*)hmGet(&s_map, id);
        if (e == NULL || !inMigration(e)) continue;
        s_meterCount[e->target]--;
        e->target = e->owner;
        e->state = e->owner == e->home ? METER_HOME : METER_BORROWED;
        s_meterCount[e->owner]++;
    }
    drainParking();
    mapUnlock();
}

void meterMapMarkFinish(MarkCtx* c) {
    mapLock();
    for (size_t i = 0; i < daCount(&c->ids); i++) {
        uint32_t id = *(uint32_t*)daGet(&c->ids, i);
        MeterEntry* e = (MeterEntry*)hmGet(&s_map, id);
        if (e == NULL || !inMigration(e)) continue;   // izbaceno zbog pada WR-a
        e->owner = e->target;
        e->state = e->owner == e->home ? METER_HOME : METER_BORROWED;
    }
    drainParking();
    c->finishMs = mapUnlock();
}

void meterMapMoveTargets(const Reading* r, uint32_t n, uint32_t from, int32_t* out) {
    mapLock();
    for (uint32_t i = 0; i < n; i++) {
        MeterEntry* e = (MeterEntry*)hmGet(&s_map, r[i].meterId);
        out[i] = (e != NULL && e->state == METER_MOVING && e->owner == from) ? (int32_t)e->target : -1;
    }
    mapUnlock();
}
