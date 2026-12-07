#ifndef ASBESTOS_JIT_H
#define ASBESTOS_JIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Precompiled code for ARM. Blocks are generated as a list of gadgets like usual,
// and also as a list of struct jit_op for the ones this understands. Runs of those
// get looked up in a table of code that was compiled ahead of time and is built
// into the app. If it's there, it replaces the first gadget in the run. Everything
// else still uses the regular gadgets.
//
// The code comes from running programs on a Mac with a JIT, see tools/precompile.py.

struct gen_state;

struct jit_op {
    enum {
        jit_barrier, // don't combine what's before this with what's after
        jit_mov, // reg, or imm if src_reg is -1
        jit_lea,
        jit_load,
        jit_store, // src_reg, or imm if it's -1
        jit_alu, // with src_reg, imm, or memory
        jit_alu_mem_dst, // cmp or test on memory, with src_reg or imm
        jit_shift,
        jit_movzx8,
        jit_push, jit_pop,
        jit_incdec,
        jit_cmov,
        jit_jcc, jit_jmp,
    } kind;
    enum { jit_add, jit_sub, jit_and, jit_or, jit_xor, jit_cmp, jit_test, jit_shl, jit_shr, jit_sar } alu;
    int size; // in bits
    bool sign;
    bool has_mem;
    int src_reg, dst_reg; // -1 if not a register
    uint32_t imm;
    int cond; // enum cond in gen.c
    bool negate;

    // address. base and index can be -1
    int base, index, shift;
    int32_t offset;
    bool gs;

    // where it is in the block
    unsigned start, end;
    unsigned ip_index; // the original ip, for segfaults
    // if this gadget is different by the end, the flags aren't needed
    unsigned flags_index;
    unsigned long flags_gadget;
};

// Compile code when it isn't in the table. This only works on a Mac.
bool jit_init(size_t size);
bool jit_enabled(void);
struct jit_op *jit_new_op(struct gen_state *state, int kind, unsigned start);
// Call after gen_end. Replaces gadgets with precompiled code.
void jit_compile(struct gen_state *state);
void jit_free_ops(struct gen_state *state);
// Write everything that gets compiled to a file, for tools/precompile.py
void jit_record(const char *path);

struct jit_stats { size_t used, size; unsigned long blocks, runs, precompiled_runs, ops, words, words_jitted; };
extern struct jit_stats jit_stats;

#endif
