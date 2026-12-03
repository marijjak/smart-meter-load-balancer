// Nit TSEOBA: odjava i povratak WR-a (vidi Migration.h).

#include "Migration.h"
#include "MeterMap.h"
#include "Workers.h"
#include "RingBuffer.h"
#include "FifoList.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Stavka u redu TSEOBA.
typedef enum {
    ITEM_LEAVE,    // WR trazi odjavu (LEAVE_BEGIN)
    ITEM_RETURN,   // WR se prijavio
    ITEM_MSG,      // TRANSFER ili TRANSFER_END od WR-a
    ITEM_FAILED    // WR je pao
} ItemType;

typedef struct {
    ItemType      type;
    uint32_t      worker;
    LbMsg*        msg;   // samo ITEM_MSG
    LARGE_INTEGER at;    // kad je stavka nastala (za merenje trajanja seobe)
} MigItem;

static RingBuffer s_queue;            // stavke od TPR niti i workerAttach
static FifoList   s_deferred;         // poslovi koji su stigli dok je drugi trajao (samo TSEOBA)
static HANDLE     s_thread = NULL;
static bool       s_ready = false;
static uint32_t   s_nextReclaimId = 1;
static LARGE_INTEGER s_freq;

// ---------------------------------------------------------------------------
// Red poslova
// ---------------------------------------------------------------------------

static void freeItem(MigItem* it) {
    if (it == NULL) return;
    lbMsgFree(it->msg);
    free(it);
}

// Napravi stavku i stavi je u red. Ako ne uspe, poruka se oslobodi.
static void submit(ItemType type, uint32_t worker, LbMsg* msg) {
    MigItem* it = (MigItem*)malloc(sizeof(MigItem));
    if (it == NULL) { lbMsgFree(msg); return; }
    it->type = type;
    it->worker = worker;
    it->msg = msg;
    QueryPerformanceCounter(&it->at);
    if (!s_ready || !rbPush(&s_queue, it)) {
        printf("[LB] TSEOBA: stavka nije primljena (nema memorije ili gasenje).\n");
        freeItem(it);
    }
}

void migrationSubmitLeave(uint32_t workerId)            { submit(ITEM_LEAVE, workerId, NULL); }
void migrationSubmitReturn(uint32_t workerId)           { submit(ITEM_RETURN, workerId, NULL); }
void migrationSubmitMsg(uint32_t workerId, LbMsg* msg)  { submit(ITEM_MSG, workerId, msg); }
void migrationWorkerFailed(uint32_t workerId)           { submit(ITEM_FAILED, workerId, NULL); }

// Sledeca stavka u toku posla: novi posao (odjava, povratak) se odlaze za posle.
// Vraca NULL pri gasenju.
static MigItem* waitItem(void) {
    for (;;) {
        MigItem* it = (MigItem*)rbPop(&s_queue, g_stopEvent);
        if (it == NULL) return NULL;
        if (it->type == ITEM_LEAVE || it->type == ITEM_RETURN) {
            if (!flPush(&s_deferred, it)) freeItem(it);
            continue;
        }
        return it;
    }
}

// Koliko je milisekundi proslo od trenutka from (QueryPerformanceCounter).
static double msSince(const LARGE_INTEGER* from) {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)(now.QuadPart - from->QuadPart) * 1000.0 / (double)s_freq.QuadPart;
}

// Obelezi sva brojila za seobu, deo po deo (izmedju delova TRAS radi normalno).
static void markAll(MarkCtx* c) {
    while (!meterMapMarkStep(c)) {}
}

// ---------------------------------------------------------------------------
// Odjava WR-a
// ---------------------------------------------------------------------------

// Paket koji se puni ocitavanjima za jednog novog vlasnika.
typedef struct {
    uint32_t count;   // ocitavanja u paketu
    uint32_t total;   // ukupno poslato tom WR-u
    bool     used;    // dobio je bar jedno brojilo (salje mu se TRANSFER_END)
    char     buf[sizeof(TransferHeader) + TRANSFER_BATCH * sizeof(Reading)];
} TargetBatch;

// Posalji pun (ili poslednji) paket WR-u t.
static void flushBatch(TargetBatch* b, uint32_t t, uint32_t reclaimId) {
    if (b->count == 0) return;
    TransferHeader th = { b->count };
    memcpy(b->buf, &th, sizeof(th));
    uint32_t len = (uint32_t)(sizeof(TransferHeader) + b->count * sizeof(Reading));
    workerSendCopy(t, MSG_TRANSFER, 0, reclaimId, b->buf, len);   // ako je t pao, podaci se gube
    b->total += b->count;
    b->count = 0;
}

