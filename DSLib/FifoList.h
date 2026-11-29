#pragma once
#include <stddef.h>

// Ulancana FIFO lista pokazivaca: izlaze redom kojim su usli.
// Svaki element je jedan cvor, pa lista nema gornju granicu i ne zauzima
// memoriju kad je prazna. Elemente alocira i oslobadja pozivalac.
// NULL se ne sme staviti u listu (flPop vraca NULL kad je lista prazna).
// Nije zasticena kriticnom sekcijom: ako je koristi vise niti, stiti je pozivalac.
//
// Koristi se u LB-u za parking: zahtevi za brojila koja se upravo sele.

typedef struct FifoNode {
    void* item;
    struct FifoNode* next;
} FifoNode;

typedef struct {
    FifoNode* head;   // prvi element (izlazi sledeci), NULL ako je lista prazna
    FifoNode* tail;   // poslednji element (iza njega ulazi novi)
    size_t    count;  // broj elemenata
} FifoList;

// Priprema praznu listu.
void   flInit(FifoList* l);

// Oslobadja sve cvorove. Elemente NE oslobadja: pre toga ih izvaditi sa flPop.
void   flFree(FifoList* l);

// Dodaje item na kraj liste. Vraca false za NULL ili ako nema memorije.
bool   flPush(FifoList* l, void* item);

// Vadi prvi element, ili vraca NULL ako je lista prazna.
void* flPop(FifoList* l);

// Da li je lista prazna.
bool   flIsEmpty(const FifoList* l);

// Broj elemenata u listi.
size_t flCount(const FifoList* l);
