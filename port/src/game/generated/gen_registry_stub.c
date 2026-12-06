/* Public stub: real gen_blocks.c / gen_registry.c are produced locally by
 * port/tools/lift.py from the player's own ROM + BIOS and are never shipped. */
#include "../../recomp/wsc_rt.h"

WscBlockFn wsc_block_lookup(uint32_t id) {
    (void)id;
    return 0;
}