// Razvrstaj jedan TRANSFER paket WR-a k po novim vlasnicima brojila.
// Vraca broj ocitavanja koja nemaju kome da odu (cilj je pao u medjuvremenu).
static uint32_t forwardLeavePacket(const LbMsg* m, uint32_t k, TargetBatch* batches, uint32_t reclaimId) {
    const TransferHeader* th = (const TransferHeader*)m->body;
    const Reading* r = (const Reading*)(m->body + sizeof(TransferHeader));
    int32_t targets[TRANSFER_BATCH];
    meterMapMoveTargets(r, th->count, k, targets);

    uint32_t lost = 0;
    for (uint32_t i = 0; i < th->count; i++) {
        if (targets[i] < 0) { lost++; continue; }
        uint32_t t = (uint32_t)targets[i];
        TargetBatch* b = &batches[t];
        memcpy(b->buf + sizeof(TransferHeader) + b->count * sizeof(Reading), &r[i], sizeof(Reading));
        b->count++;
        b->used = true;
        if (b->count == TRANSFER_BATCH) flushBatch(b, t, reclaimId);
    }
    return lost;
}

// Da li postoji aktivan WR osim k (kome bi podaci mogli da se predaju).
static bool otherActiveWorker(uint32_t k) {
    for (uint32_t i = 0; i < g_workerCount; i++)
        if (i != k && workerState(i) == SLOT_ACTIVE) return true;
    return false;
}

// Odbij odjavu: WR dobija ERROR i radi dalje.
static void rejectLeave(uint32_t k, const char* why) {
    printf("[LB] Odjava WR %u odbijena: %s.\n", k, why);
    fflush(stdout);
    ErrorBody e = { ERR_LAST_WORKER };
    workerSendCopy(k, MSG_ERROR, 0, 0, &e, sizeof(e));
}

