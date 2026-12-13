/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../local_queue_lease.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    rsg_gate gate=RSG_INIT;lql_lease l={0};
    assert(!lql_lease_claim(&l,&gate,0));
    assert(lql_lease_claim(&l,&gate,1));
    unsigned t=l.ticket;assert(!rsg_claim(&gate));
    assert(lql_lease_retire(&l) && !l.ticket && !rsg_held(&gate,t));
    assert(lql_lease_claim(&l,&gate,1));t=l.ticket;
    assert(!lql_lease_attempt(&l,0));
    assert(lql_lease_attempt(&l,1));uint64_t a=l.serial;
    assert(!lql_lease_prove_released(&l,t,a,1)); /* still active */
    assert(lql_lease_attempt(&l,1));uint64_t b=l.serial;assert(b>a);
    assert(lql_lease_retire(&l) && l.retired && rsg_held(&gate,t));
    assert(!lql_lease_claim(&l,&gate,1) && !rsg_claim(&gate));
    assert(!lql_lease_prove_released(&l,t,b,0));
    assert(!lql_lease_prove_released(&l,t,a,1));
    assert(!lql_lease_prove_released(&l,t+2,b,1));
    assert(lql_lease_prove_released(&l,t,b,1) && !l.ticket);
    assert(lql_lease_claim(&l,&gate,1) && lql_lease_attempt(&l,1));
    assert(lql_lease_retire(&l));
    assert(!lql_lease_prove_released(&l,t,b,1));
    assert(lql_lease_prove_released(&l,l.ticket,l.serial,1));
    l.serial=UINT64_MAX;assert(!lql_lease_claim(&l,&gate,1));
    puts("queue lease: no-send release, uncertain-send quarantine and stale-proof rejection passed");
    return 0;
}
