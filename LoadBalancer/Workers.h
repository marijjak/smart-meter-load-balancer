#pragma once
// Tabela radnika (Osoba 2): N slotova, po jedan za svaki WR.
// Javne funkcije (workersStart, workersShutdown, workerAttach, workerEnqueue)
// su u Dogovor.h; ovde je samo ono sto koriste ostali delovi Osobe 2.

#include "Dogovor.h"

// Stanje slota.
typedef enum {
    SLOT_EMPTY   = 0,  // WR nije prijavljen
    SLOT_ACTIVE  = 1,  // WR radi i moze da dobije nova brojila
    SLOT_LEAVING = 2   // WR se odjavljuje: prima jos poruke, ali ne i nova brojila
} SlotState;

// Trenutno stanje slota workerId (SLOT_EMPTY ako workerId >= N).
SlotState workerState(uint32_t workerId);

// Odjava pocinje: SLOT_ACTIVE -> SLOT_LEAVING (WR vise ne dobija nova brojila,
// ali prima poruke). Vraca false ako WR nije aktivan.
bool      workerSetLeaving(uint32_t workerId);

// Odjava je odbijena: SLOT_LEAVING -> SLOT_ACTIVE.
void      workerSetActive(uint32_t workerId);

// Seoba je zavrsena i WR-u ide LEAVE_OK: kad on zatvori vezu, to nije pad.
void      workerMarkLeft(uint32_t workerId);

// Stavi u red WR-a poruku sa datim zaglavljem; telo se kopira.
// Vraca false ako WR nije prijavljen ili nema memorije.
bool      workerSendCopy(uint32_t workerId, uint16_t type, uint16_t flags,
    uint32_t requestId, const void* body, uint32_t length);