// Odjava WR-a k: obelezi njegova brojila, trazi RECLAIM, razvrstaj TRANSFER pakete
// novim vlasnicima, prebaci brojila i parking, pa mu posalji LEAVE_OK.
static void doLeave(const MigItem* job) {
    uint32_t k = job->worker;
    if (workerState(k) != SLOT_ACTIVE) return;   // vec odlazi ili je pao
    if (!otherActiveWorker(k)) { rejectLeave(k, "poslednji aktivni WR"); return; }
    if (!workerSetLeaving(k)) return;

    MarkCtx c;
    if (!meterMapMarkInit(&c, MARK_LEAVE, k)) {
        meterMapMarkFree(&c);
        workerSetActive(k);
        rejectLeave(k, "nema memorije");
        return;
    }
    markAll(&c);
    if (c.failed) {
        meterMapMarkRevert(&c);
        meterMapMarkFree(&c);
        workerSetActive(k);
        rejectLeave(k, "nema aktivnog WR-a kome bi se predala brojila");
        return;
    }
    TargetBatch* batches = (TargetBatch*)calloc(g_workerCount, sizeof(TargetBatch));
    if (batches == NULL) {
        meterMapMarkRevert(&c);
        meterMapMarkFree(&c);
        workerSetActive(k);
        rejectLeave(k, "nema memorije");
        return;
    }
    size_t meters = daCount(&c.ids);
    printf("[LB] Odjava WR %u: %zu brojila obelezeno (%u delova, %u prolaza), saljem RECLAIM.\n",
        k, meters, c.steps, c.passes);
    fflush(stdout);

    // RECLAIM ide u red posle svih zahteva za ta brojila, pa ih WR obradi pre slanja podataka.
    uint32_t reclaimId = s_nextReclaimId++;
    ReclaimHeader rh = { 0 };
    bool kAlive = workerSendCopy(k, MSG_RECLAIM, FLAG_ALL, reclaimId, &rh, sizeof(rh));
    uint32_t received = 0, lost = 0, reported = 0;
    bool done = false;

    while (kAlive && !done) {
        MigItem* it = waitItem();
        if (it == NULL) {   // gasenje LB-a
            free(batches);
            meterMapMarkFree(&c);
            return;
        }
        if (it->type == ITEM_FAILED && it->worker == k) {
            kAlive = false;   // brojila WR-a k su vec izbacena iz mape (podaci izgubljeni)
        }
        else if (it->type == ITEM_MSG && it->worker == k) {
            if (it->msg->hdr.type == MSG_TRANSFER) {
                received += ((const TransferHeader*)it->msg->body)->count;
                lost += forwardLeavePacket(it->msg, k, batches, reclaimId);
            }
            else if (it->msg->hdr.type == MSG_TRANSFER_END) {
                reported = ((const TransferEndBody*)it->msg->body)->total;
                done = true;
            }
        }
        else if (it->type == ITEM_MSG) {
            printf("[LB] TSEOBA: neocekivan %s od WR %u, preskacem.\n", msgTypeName(it->msg->hdr.type), it->worker);
        }
        freeItem(it);
    }

    // Poslednji paketi i TRANSFER_END svakom novom vlasniku (za njegovu proveru).
    uint32_t sent = 0;
    for (uint32_t t = 0; t < g_workerCount; t++) {
        if (!batches[t].used) continue;
        flushBatch(&batches[t], t, reclaimId);
        TransferEndBody te = { batches[t].total };
        workerSendCopy(t, MSG_TRANSFER_END, 0, reclaimId, &te, sizeof(te));
        sent += batches[t].total;
    }
    free(batches);

    // Brojila prelaze kod novih vlasnika, parkirani zahtevi idu za podacima.
    meterMapMarkFinish(&c);
    meterMapMarkFree(&c);   // c.maxStepMs, c.steps i c.finishMs ostaju za ispis

    if (!kAlive) {
        printf("[LB] Odjava WR %u prekinuta: WR je pao usred seobe (%u ocitavanja prosledjeno).\n", k, sent);
        return;
    }
    if (reported != received)
        printf("[LB] GRESKA U SEOBI: WR %u javlja %u ocitavanja, primljeno %u!\n", k, reported, received);
    if (lost > 0)
        printf("[LB] Seoba WR %u: %u ocitavanja bez vlasnika (cilj je pao).\n", k, lost);

    workerMarkLeft(k);
    workerSendCopy(k, MSG_LEAVE_OK, 0, 0, NULL, 0);
    double ms = msSince(&job->at);
    printf("[LB] Odjava WR %u gotova: %zu brojila, %u ocitavanja (provera %s), %.1f ms od LEAVE_BEGIN do LEAVE_OK.\n",
        k, meters, received, reported == received ? "OK" : "NIJE OK", ms);
    printf("[LB]   TSEOBA drzanje mape: najduzi deo %.3f ms (%u delova), zavrsetak %.3f ms\n",
        c.maxStepMs, c.steps, c.finishMs);
    fflush(stdout);
}

// ---------------------------------------------------------------------------
// Povratak WR-a
// ---------------------------------------------------------------------------

