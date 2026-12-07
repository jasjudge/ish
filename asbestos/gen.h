#ifndef EMU_GEN_H
#define EMU_GEN_H

#include "asbestos/asbestos.h"
#include "asbestos/jit.h"
#include "emu/tlb.h"

struct gen_state {
    addr_t ip;
    addr_t orig_ip;
    unsigned long orig_ip_extra;
    struct fiber_block *block;
    unsigned size;
    unsigned capacity;
    unsigned jump_ip[2];
    unsigned block_patch_ip; // for call/call_indir gadgets

    // What the current instruction does with the flags. Set by the macros that
    // know, everything else is assumed to need them.
    enum {
        flags_used, // might read the flags, or leave some of them alone
        flags_ignored, // doesn't read or write the flags
        flags_set, // sets all the flags without reading any of them
    } flags;
    // If the flags set by the last instruction turn out not to be needed, the
    // gadget at this index can be replaced. 0 if there isn't one.
    unsigned flags_gadget;
    void (*flags_gadget_replacement)(void);
    // the same, for the current instruction
    unsigned new_flags_gadget;
    void (*new_flags_gadget_replacement)(void);

    struct jit_op *jit_ops;
    unsigned jit_count, jit_capacity;
};

void gen_start(addr_t addr, struct gen_state *state);
void gen_exit(struct gen_state *state);
void gen_end(struct gen_state *state);

int gen_step(struct gen_state *state, struct tlb *tlb);

#endif
