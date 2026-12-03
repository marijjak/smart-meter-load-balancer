#include "TestUtil.h"
#include "FifoList.h"
#include <stdint.h>

// Broj -> pokazivac i nazad (+1 jer NULL nije dozvoljen).
static void* itemFor(size_t v) {
    return (void*)(uintptr_t)(v + 1);
}
// Vraca broj od koga je napravljen pokazivac (obrnuto od itemFor).
static size_t valueOf(void* item) {
    return (size_t)(uintptr_t)item - 1;
}

// Prazna lista, jedan element, NULL element.
static void testEmptyAndSingle(void) {
    FifoList l;
    flInit(&l);
    CHECK(flIsEmpty(&l) && flCount(&l) == 0, "nova lista je prazna");
    CHECK(flPop(&l) == NULL, "flPop na praznoj vraca NULL");
    CHECK(!flPush(&l, NULL) && flIsEmpty(&l), "NULL ne moze da se stavi u listu");

    CHECK(flPush(&l, itemFor(7)) && flCount(&l) == 1 && !flIsEmpty(&l), "jedan element: count 1");
    CHECK(l.head == l.tail, "kod jednog elementa head i tail su isti cvor");
    CHECK(flPop(&l) == itemFor(7), "flPop vraca taj element");
    CHECK(flIsEmpty(&l) && l.head == NULL && l.tail == NULL, "posle vadjenja poslednjeg: head i tail su NULL");
    flFree(&l);
}

// Redosled izlaska = redosled ulaska, za mnogo elemenata.
static void testOrder(void) {
    FifoList l;
    flInit(&l);
    const size_t N = 100000;

    bool pushOk = true;
    for (size_t i = 0; i < N; i++)
        if (!flPush(&l, itemFor(i))) pushOk = false;
    CHECK(pushOk && flCount(&l) == N, "100.000 x flPush, count 100.000");

    bool orderOk = true;
    for (size_t i = 0; i < N; i++)
        if (valueOf(flPop(&l)) != i) orderOk = false;
    CHECK(orderOk, "redosled izlaska = redosled ulaska");
    CHECK(flIsEmpty(&l) && flPop(&l) == NULL, "posle vadjenja svih lista je prazna");
    flFree(&l);
}

// Mesano dodavanje i vadjenje, pa praznjenje i ponovno punjenje.
static void testMixedAndRefill(void) {
    FifoList l;
    flInit(&l);

    size_t next = 0, expect = 0;
    bool mixOk = true;
    for (int round = 0; round < 1000; round++) {
        for (int k = 0; k < 3; k++) flPush(&l, itemFor(next++));
        for (int k = 0; k < 2; k++)
            if (valueOf(flPop(&l)) != expect++) mixOk = false;
    }
    CHECK(mixOk && flCount(&l) == next - expect, "mesano dodavanje i vadjenje: redosled i count tacni");

    while (!flIsEmpty(&l))
        if (valueOf(flPop(&l)) != expect++) mixOk = false;
    CHECK(mixOk && expect == next, "praznjenje do kraja: svi elementi redom");

    // Ponovno punjenje posle praznjenja (tail je bio NULL).
    for (size_t i = 0; i < 5; i++) flPush(&l, itemFor(500 + i));
    bool refillOk = flCount(&l) == 5;
    for (size_t i = 0; i < 5; i++)
        if (valueOf(flPop(&l)) != 500 + i) refillOk = false;
    CHECK(refillOk, "ponovno punjenje posle praznjenja radi");
    flFree(&l);
}

// flFree oslobadja cvorove i kad lista nije prazna; posle toga lista se moze koristiti.
static void testFreeNonEmpty(void) {
    FifoList l;
    flInit(&l);
    for (size_t i = 0; i < 1000; i++) flPush(&l, itemFor(i));
    flFree(&l);
    CHECK(flIsEmpty(&l) && flCount(&l) == 0 && l.tail == NULL, "flFree na punoj listi: lista je prazna");
    CHECK(flPush(&l, itemFor(1)) && flPop(&l) == itemFor(1), "posle flFree lista radi dalje");
    flFree(&l);
}

// Svi testovi FIFO liste (poziva ih DSTests.cpp).
void testFifoList(void) {
    printf("\nFIFO lista:\n");
    testEmptyAndSingle();
    testOrder();
    testMixedAndRefill();
    testFreeNonEmpty();
}
