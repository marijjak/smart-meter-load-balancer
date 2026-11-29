#include "FifoList.h"
#include <stdlib.h>

void flInit(FifoList* l) {
    l->head = NULL;
    l->tail = NULL;
    l->count = 0;
}

void flFree(FifoList* l) {
    FifoNode* n = l->head;
    while (n != NULL) {
        FifoNode* next = n->next;
        free(n);
        n = next;
    }
    flInit(l);
}

bool flPush(FifoList* l, void* item) {
    if (item == NULL) return false;
    FifoNode* n = (FifoNode*)malloc(sizeof(FifoNode));
    if (n == NULL) return false;
    n->item = item;
    n->next = NULL;

    if (l->tail == NULL) l->head = n;   // lista je bila prazna
    else l->tail->next = n;
    l->tail = n;
    l->count++;
    return true;
}

void* flPop(FifoList* l) {
    FifoNode* n = l->head;
    if (n == NULL) return NULL;

    l->head = n->next;
    if (l->head == NULL) l->tail = NULL;   // izvadjen je poslednji
    l->count--;

    void* item = n->item;
    free(n);
    return item;
}

bool flIsEmpty(const FifoList* l) {
    return l->head == NULL;
}

size_t flCount(const FifoList* l) {
    return l->count;
}
