/**
 * @file
 * The native call of a described operation: one typed call per count of words, since C builds no function type at run
 * time.
 *
 * @implNote An operation is called through a type taking a pointer and `uint64_t` words where its own takes pointers,
 * integers no wider than 64 bits and texts. On every ABI weivel builds for (x64 Windows, x64 System V, AArch64) each
 * of those travels in a register of its own, or a stack slot of 8 bytes past the registers, a narrower integer in its
 * low bits, so the callee reads what it declared; a `double` input travels elsewhere, which is why a contract taking
 * one does not cross (crossing_contract_find).
 */

#include "crossing.h"

typedef weivel_status (*takes_none)(void *);
typedef weivel_status (*takes_one)(void *, uint64_t);
typedef weivel_status (*takes_two)(void *, uint64_t, uint64_t);
typedef weivel_status (*takes_three)(void *, uint64_t, uint64_t, uint64_t);
typedef weivel_status (*takes_four)(void *, uint64_t, uint64_t, uint64_t, uint64_t);
typedef weivel_status (*takes_five)(void *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef weivel_status (*takes_six)(void *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
typedef void (*frees_one)(void *, void *);

weivel_status crossing_call(crossing_function function, void *context, const uint64_t *words, size_t count) {
    switch (count) {
    case 0:
        return ((takes_none)function)(context);
    case 1:
        return ((takes_one)function)(context, words[0]);
    case 2:
        return ((takes_two)function)(context, words[0], words[1]);
    case 3:
        return ((takes_three)function)(context, words[0], words[1], words[2]);
    case 4:
        return ((takes_four)function)(context, words[0], words[1], words[2], words[3]);
    case 5:
        return ((takes_five)function)(context, words[0], words[1], words[2], words[3], words[4]);
    default:
        return ((takes_six)function)(context, words[0], words[1], words[2], words[3], words[4], words[5]);
    }
}

void crossing_release(crossing_function function, void *context, void *pointer) {
    ((frees_one)function)(context, pointer);
}