static void doReturn(const MigItem* job) {
    uint32_t k = job->worker;
    if (workerState(k) != SLOT_ACTIVE) return;

    MarkCtx c;
    if (!meterMapMarkInit(&c, MARK_RETURN, k)) { meterMapMarkFree(&c); return; }
    markAll(&c);
    if (c.failed) {   // nema memorije: brojila ostaju gde su
        meterMapMarkRevert(&c);
        meterMapMarkFree(&c);
        return;
    }
    size_t meters = daCount(&c.ids);
    if (meters == 0) { meterMapMarkFree(&c); return; }   // nista nije pozajmljeno

    // Svakom trenutnom vlasniku RECLAIM sa listom njegovih brojila.
    uint32_t reclaimId = s_nextReclaimId++;
    bool waiting[MAX_WORKERS] = { false };
    uint32_t fromOwner[MAX_WORKERS] = { 0 };
    uint32_t nWaiting = 0;
    uint32_t* list = (uint32_t*)malloc(sizeof(ReclaimHeader) + meters * sizeof(uint32_t));
    if (list == NULL) {   // nema memorije: brojila ostaju kod pozajmljivaca
        meterMapMarkRevert(&c);
        meterMapMarkFree(&c);
        return;
    }
    for (uint32_t o = 0; o < g_workerCount; o++) {
        uint32_t n = 0;
        for (size_t i = 0; i < meters; i++)
            if (*(uint32_t*)daGet(&c.owners, i) == o) list[1 + n++] = *(uint32_t*)daGet(&c.ids, i);
        if (n == 0) continue;
        list[0] = n;   // ReclaimHeader.count
        if (workerSendCopy(o, MSG_RECLAIM, 0, reclaimId, list, (uint32_t)((1 + n) * sizeof(uint32_t)))) {
            waiting[o] = true;
            nWaiting++;
        }
    }
    free(list);
    printf("[LB] Povratak WR %u: %zu brojila se vraca od %u WR-a.\n", k, meters, nWaiting);
    fflush(stdout);

    // Paketi od svih vlasnika idu WR-u k, dok ne stignu svi TRANSFER_END.
    uint32_t total = 0;
    bool ok = true;
    while (nWaiting > 0) {
        MigItem* it = waitItem();
        if (it == NULL) { meterMapMarkFree(&c); return; }   // gasenje LB-a

        if (it->type == ITEM_FAILED) {
            if (it->worker < g_workerCount && waiting[it->worker]) { waiting[it->worker] = false; nWaiting--; ok = false; }
            if (it->worker == k) ok = false;
        }
        else if (it->type == ITEM_MSG && it->worker < g_workerCount && waiting[it->worker]) {
            LbMsg* m = it->msg;
            if (m->hdr.type == MSG_TRANSFER) {
                uint32_t n = ((const TransferHeader*)m->body)->count;
                fromOwner[it->worker] += n;
                total += n;
                it->msg = NULL;
                if (!workerEnqueue(k, m)) lbMsgFree(m);   // paket ide WR-u k nepromenjen
            }
            else if (m->hdr.type == MSG_TRANSFER_END) {
                uint32_t reported = ((const TransferEndBody*)m->body)->total;
                if (reported != fromOwner[it->worker]) {
                    printf("[LB] GRESKA U SEOBI: WR %u javlja %u ocitavanja, primljeno %u!\n",
                        it->worker, reported, fromOwner[it->worker]);
                    ok = false;
                }
                waiting[it->worker] = false;
                nWaiting--;
            }
        }
        else if (it->type == ITEM_MSG) {
            printf("[LB] TSEOBA: neocekivan %s od WR %u, preskacem.\n", msgTypeName(it->msg->hdr.type), it->worker);
        }
        freeItem(it);
    }

    TransferEndBody te = { total };
    workerSendCopy(k, MSG_TRANSFER_END, 0, reclaimId, &te, sizeof(te));
    meterMapMarkFinish(&c);
    meterMapMarkFree(&c);
    printf("[LB] Povratak WR %u gotov: %zu brojila, %u ocitavanja (provera %s), %.1f ms od prijave.\n",
        k, meters, total, ok ? "OK" : "NIJE OK", msSince(&job->at));
    printf("[LB]   TSEOBA drzanje mape: najduzi deo %.3f ms (%u delova), zavrsetak %.3f ms\n",
        c.maxStepMs, c.steps, c.finishMs);
    fflush(stdout);
}

// ---------------------------------------------------------------------------
// Nit TSEOBA
// ---------------------------------------------------------------------------

// TSEOBA: uzima posao po posao (prvo odlozene) i radi ga do kraja.
static DWORD WINAPI migrationThread(LPVOID p) {
    (void)p;
    for (;;) {
        MigItem* it = (MigItem*)flPop(&s_deferred);
        if (it == NULL) it = (MigItem*)rbPop(&s_queue, g_stopEvent);
        if (it == NULL) return 0;   // gasenje

        switch (it->type) {
        case ITEM_LEAVE:  doLeave(it); break;
        case ITEM_RETURN: doReturn(it); break;
        case ITEM_MSG:
            printf("[LB] TSEOBA: %s od WR %u van seobe, preskacem.\n", msgTypeName(it->msg->hdr.type), it->worker);
            break;
        case ITEM_FAILED: break;   // nema posla koji ceka na tog WR-a
        }
        freeItem(it);
    }
}

bool migrationInit(void) {
    if (!rbInit(&s_queue, 0)) return false;
    flInit(&s_deferred);
    QueryPerformanceFrequency(&s_freq);
    s_ready = true;
    return true;
}

bool migrationStart(void) {
    s_thread = CreateThread(NULL, 0, migrationThread, NULL, 0, NULL);
    return s_thread != NULL;
}

void migrationWait(void) {
    if (s_thread == NULL) return;
    WaitForSingleObject(s_thread, INFINITE);
    CloseHandle(s_thread);
    s_thread = NULL;
}

void migrationFree(void) {
    if (!s_ready) return;
    s_ready = false;
    void* it;
    while (rbTryPop(&s_queue, &it)) freeItem((MigItem*)it);
    while ((it = flPop(&s_deferred)) != NULL) freeItem((MigItem*)it);
    flFree(&s_deferred);
    rbFree(&s_queue);
}
