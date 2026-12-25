/* Link stub for tests over the real sio.c; see latency_ring_stub.c. */
#include "memcard.h"

int memcard_publish_sector(int card) {
    (void)card;
    return 0;
}
