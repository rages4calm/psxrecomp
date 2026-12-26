/* What fntrace.c's dispatch path calls. The tests that include fntrace.c only
 * for its game-start latch never dispatch, but a Windows link needs the names. */
#ifndef FNTRACE_DISPATCH_STUBS_H
#define FNTRACE_DISPATCH_STUBS_H
#include <stdlib.h>
#include "fntrace.h"
#include "mod_runtime.h"
#include "parity_trace.h"
#include "text_xlate.h"
uint64_t s_frame_count, g_psx_bail_flattened;
uint32_t g_debug_current_func_addr;
int g_insn_log_frozen;
uint64_t psx_get_cycle_count(void) { abort(); }
uint32_t psx_host_read_word(uint32_t addr) { (void)addr; abort(); }
int dirty_ram_text_image_registered(void) { abort(); }
int psx_game_address_in_text(uint32_t addr) { (void)addr; abort(); }
int psx_game_text_native_ok(uint32_t addr) { (void)addr; abort(); }
void mod_runtime_on_dispatch(uint32_t target) { (void)target; abort(); }
void text_xlate_on_dispatch(struct CPUState* cpu, uint32_t target) { (void)cpu; (void)target; abort(); }
void psx_bail_record(uint32_t site_ra, uint32_t site_sp, uint32_t wild_pc, uint32_t guest_sp) {
    (void)site_ra; (void)site_sp; (void)wild_pc; (void)guest_sp; abort();
}
int parity_trace_is_armed(void) { abort(); }
void parity_trace_record(parity_kind_t kind, uint32_t pc, uint32_t ra, uint32_t sp, uint32_t target,
                         parity_read_word_fn read_word, void* ctx) {
    (void)kind; (void)pc; (void)ra; (void)sp; (void)target; (void)read_word; (void)ctx; abort();
}
#endif
