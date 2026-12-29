/*
 * Device locks, shared by all clients of the bridge (network and USB).
 *
 * Every client that uses the bus registers one entry per address. Before a
 * job it checks with gpib_lock_try() that nobody else has locked the device.
 * Two entries conflict if they have the same address or if one of them is the
 * interface itself: a lock on the interface locks the whole bus, and a device
 * lock keeps others from disturbing the device through the interface.
 *
 * All calls for one entry come from one task at a time.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "gpib.h"

typedef struct gpib_lock {
    gpib_addr_t addr;       /* may change while neither locked nor waiting */
    bool        locked;
    /* internal, protected by the lock mutex */
    uint32_t          ticket;   /* position in the queue, 0 = not waiting */
    void             *task;
    struct gpib_lock *next;
} gpib_lock_t;

void gpib_lock_add(gpib_lock_t *l);
void gpib_lock_remove(gpib_lock_t *l);      /* releases it as well */

/*
 * Returns true if no other entry holds a conflicting lock, and locks if
 * acquire is set. Otherwise queue decides: with true, the entry keeps its
 * place and the calling task is notified when it should try again. A released
 * lock goes to the entry that has waited longest.
 */
bool gpib_lock_try(gpib_lock_t *l, bool acquire, bool queue);

/* Stops waiting without another attempt. */
void gpib_lock_give_up(gpib_lock_t *l);

void gpib_lock_release(gpib_lock_t *l);
