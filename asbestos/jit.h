#ifndef ASBESTOS_JIT_H
#define ASBESTOS_JIT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// An optional JIT for ARM. Blocks are generated as a list of gadgets like usual,
// and also as a list of struct jit_op for the ones the JIT understands. Then each
// run of those gets compiled into a single gadget, which replaces the first one
// in the run. Everything else still uses the regular gadgets.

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

// rx and rw must be the same memory
void jit_init(void *rx, void *rw, size_t size);
// Allocates the memory itself, which is only possible on a Mac
bool jit_init_self(size_t size);
// Waits for a debugger running experiments/jit-helper.py to allocate it, which is
// the only way on iOS. Can be called while programs are already running.
bool jit_init_debugger(size_t size);
bool jit_enabled(void);
struct jit_op *jit_new_op(struct gen_state *state, int kind, unsigned start);
// Call after gen_end
void jit_compile(struct gen_state *state);
void jit_free_ops(struct gen_state *state);
// Write everything that gets compiled to a file, for tools/precompile.py
void jit_record(const char *path);

struct jit_stats { size_t used, size; unsigned long blocks, runs, precompiled_runs, ops, words, words_jitted; };
extern struct jit_stats jit_stats;

#endif
