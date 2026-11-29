#pragma once
// Mapa brojila (Osoba 2): brojilo -> vlasnik, kucni WR i stanje, plus parking.
// meterRoute je u Dogovor.h; ovde je ono sto koriste ostali delovi Osobe 2.

#include "Dogovor.h"
#include "DynArray.h"

// Stanje jednog brojila. Zahtevi cekaju u parkingu samo dok se brojilo seli ili vraca.
typedef enum {
    METER_HOME      = 0,  // kod kuce (vlasnik = meterId % N)
    METER_MOVING    = 1,  // seli se sa WR-a koji se odjavljuje
    METER_BORROWED  = 2,  // pozajmljeno: vlasnik nije kucni WR
    METER_RETURNING = 3   // vraca se kucnom WR-u posle njegovog povratka
} MeterState;

// Vrsta seobe.
typedef enum {
    MARK_LEAVE  = 0,   // odjava WR-a: njegova brojila idu najmanje opterecenim WR-ovima
    MARK_RETURN = 1    // povratak WR-a: brojila ciji je on kucni WR vracaju mu se
} MarkKind;

// Obelezavanje brojila za seobu, u delovima (meterMapMarkStep).
typedef struct {
    MarkKind kind;
    uint32_t worker;       // WR koji odlazi (LEAVE) ili se vraca (RETURN)
    size_t   nextBucket;   // odakle krece sledeci deo
    uint32_t resizeSeen;   // hmResizeCount na pocetku prolaza
    bool     started;
    bool     failed;       // nema kome da se preda (LEAVE) ili nema memorije
    uint32_t passes;       // koliko puta je prolaz poceo (vise od 1 = mapa se povecala)
    uint32_t steps;        // koliko delova (zakljucavanja) je bilo
    double   maxStepMs;    // najduze drzanje mape u jednom delu obelezavanja
    double   finishMs;     // drzanje mape pri zavrsetku (prelazak brojila + praznjenje parkinga)
    DynArray ids;          // obelezena brojila (uint32_t)
    DynArray owners;       // RETURN: trenutni vlasnik svakog obelezenog brojila (uint32_t)
} MarkCtx;

// Pravi praznu mapu, parking i kriticnu sekciju. Vraca false ako nema memorije.
bool   meterMapInit(void);

// Oslobadja mapu i parking (poruke iz parkinga se samo oslobode) i ispise statistiku.
void   meterMapFree(void);

// WR workerId je pao bez odjave: brojila koja su kod njega ili su krenula ka njemu
// brisu se iz mape (podaci su izgubljeni); sledeci zahtev bira novog vlasnika.
void   meterMapDropWorker(uint32_t workerId);

// Najduze neprekidno drzanje kriticne sekcije mape, u milisekundama.
double meterMapMaxHoldMs(void);

// Priprema obelezavanje (kind, worker). Posle upotrebe: meterMapMarkFree.
bool   meterMapMarkInit(MarkCtx* c, MarkKind kind, uint32_t worker);
void   meterMapMarkFree(MarkCtx* c);

// Obelezi brojila u sledecih 256 kanti (jedno zakljucavanje mape).
// LEAVE: brojila WR-a worker -> METER_MOVING, cilj = najmanje optereceni aktivni WR.
// RETURN: pozajmljena brojila ciji je kucni WR worker -> METER_RETURNING, cilj = worker.
// Ako se mapa povecala od prethodnog dela, prolaz krece ispocetka (vec obelezena se
// preskacu). Vraca true kad je prolaz gotov ili c->failed.
bool   meterMapMarkStep(MarkCtx* c);

// Vrati obelezena brojila u stanje pre seobe (kad seoba ne moze da se uradi).
void   meterMapMarkRevert(MarkCtx* c);

// Zavrsi seobu: obelezena brojila prelaze kod cilja, a zahtevi iz parkinga idu u
// redove novih vlasnika. Sve pod jednim zakljucavanjem, da nijedan zahtev ne
// "proklizi" ispred parkiranih.
void   meterMapMarkFinish(MarkCtx* c);

// Za ocitavanja iz TRANSFER paketa WR-a from: kom WR-u ide svako (cilj brojila koje
// se seli sa from), ili -1 ako brojilo vise nije u seobi (npr. cilj je pao).
void   meterMapMoveTargets(const Reading* r, uint32_t n, uint32_t from, int32_t* out);
