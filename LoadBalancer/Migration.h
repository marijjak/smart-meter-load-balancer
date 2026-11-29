#pragma once
// Seoba brojila (Osoba 2): nit TSEOBA i njen red poslova.
//
// Odjava WR-a k: LEAVE_BEGIN -> brojila k se obelezavaju (u delovima po 256 kanti) ->
// RECLAIM ALL u red k -> TRANSFER paketi se razvrstavaju novim vlasnicima ->
// TRANSFER_END -> provera broja ocitavanja -> parking se prazni -> LEAVE_OK.
// Povratak WR-a k: pozajmljena brojila ciji je k kucni WR se obelezavaju ->
// RECLAIM sa listom brojila svakom trenutnom vlasniku -> paketi idu WR-u k ->
// kad stignu svi TRANSFER_END, brojila su opet kod kuce i parking se prazni.
//
// TSEOBA radi jedan posao u isto vreme; posao koji stigne u toku drugog ceka svoj red.

#include "Dogovor.h"

// Pravi red poslova. Vraca false ako nema memorije.
bool migrationInit(void);

// Pokrece nit TSEOBA. Vraca false ako nit ne moze da se napravi.
bool migrationStart(void);

// Ceka da se TSEOBA zavrsi (posle postavljanja g_stopEvent).
void migrationWait(void);

// Oslobadja red poslova i sve sto je ostalo u njemu (posle gasenja svih niti).
void migrationFree(void);

// TPR je primio LEAVE_BEGIN od WR-a workerId.
void migrationSubmitLeave(uint32_t workerId);

// workerAttach: WR workerId se (ponovo) prijavio.
void migrationSubmitReturn(uint32_t workerId);

// TPR je primio TRANSFER ili TRANSFER_END od WR-a workerId. Preuzima poruku.
void migrationSubmitMsg(uint32_t workerId, LbMsg* msg);

// WR workerId je pao: TSEOBA prestaje da ceka njegove podatke.
void migrationWorkerFailed(uint32_t workerId);
