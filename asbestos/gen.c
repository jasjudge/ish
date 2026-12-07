#include <assert.h>
#include <stdint.h>
#include "asbestos/gen.h"
#include "emu/modrm.h"
#include "emu/cpuid.h"
#include "emu/fpu.h"
#include "emu/vec.h"
#include "emu/interrupt.h"

static int gen_step32(struct gen_state *state, struct tlb *tlb);
static int gen_step16(struct gen_state *state, struct tlb *tlb);

int gen_step(struct gen_state *state, struct tlb *tlb) {
    state->orig_ip = state->ip;
    state->orig_ip_extra = 0;
    state->flags = flags_used;
    state->new_flags_gadget = 0;
    int res = gen_step32(state, tlb);

    // Setting the flags is usually more work than the instruction itself, so
    // don't if they're about to be set again. If there's an instruction in
    // between that segfaults, a signal handler could see the wrong flags, but
    // nothing that runs after it returns can.
    if (state->flags == flags_set && state->flags_gadget != 0)
        state->block->code[state->flags_gadget] = (unsigned long) state->flags_gadget_replacement;
    if (state->flags != flags_ignored) {
        state->flags_gadget = state->flags == flags_set ? state->new_flags_gadget : 0;
        state->flags_gadget_replacement = state->new_flags_gadget_replacement;
    }
    return res;
}

static void gen(struct gen_state *state, unsigned long thing) {
    assert(state->size <= state->capacity);
    if (state->size >= state->capacity) {
        state->capacity *= 2;
        struct fiber_block *bigger_block = realloc(state->block,
                sizeof(struct fiber_block) + state->capacity * sizeof(unsigned long));
        if (bigger_block == NULL) {
            die("out of memory while carcinizing");
        }
        state->block = bigger_block;
    }
    assert(state->size < state->capacity);
    state->block->code[state->size++] = thing;
}

void gen_start(addr_t addr, struct gen_state *state) {
    state->capacity = FIBER_BLOCK_INITIAL_CAPACITY;
    state->size = 0;
    state->ip = addr;
    for (int i = 0; i <= 1; i++) {
        state->jump_ip[i] = 0;
    }
    state->block_patch_ip = 0;
    state->flags_gadget = 0;
    state->jit_ops = NULL;
    state->jit_count = state->jit_capacity = 0;

    struct fiber_block *block = malloc(sizeof(struct fiber_block) + state->capacity * sizeof(unsigned long));
    state->block = block;
    block->addr = addr;
}

void gen_end(struct gen_state *state) {
    struct fiber_block *block = state->block;
    for (int i = 0; i <= 1; i++) {
        if (state->jump_ip[i] != 0) {
            block->jump_ip[i] = &block->code[state->jump_ip[i]];
            block->old_jump_ip[i] = *block->jump_ip[i];
        } else {
            block->jump_ip[i] = NULL;
        }

        list_init(&block->jumps_from[i]);
        list_init(&block->jumps_from_links[i]);
    }
    if (state->block_patch_ip != 0) {
        block->code[state->block_patch_ip] = (unsigned long) block;
    }
    if (block->addr != state->ip)
        block->end_addr = state->ip - 1;
    else
        block->end_addr = block->addr;
    list_init(&block->chain);
    block->is_jetsam = false;
    for (int i = 0; i <= 1; i++) {
        list_init(&block->page[i]);
    }
}

void gen_exit(struct gen_state *state) {
    extern void gadget_exit(void);
    // in case the last instruction didn't end the block
    gen(state, (unsigned long) gadget_exit);
    gen(state, state->ip);
}

#define DECLARE_LOCALS \
    dword_t addr_offset = 0; \
    bool end_block = false; \
    bool seg_gs = false

#define FINISH \
    return !end_block

#define RESTORE_IP state->ip = state->orig_ip
#define _READIMM(name, size) do {\
    state->ip += size/8; \
    if (!tlb_read(tlb, state->ip - size/8, &name, size/8)) SEGFAULT; \
} while (0)

#define READMODRM if (!modrm_decode32(&state->ip, tlb, &modrm)) SEGFAULT
#define READADDR _READIMM(addr_offset, 32)
#define SEG_GS() seg_gs = true

// This should stay in sync with the definition of .gadget_array in gadgets.h
enum arg {
    arg_reg_a, arg_reg_c, arg_reg_d, arg_reg_b, arg_reg_sp, arg_reg_bp, arg_reg_si, arg_reg_di,
    arg_imm, arg_mem, arg_addr, arg_gs,
    arg_count, arg_invalid,
    // the following should not be synced with the list mentioned above (no gadgets implement them)
    arg_modrm_val, arg_modrm_reg,
    arg_xmm_modrm_val, arg_xmm_modrm_reg,
    arg_mm_modrm_val, arg_mm_modrm_reg,
    arg_mem_addr, arg_1,
};

enum size {
    size_8, size_16, size_32,
    size_count,
    size_64, size_80, size_128, // bonus sizes
};

// sync with COND_LIST in control.S
enum cond {
    cond_O, cond_B, cond_E, cond_BE, cond_S, cond_P, cond_L, cond_LE,
    cond_count,
};

enum repeat {
    rep_once, rep_repz, rep_repnz,
    rep_count,
    rep_rep = rep_repz,
};

typedef void (*gadget_t)(void);

#define GEN(thing) gen(state, (unsigned long) (thing))
#define g(g) do { extern void gadget_##g(void); GEN(gadget_##g); } while (0)
#define gg(_g, a) do { g(_g); GEN(a); } while (0)
#define ggg(_g, a, b) do { g(_g); GEN(a); GEN(b); } while (0)
#define gggg(_g, a, b, c) do { g(_g); GEN(a); GEN(b); GEN(c); } while (0)
#define ggggg(_g, a, b, c, d) do { g(_g); GEN(a); GEN(b); GEN(c); GEN(d); } while (0)
#define gggggg(_g, a, b, c, d, e) do { g(_g); GEN(a); GEN(b); GEN(c); GEN(d); GEN(e); } while (0)
#define ga(g, i) do { extern gadget_t g##_gadgets[]; if (g##_gadgets[i] == NULL) UNDEFINED; GEN(g##_gadgets[i]); } while (0)
#define gag(g, i, a) do { ga(g, i); GEN(a); } while (0)
#define gagg(g, i, a, b) do { ga(g, i); GEN(a); GEN(b); } while (0)
#define gz(g, z) ga(g, sz(z))
#define h(h) gg(helper_0, h)
#define hh(h, a) ggg(helper_1, h, a)
#define hhh(h, a, b) gggg(helper_2, h, a, b)
#define h_read(h, z) do { g_addr(); ggg(helper_read##z, state->orig_ip, h##z); } while (0)
#define h_write(h, z) do { g_addr(); ggg(helper_write##z, state->orig_ip, h##z); } while (0)
#define UNDEFINED do { gggg(interrupt, INT_UNDEFINED, state->orig_ip, state->orig_ip); return false; } while (0)
#define SEGFAULT do { gggg(interrupt, INT_GPF, state->orig_ip, tlb->segfault_addr); return false; } while (0)

static inline int sz(int size) {
    switch (size) {
        case 8: return size_8;
        case 16: return size_16;
        case 32: return size_32;
        default: return -1;
    }
}

bool gen_addr(struct gen_state *state, struct modrm *modrm, bool seg_gs) {
#if defined(__aarch64__)
    if (modrm->base != reg_none && modrm->type == modrm_mem_si) {
        gag(addr_si, modrm->base * 32 + modrm->index * 4 + modrm->shift, modrm->offset);
        if (seg_gs)
            g(seg_gs);
        return true;
    }
#endif
    if (modrm->base == reg_none)
        gg(addr_none, modrm->offset);
    else
        gag(addr, modrm->base, modrm->offset);
    if (modrm->type == modrm_mem_si)
        ga(si, modrm->index * 4 + modrm->shift);
    if (seg_gs)
        g(seg_gs);
    return true;
}
#define g_addr() gen_addr(state, &modrm, seg_gs)

// this really wants to use all the locals of the decoder, which we can do
// really nicely in gcc using nested functions, but that won't work in clang,
// so we explicitly pass 500 arguments. sorry for the mess
static inline bool gen_op(struct gen_state *state, gadget_t *gadgets, enum arg arg, struct modrm *modrm, uint64_t *imm, int size, bool seg_gs, dword_t addr_offset) {
    size = sz(size);
    gadgets = gadgets + size * arg_count;

    switch (arg) {
        case arg_modrm_reg:
            // TODO find some way to assert that this won't overflow?
            arg = modrm->reg + arg_reg_a; break;
        case arg_modrm_val:
            if (modrm->type == modrm_reg)
                arg = modrm->base + arg_reg_a;
            else
                arg = arg_mem;
            break;
        case arg_mem_addr:
            arg = arg_mem;
            modrm->type = modrm_mem;
            modrm->base = reg_none;
            modrm->offset = addr_offset;
            break;
        case arg_1:
            arg = arg_imm;
            *imm = 1;
            break;
    }
    if (arg >= arg_count || gadgets[arg] == NULL) {
        UNDEFINED;
    }
    if (arg == arg_mem || arg == arg_addr) {
        if (!gen_addr(state, modrm, seg_gs))
            return false;
    }
    GEN(gadgets[arg]);
    if (arg == arg_imm)
        GEN(*imm);
    else if (arg == arg_mem)
        GEN(state->orig_ip | state->orig_ip_extra);
    return true;
}
#define op(type, thing, z) do { \
    extern gadget_t type##_gadgets[]; \
    if (!gen_op(state, type##_gadgets, arg_##thing, &modrm, &imm, z, seg_gs, addr_offset)) return false; \
} while (0)

#define load(thing, z) op(load, thing, z)
#define store(thing, z) op(store, thing, z)
// load-op-store
#define los(o, src, dst, z) load(dst, z); op(o, src, z); store(dst, z)
#define lo(o, src, dst, z) load(dst, z); op(o, src, z)

// Fused gadgets do the work of multiple gadgets, for the most common
// instructions. These functions return false if there isn't one that fits, in
// which case nothing has been generated.
#if defined(__aarch64__)
#define FUSED_TABLE(table) ({ extern gadget_t table##_gadgets[]; table##_gadgets; })
#define FUSED(table, i) FUSED_TABLE(table)[i]
#define FUSED2(table, i, j) FUSED(table, (i) * 8 + (j))

// returns the register an argument refers to, or -1 if it's something else
static inline int fused_reg(enum arg arg, struct modrm *modrm) {
    if (arg <= arg_reg_di)
        return arg - arg_reg_a;
    if (arg == arg_modrm_reg)
        return modrm->reg;
    if (arg == arg_modrm_val && modrm->type == modrm_reg)
        return modrm->base;
    return -1;
}
static inline bool fused_is_mem(enum arg arg, struct modrm *modrm) {
    return arg == arg_modrm_val && modrm->type != modrm_reg;
}
// whether the address is just a register plus an offset
static inline bool fused_simple_addr(struct modrm *modrm, bool seg_gs) {
    return modrm->type == modrm_mem && modrm->base != reg_none && !seg_gs;
}

static bool gen_fused_load(struct gen_state *state, gadget_t *base_gadgets, gadget_t *mem_gadgets, int reg, struct modrm *modrm, bool seg_gs) {
    if (fused_simple_addr(modrm, seg_gs)) {
        GEN(base_gadgets[modrm->base * 8 + reg]);
        GEN(modrm->offset);
    } else {
        gen_addr(state, modrm, seg_gs);
        GEN(mem_gadgets[reg]);
    }
    GEN(state->orig_ip | state->orig_ip_extra);
    return true;
}

static bool gen_fused_mov(struct gen_state *state, enum arg src, enum arg dst, struct modrm *modrm, uint64_t imm, int size, bool seg_gs) {
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    // for 8 bits, the registers after the first 4 are ah, ch, dh, bh
    if (size != 32 && src_reg >= 0 && (size == 16 || src_reg < 4) && fused_is_mem(dst, modrm)) {
        gen_addr(state, modrm, seg_gs);
        GEN(size == 8 ? FUSED(storem8_rm, src_reg) : FUSED(storem16_rm, src_reg));
        GEN(state->orig_ip | state->orig_ip_extra);
        return true;
    }
    if (size != 32)
        return false;
    if (src == arg_imm && fused_is_mem(dst, modrm)) {
        extern void gadget_storem_im(void);
        gen_addr(state, modrm, seg_gs);
        GEN(gadget_storem_im);
        GEN(state->orig_ip | state->orig_ip_extra);
        GEN(imm);
        return true;
    }
    if (src_reg >= 0 && dst_reg >= 0) {
        GEN(FUSED2(mov_rr, src_reg, dst_reg));
        return true;
    }
    if (src == arg_imm && dst_reg >= 0) {
        GEN(FUSED(mov_ri, dst_reg));
        GEN(imm);
        return true;
    }
    if (src == arg_addr && dst_reg >= 0 && fused_simple_addr(modrm, seg_gs)) {
        GEN(FUSED2(lea_br, modrm->base, dst_reg));
        GEN(modrm->offset);
        return true;
    }
    if (src == arg_addr && dst_reg >= 0) {
        gen_addr(state, modrm, seg_gs);
        GEN(FUSED(lea_mr, dst_reg));
        return true;
    }
    if (fused_is_mem(src, modrm) && dst_reg >= 0)
        return gen_fused_load(state, FUSED_TABLE(loadm_br), FUSED_TABLE(loadm_mr), dst_reg, modrm, seg_gs);
    if (src_reg >= 0 && fused_is_mem(dst, modrm))
        return gen_fused_load(state, FUSED_TABLE(storem_rb), FUSED_TABLE(storem_rm), src_reg, modrm, seg_gs);
    return false;
}

// movzx or movsx from memory
static bool gen_fused_mov_extend(struct gen_state *state, enum arg src, enum arg dst, struct modrm *modrm, int src_size, int dst_size, bool sign, bool seg_gs) {
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    if (src_size == 8 && dst_size == 32 && !sign && src_reg >= 0 && src_reg < 4 && dst_reg >= 0) {
        GEN(FUSED2(movzx8_rr, src_reg, dst_reg));
        return true;
    }
    if (dst_size != 32 || !fused_is_mem(src, modrm) || dst_reg < 0)
        return false;
    if (src_size == 8 && !sign)
        return gen_fused_load(state, FUSED_TABLE(loadm8_br), FUSED_TABLE(loadm8_mr), dst_reg, modrm, seg_gs);
    if (src_size == 16 && !sign)
        return gen_fused_load(state, FUSED_TABLE(loadm16_br), FUSED_TABLE(loadm16_mr), dst_reg, modrm, seg_gs);
    if (src_size == 8 && sign)
        return gen_fused_load(state, FUSED_TABLE(loadms8_br), FUSED_TABLE(loadms8_mr), dst_reg, modrm, seg_gs);
    if (src_size == 16 && sign)
        return gen_fused_load(state, FUSED_TABLE(loadms16_br), FUSED_TABLE(loadms16_mr), dst_reg, modrm, seg_gs);
    return false;
}

struct fused_alu {
    gadget_t *rr, *ri, *mr;
    // versions that don't set flags, NULL if that would mean doing nothing at all
    gadget_t *rr_nf, *ri_nf, *mr_nf;
};

static inline void fused_set_flags_gadget(struct gen_state *state, gadget_t replacement) {
    // must be called right before generating the gadget
    state->new_flags_gadget = replacement == NULL ? 0 : state->size;
    state->new_flags_gadget_replacement = replacement;
}

static bool gen_fused_alu(struct gen_state *state, const struct fused_alu *alu, enum arg src, enum arg dst, struct modrm *modrm, uint64_t imm, int size, bool seg_gs) {
    extern void gadget_nop(void), gadget_nop_1(void);
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    if (size != 32 || dst_reg < 0)
        return false;
    if (src_reg >= 0) {
        int i = src_reg * 8 + dst_reg;
        fused_set_flags_gadget(state, alu->rr_nf != NULL ? alu->rr_nf[i] : gadget_nop);
        GEN(alu->rr[i]);
        return true;
    }
    if (src == arg_imm) {
        fused_set_flags_gadget(state, alu->ri_nf != NULL ? alu->ri_nf[dst_reg] : gadget_nop_1);
        GEN(alu->ri[dst_reg]);
        GEN(imm);
        return true;
    }
    if (fused_is_mem(src, modrm)) {
        gen_addr(state, modrm, seg_gs);
        // can't replace this with nothing, because it could segfault
        fused_set_flags_gadget(state, alu->mr_nf != NULL ? alu->mr_nf[dst_reg] : NULL);
        GEN(alu->mr[dst_reg]);
        GEN(state->orig_ip | state->orig_ip_extra);
        return true;
    }
    return false;
}

// cmp and test that don't fit in gen_fused_alu
static bool gen_fused_cmp(struct gen_state *state, bool test, enum arg src, enum arg dst, struct modrm *modrm, uint64_t imm, int size, bool seg_gs) {
    extern void gadget_alu_cmp32_mi(void), gadget_alu_cmp8_mi(void), gadget_alu_test8_mi(void);
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    if (fused_is_mem(dst, modrm) && src == arg_imm) {
        gadget_t gadget = size == 32 && !test ? gadget_alu_cmp32_mi :
            size == 8 && !test ? gadget_alu_cmp8_mi :
            size == 8 && test ? gadget_alu_test8_mi : NULL;
        if (gadget == NULL)
            return false;
        gen_addr(state, modrm, seg_gs);
        GEN(gadget);
        GEN(state->orig_ip | state->orig_ip_extra);
        GEN(imm);
        return true;
    }
    if (fused_is_mem(dst, modrm) && src_reg >= 0 && size == 32 && !test) {
        gen_addr(state, modrm, seg_gs);
        GEN(FUSED(alu_cmp32_rm, src_reg));
        GEN(state->orig_ip | state->orig_ip_extra);
        return true;
    }
    if (size == 8 && dst_reg >= 0 && dst_reg < 4) {
        if (test && src_reg == dst_reg) {
            GEN(FUSED(alu_test8_self, dst_reg));
            return true;
        }
        if (!test && src == arg_imm) {
            GEN(FUSED(alu_cmp8_ri, dst_reg));
            GEN(imm);
            return true;
        }
    }
    return false;
}

static bool gen_fused_shift(struct gen_state *state, gadget_t *gadgets, gadget_t *nf_gadgets, enum arg count, enum arg dst, struct modrm *modrm, uint64_t imm, int size) {
    int dst_reg = fused_reg(dst, modrm);
    if (count == arg_1)
        imm = 1;
    else if (count != arg_imm)
        return false;
    imm &= 31;
    // shifting by 0 doesn't change the flags
    if (size != 32 || dst_reg < 0 || imm == 0)
        return false;
    state->flags = flags_set;
    fused_set_flags_gadget(state, nf_gadgets[dst_reg]);
    GEN(gadgets[dst_reg]);
    GEN(imm);
    return true;
}

static bool gen_fused_stack(struct gen_state *state, gadget_t *gadgets, enum arg arg, struct modrm *modrm, int size) {
    int reg = fused_reg(arg, modrm);
    if (size != 32 || reg < 0)
        return false;
    GEN(gadgets[reg]);
    GEN(state->orig_ip);
    return true;
}

// Same thing again, but for the JIT. These get called after the functions above
// return true.
static void jit_set_addr(struct jit_op *op, struct modrm *modrm, bool seg_gs) {
    op->has_mem = true;
    op->base = modrm->base == reg_none ? -1 : (int) modrm->base;
    if (modrm->type == modrm_mem_si) {
        op->index = modrm->index;
        op->shift = modrm->shift;
    }
    op->offset = modrm->offset;
    op->gs = seg_gs;
}

static bool jit_record_mov(struct gen_state *state, unsigned start, enum arg src, enum arg dst, struct modrm *modrm, uint64_t imm, int size, bool seg_gs) {
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    struct jit_op *op;
    if (fused_is_mem(dst, modrm)) {
        op = jit_new_op(state, jit_store, start);
        jit_set_addr(op, modrm, seg_gs);
        // mov imm, mem has the immediate after the ip
        op->ip_index = src_reg >= 0 ? op->end - 1 : op->end - 2;
    } else if (fused_is_mem(src, modrm)) {
        op = jit_new_op(state, jit_load, start);
        jit_set_addr(op, modrm, seg_gs);
        op->ip_index = op->end - 1;
    } else if (src == arg_addr) {
        op = jit_new_op(state, jit_lea, start);
        jit_set_addr(op, modrm, seg_gs);
    } else {
        op = jit_new_op(state, jit_mov, start);
    }
    op->src_reg = src_reg;
    op->dst_reg = dst_reg;
    op->imm = imm;
    op->size = size;
    return true;
}

static bool jit_record_mov_extend(struct gen_state *state, unsigned start, enum arg src, enum arg dst, struct modrm *modrm, int src_size, bool sign, bool seg_gs) {
    struct jit_op *op = jit_new_op(state, fused_is_mem(src, modrm) ? jit_load : jit_movzx8, start);
    if (fused_is_mem(src, modrm)) {
        jit_set_addr(op, modrm, seg_gs);
        op->ip_index = op->end - 1;
    }
    op->src_reg = fused_reg(src, modrm);
    op->dst_reg = fused_reg(dst, modrm);
    op->size = src_size;
    op->sign = sign;
    return true;
}

static bool jit_record_alu(struct gen_state *state, unsigned start, int alu, enum arg src, enum arg dst, struct modrm *modrm, uint64_t imm, int size, bool seg_gs) {
    bool mem_dst = fused_is_mem(dst, modrm);
    struct jit_op *op = jit_new_op(state, mem_dst ? jit_alu_mem_dst : jit_alu, start);
    op->alu = alu;
    op->size = size;
    op->src_reg = fused_reg(src, modrm);
    op->dst_reg = fused_reg(dst, modrm);
    op->imm = imm;
    if (mem_dst || fused_is_mem(src, modrm)) {
        jit_set_addr(op, modrm, seg_gs);
        // cmp imm, mem has the immediate after the ip
        op->ip_index = mem_dst && src == arg_imm ? op->end - 2 : op->end - 1;
    }
    if (!mem_dst && size == 32 && state->new_flags_gadget >= start) {
        op->flags_index = state->new_flags_gadget;
        op->flags_gadget = jit_enabled() ? state->block->code[op->flags_index] : 0;
    }
    return true;
}

static bool jit_record_shift(struct gen_state *state, unsigned start, int alu, enum arg count, enum arg dst, struct modrm *modrm, uint64_t imm) {
    struct jit_op *op = jit_new_op(state, jit_shift, start);
    op->alu = alu;
    op->imm = count == arg_1 ? 1 : imm & 31;
    op->dst_reg = fused_reg(dst, modrm);
    op->flags_index = state->new_flags_gadget;
    op->flags_gadget = jit_enabled() ? state->block->code[op->flags_index] : 0;
    return true;
}

static bool jit_record_stack(struct gen_state *state, unsigned start, int kind, enum arg arg, struct modrm *modrm) {
    struct jit_op *op = jit_new_op(state, kind, start);
    op->src_reg = op->dst_reg = fused_reg(arg, modrm);
    op->ip_index = op->end - 1;
    return true;
}

static void jit_record_incdec(struct gen_state *state, unsigned start, enum arg val, struct modrm *modrm, int size, bool dec) {
    if (size != 32 || fused_reg(val, modrm) < 0)
        return;
    struct jit_op *op = jit_new_op(state, jit_incdec, start);
    op->dst_reg = fused_reg(val, modrm);
    op->negate = dec;
}

static void jit_record_cmov(struct gen_state *state, unsigned start, unsigned first_op, int cond, bool negate, enum arg src, enum arg dst, struct modrm *modrm, int size) {
    if (!jit_enabled())
        return;
    // get rid of the mov that's inside of it
    state->jit_count = first_op;
    int src_reg = fused_reg(src, modrm);
    int dst_reg = fused_reg(dst, modrm);
    if (size != 32 || src_reg < 0 || dst_reg < 0)
        return;
    struct jit_op *op = jit_new_op(state, jit_cmov, start);
    op->cond = cond;
    op->negate = negate;
    op->src_reg = src_reg;
    op->dst_reg = dst_reg;
}

static void jit_record_jump(struct gen_state *state, unsigned start, int cond) {
    struct jit_op *op = jit_new_op(state, cond < 0 ? jit_jmp : jit_jcc, start);
    op->cond = cond;
}

#define jit_start unsigned jit_start_ = state->size
#define fused_mov(src, dst, z) ({ jit_start; gen_fused_mov(state, arg_##src, arg_##dst, &modrm, imm, z, seg_gs) && jit_record_mov(state, jit_start_, arg_##src, arg_##dst, &modrm, imm, z, seg_gs); })
#define fused_mov_extend(src, dst, zs, zd, sign) ({ jit_start; gen_fused_mov_extend(state, arg_##src, arg_##dst, &modrm, zs, zd, sign, seg_gs) && jit_record_mov_extend(state, jit_start_, arg_##src, arg_##dst, &modrm, zs, sign, seg_gs); })
#define fused_alu(o, src, dst, z) ({ \
    static const struct fused_alu alu = { \
        alu_##o##_rr_gadgets, alu_##o##_ri_gadgets, alu_##o##_mr_gadgets, \
        alu_##o##_nf_rr_gadgets, alu_##o##_nf_ri_gadgets, alu_##o##_nf_mr_gadgets, \
    }; \
    jit_start; \
    gen_fused_alu(state, &alu, arg_##src, arg_##dst, &modrm, imm, z, seg_gs) && jit_record_alu(state, jit_start_, jit_##o, arg_##src, arg_##dst, &modrm, imm, z, seg_gs); \
})
#define ALU_DECL(o) extern gadget_t alu_##o##_rr_gadgets[], alu_##o##_ri_gadgets[], alu_##o##_mr_gadgets[]
ALU_DECL(add); ALU_DECL(sub); ALU_DECL(and); ALU_DECL(or); ALU_DECL(xor); ALU_DECL(cmp); ALU_DECL(test);
ALU_DECL(add_nf); ALU_DECL(sub_nf); ALU_DECL(and_nf); ALU_DECL(or_nf); ALU_DECL(xor_nf);
#define alu_cmp_nf_rr_gadgets NULL
#define alu_cmp_nf_ri_gadgets NULL
#define alu_cmp_nf_mr_gadgets NULL
#define alu_test_nf_rr_gadgets NULL
#define alu_test_nf_ri_gadgets NULL
#define alu_test_nf_mr_gadgets NULL
#define fused_cmp(test, src, dst, z) ({ jit_start; gen_fused_cmp(state, test, arg_##src, arg_##dst, &modrm, imm, z, seg_gs) && jit_record_alu(state, jit_start_, test ? jit_test : jit_cmp, arg_##src, arg_##dst, &modrm, imm, z, seg_gs); })
#define fused_shift(o, count, val, z) ({ \
    extern gadget_t alu_##o##_ri_gadgets[], alu_##o##_nf_ri_gadgets[]; \
    jit_start; \
    gen_fused_shift(state, alu_##o##_ri_gadgets, alu_##o##_nf_ri_gadgets, arg_##count, arg_##val, &modrm, imm, z) && jit_record_shift(state, jit_start_, jit_##o, arg_##count, arg_##val, &modrm, imm); \
})
#define fused_stack(o, thing, z) ({ \
    extern gadget_t o##_r_gadgets[]; \
    jit_start; \
    gen_fused_stack(state, o##_r_gadgets, arg_##thing, &modrm, z) && jit_record_stack(state, jit_start_, jit_##o, arg_##thing, &modrm); \
})
#else
#define fused_mov(src, dst, z) false
#define jit_start
#define jit_record_incdec(...)
#define jit_record_cmov(...)
#define jit_record_jump(...)
#define fused_mov_extend(src, dst, zs, zd, sign) false
#define fused_shift(o, count, val, z) false
#define fused_cmp(test, src, dst, z) false
#define fused_alu(o, src, dst, z) false
#define fused_stack(o, thing, z) false
#endif

#define mov_keep_flags(src, dst,z) do { if (!fused_mov(src, dst, z)) { load(src, z); store(dst, z); } } while (0)
#define MOV(src, dst,z) do { state->flags = flags_ignored; mov_keep_flags(src, dst,z); } while (0)
#define MOVZX(src, dst,zs,zd) do { state->flags = flags_ignored; if (!fused_mov_extend(src, dst, zs, zd, false)) { load(src, zs); gz(zero_extend, zs); store(dst, zd); } } while (0)
#define MOVSX(src, dst,zs,zd) do { state->flags = flags_ignored; if (!fused_mov_extend(src, dst, zs, zd, true)) { load(src, zs); gz(sign_extend, zs); store(dst, zd); } } while (0)
// xchg must generate in this order to be atomic
#define XCHG(src, dst,z) load(src, z); op(xchg, dst, z); store(src, z)

#define fused_los(o, src, dst, z) do { state->flags = flags_set; if (!fused_alu(o, src, dst, z)) { los(o, src, dst, z); } } while (0)
#define ADD(src, dst,z) fused_los(add, src, dst, z)
#define OR(src, dst,z) fused_los(or, src, dst, z)
#define ADC(src, dst,z) los(adc, src, dst, z)
#define SBB(src, dst,z) los(sbb, src, dst, z)
#define AND(src, dst,z) fused_los(and, src, dst, z)
#define SUB(src, dst,z) fused_los(sub, src, dst, z)
#define XOR(src, dst,z) fused_los(xor, src, dst, z)
#define CMP(src, dst,z) do { state->flags = flags_set; if (!fused_alu(cmp, src, dst, z) && !fused_cmp(false, src, dst, z)) { lo(sub, src, dst, z); } } while (0)
#define TEST(src, dst,z) do { state->flags = flags_set; if (!fused_alu(test, src, dst, z) && !fused_cmp(true, src, dst, z)) { lo(and, src, dst, z); } } while (0)
#define NOT(val,z) load(val,z); gz(not, z); store(val,z)
#define NEG(val,z) imm = 0; load(imm,z); op(sub, val,z); store(val,z)

#define POP(thing,z) do { \
    state->flags = flags_ignored; \
    if (!fused_stack(pop, thing, z)) { \
        gg(pop, state->orig_ip); \
        state->orig_ip_extra = 1ul << 62; /* marks that on segfault the stack pointer should be adjusted */\
        store(thing, z); \
    } \
} while (0)
#define PUSH(thing,z) do { state->flags = flags_ignored; if (!fused_stack(push, thing, z)) { load(thing, z); gg(push, state->orig_ip); } } while (0)

#define INC(val,z) do { jit_start; load(val, z); gz(inc, z); store(val, z); jit_record_incdec(state, jit_start_, arg_##val, &modrm, z, false); } while (0)
#define DEC(val,z) do { jit_start; load(val, z); gz(dec, z); store(val, z); jit_record_incdec(state, jit_start_, arg_##val, &modrm, z, true); } while (0)

#define fake_ip (state->ip | (1ul << 63))

#define jump_ips(off1, off2) \
    state->jump_ip[0] = state->size + off1; \
    if (off2 != 0) \
        state->jump_ip[1] = state->size + off2
#define JMP(loc) load(loc, OP_SIZE); g(jmp_indir); end_block = true
#define JMP_REL(off) do { jit_start; gg(jmp, fake_ip + off); jump_ips(-1, 0); end_block = true; jit_record_jump(state, jit_start_, -1); } while (0)
#define JCXZ_REL(off) ggg(jcxz, fake_ip + off, fake_ip); jump_ips(-2, -1); end_block = true
#define jcc(cc, to, else) do { jit_start; gagg(jmp, cond_##cc, to, else); jump_ips(-2, -1); end_block = true; jit_record_jump(state, jit_start_, cond_##cc); } while (0)
#define J_REL(cc, off)  jcc(cc, fake_ip + off, fake_ip)
#define JN_REL(cc, off) jcc(cc, fake_ip, fake_ip + off)

// state->orig_ip: for use with page fault handler;
// -1: will be patched to block address in gen_end();
// fake_ip: the first one is the return address, used for saving to stack and verifying the cached ip in return cache is correct;
// fake_ip: the second one is the return target, patchable by return chaining.
#define CALL(loc) do { \
    load(loc, OP_SIZE); \
    ggggg(call_indir, state->orig_ip, -1, fake_ip, fake_ip); \
    state->block_patch_ip = state->size - 3; \
    jump_ips(-1, 0); \
    end_block = true; \
} while (0)
// the first four arguments are the same with CALL,
// the last one is the call target, patchable by return chaining.
#define CALL_REL(off) do { \
    gggggg(call, state->orig_ip, -1, fake_ip, fake_ip, fake_ip + off); \
    state->block_patch_ip = state->size - 4; \
    jump_ips(-2, -1); \
    end_block = true; \
} while (0)
#define RET_NEAR(imm) ggg(ret, state->orig_ip, 4 + imm); end_block = true
#define INT(code) gggg(interrupt, (uint8_t) code, state->ip, 0); end_block = true

#define SET(cc, dst) ga(set, cond_##cc); store(dst, 8)
#define SETN(cc, dst) ga(setn, cond_##cc); store(dst, 8)
// wins the prize for the most annoying instruction to generate
#define CMOV(cc, src, dst,z) do { \
    jit_start; \
    unsigned first_op = state->jit_count; \
    gag(skipn, cond_##cc, 0); \
    int start = state->size; \
    mov_keep_flags(src, dst, z); \
    state->block->code[start - 1] = (state->size - start) * sizeof(long); \
    jit_record_cmov(state, jit_start_, first_op, cond_##cc, false, arg_##src, arg_##dst, &modrm, z); \
} while (0)
#define CMOVN(cc, src, dst,z) do { \
    jit_start; \
    unsigned first_op = state->jit_count; \
    gag(skip, cond_##cc, 0); \
    int start = state->size; \
    mov_keep_flags(src, dst, z); \
    state->block->code[start - 1] = (state->size - start) * sizeof(long); \
    jit_record_cmov(state, jit_start_, first_op, cond_##cc, true, arg_##src, arg_##dst, &modrm, z); \
} while (0)

#define PUSHF() g(pushf)
#define POPF() g(popf)
#define SAHF g(sahf)
#define CLD g(cld)
#define STD g(std)

#define MUL18(val,z) MUL1(val,z)
#define MUL1(val,z) load(val, z); gz(mul, z)
#define IMUL1(val,z) load(val, z); gz(imul1, z)
#define DIV(val, z) load(val, z); gz(div, z)
#define IDIV(val, z) load(val, z); gz(idiv, z)
#define IMUL3(times, src, dst,z) load(src, z); op(imul, times, z); store(dst, z)
#define IMUL2(val, reg,z) IMUL3(val, reg, reg, z)

#define CVT ga(cvt, sz(oz))
#define CVTE ga(cvte, sz(oz))

#define ROL(count, val,z) los(rol, count, val, z)
#define ROR(count, val,z) los(ror, count, val, z)
#define RCL(count, val,z) los(rcl, count, val, z)
#define RCR(count, val,z) los(rcr, count, val, z)
#define SHL(count, val,z) do { if (!fused_shift(shl, count, val, z)) { los(shl, count, val, z); } } while (0)
#define SHR(count, val,z) do { if (!fused_shift(shr, count, val, z)) { los(shr, count, val, z); } } while (0)
#define SAR(count, val,z) do { if (!fused_shift(sar, count, val, z)) { los(sar, count, val, z); } } while (0)

#define SHLD(count, extra, dst,z) \
    load(dst,z); \
    if (arg_##count == arg_reg_c) op(shld_cl, extra,z); \
    else { op(shld_imm, extra,z); GEN(imm); } \
    store(dst,z)
#define SHRD(count, extra, dst,z) \
    load(dst,z); \
    if (arg_##count == arg_reg_c) op(shrd_cl, extra,z); \
    else { op(shrd_imm, extra,z); GEN(imm); } \
    store(dst,z)

#define BT(bit, val,z) lo(bt, val, bit, z)
#define BTC(bit, val,z) lo(btc, val, bit, z)
#define BTS(bit, val,z) lo(bts, val, bit, z)
#define BTR(bit, val,z) lo(btr, val, bit, z)
#define BSF(src, dst,z) los(bsf, src, dst, z)
#define BSR(src, dst,z) los(bsr, src, dst, z)

#define BSWAP(dst) ga(bswap, arg_##dst)

#define strop(op, rep, z) gag(op, sz(z) * size_count + rep_##rep, state->orig_ip)
#define STR(op, z) strop(op, once, z)
#define REP(op, z) strop(op, rep, z)
#define REPZ(op, z) strop(op, repz, z)
#define REPNZ(op, z) strop(op, repnz, z)

#define CMPXCHG(src, dst,z) load(src, z); op(cmpxchg, dst, z)
#define CMPXCHG8B(dst,z) g_addr(); gg(cmpxchg8b, state->orig_ip)
#define XADD(src, dst,z) XCHG(src, dst,z); ADD(src, dst,z)

void helper_rdtsc(struct cpu_state *cpu);
#define RDTSC h(helper_rdtsc)
#define CPUID() g(cpuid)

// atomic
#define atomic_op(type, src, dst,z) load(src, z); op(atomic_##type, dst, z)
#define ATOMIC_ADD(src, dst,z) atomic_op(add, src, dst, z)
#define ATOMIC_OR(src, dst,z) atomic_op(or, src, dst, z)
#define ATOMIC_ADC(src, dst,z) atomic_op(adc, src, dst, z)
#define ATOMIC_SBB(src, dst,z) atomic_op(sbb, src, dst, z)
#define ATOMIC_AND(src, dst,z) atomic_op(and, src, dst, z)
#define ATOMIC_SUB(src, dst,z) atomic_op(sub, src, dst, z)
#define ATOMIC_XOR(src, dst,z) atomic_op(xor, src, dst, z)
#define ATOMIC_INC(val,z) op(atomic_inc, val, z)
#define ATOMIC_DEC(val,z) op(atomic_dec, val, z)
#define ATOMIC_CMPXCHG(src, dst,z) atomic_op(cmpxchg, src, dst, z)
#define ATOMIC_XADD(src, dst,z) load(src, z); op(atomic_xadd, dst, z); store(src, z)
#define ATOMIC_BTC(bit, val,z) lo(atomic_btc, val, bit, z)
#define ATOMIC_BTS(bit, val,z) lo(atomic_bts, val, bit, z)
#define ATOMIC_BTR(bit, val,z) lo(atomic_btr, val, bit, z)
#define ATOMIC_CMPXCHG8B(dst,z) g_addr(); gg(atomic_cmpxchg8b, state->orig_ip)

// fpu
#define st_0 0
#define st_i modrm.rm_opcode
#define FLD() hh(fpu_ld, st_i);
#define FILD(val,z) h_read(fpu_ild, z)
#define FLDM(val,z) h_read(fpu_ldm, z)
#define FSTM(dst,z) h_write(fpu_stm, z)
#define FIST(dst,z) h_write(fpu_ist, z)
#define FXCH() hh(fpu_xch, st_i)
#define FCOM() hh(fpu_com, st_i)
#define FCOMM(val,z) h_read(fpu_comm, z)
#define FICOM(val,z) h_read(fpu_icom, z)
#define FUCOM() hh(fpu_ucom, st_i)
#define FUCOMI() hh(fpu_ucomi, st_i)
#define FCOMI() hh(fpu_comi, st_i)
#define FTST() h(fpu_tst)
#define FXAM() h(fpu_xam)
#define FST() hh(fpu_st, st_i)
#define FCHS() h(fpu_chs)
#define FABS() h(fpu_abs)
#define FLDC(what) hh(fpu_ldc, fconst_##what)
#define FPREM() h(fpu_prem)
#define FRNDINT() h(fpu_rndint)
#define FSCALE() h(fpu_scale)
#define FSQRT() h(fpu_sqrt)
#define FYL2X() h(fpu_yl2x)
#define F2XM1() h(fpu_2xm1)
#define FSTSW(dst) if (arg_##dst == arg_reg_a) g(fstsw_ax); else UNDEFINED
#define FSTCW(dst) if (arg_##dst == arg_reg_a) UNDEFINED; else h_write(fpu_stcw, 16)
#define FLDCW(dst) if (arg_##dst == arg_reg_a) UNDEFINED; else h_read(fpu_ldcw, 16)
#define FSTENV(val,z) h_write(fpu_stenv, z)
#define FLDENV(val,z) h_write(fpu_ldenv, z)
#define FSAVE(val,z) h_write(fpu_save, z)
#define FRESTORE(val,z) h_write(fpu_restore, z)
#define FCLEX() h(fpu_clex)
#define FINIT() h(fpu_init)
#define FPOP h(fpu_pop)
#define FINCSTP() h(fpu_incstp)
#define FADD(src, dst) hhh(fpu_add, src, dst)
#define FIADD(val,z) h_read(fpu_iadd, z)
#define FADDM(val,z) h_read(fpu_addm, z)
#define FSUB(src, dst) hhh(fpu_sub, src, dst)
#define FSUBM(val,z) h_read(fpu_subm, z)
#define FISUB(val,z) h_read(fpu_isub, z)
#define FISUBR(val,z) h_read(fpu_isubr, z)
#define FSUBR(src, dst) hhh(fpu_subr, src, dst)
#define FSUBRM(val,z) h_read(fpu_subrm, z)
#define FMUL(src, dst) hhh(fpu_mul, src, dst)
#define FIMUL(val,z) h_read(fpu_imul, z)
#define FMULM(val,z) h_read(fpu_mulm, z)
#define FDIV(src, dst) hhh(fpu_div, src, dst)
#define FIDIV(val,z) h_read(fpu_idiv, z)
#define FDIVM(val,z) h_read(fpu_divm, z)
#define FDIVR(src, dst) hhh(fpu_divr, src, dst)
#define FIDIVR(val,z) h_read(fpu_idivr, z)
#define FDIVRM(val,z) h_read(fpu_divrm, z)
#define FPATAN() h(fpu_patan)
#define FSIN() h(fpu_sin)
#define FCOS() h(fpu_cos)
#define FXTRACT() h(fpu_xtract)
#define FCMOVB(src) hh(fpu_cmovb, src)
#define FCMOVE(src) hh(fpu_cmove, src)
#define FCMOVBE(src) hh(fpu_cmovbe, src)
#define FCMOVU(src) hh(fpu_cmovu, src)
#define FCMOVNB(src) hh(fpu_cmovnb, src)
#define FCMOVNE(src) hh(fpu_cmovne, src)
#define FCMOVNBE(src) hh(fpu_cmovnbe, src)
#define FCMOVNU(src) hh(fpu_cmovnu, src)

// vector

static inline bool could_be_memory(enum arg arg) {
    return arg == arg_modrm_val || arg == arg_mm_modrm_val || arg == arg_xmm_modrm_val;
}

static inline uint16_t cpu_reg_offset(enum arg arg, int index) {
    if (arg == arg_xmm_modrm_reg || arg == arg_xmm_modrm_val)
        return CPU_OFFSET(xmm[index]);
    if (arg == arg_mm_modrm_reg || arg == arg_mm_modrm_val)
        return CPU_OFFSET(mm[index]);
    if (arg == arg_modrm_reg || arg == arg_modrm_val)
        return CPU_OFFSET(regs[index]);
    return 0;
}

#if defined(__aarch64__)
// Helpers that have a gadget that does the same thing, see gadgets-aarch64/vec.S
#define VEC_NATIVE_LIST(MOV, OP) \
    MOV(merge32) \
    MOV(merge64) \
    MOV(merge128) \
    MOV(zero128_copy32) \
    MOV(zero128_copy64) \
    MOV(zero128_copy128) \
    OP(single_fadd32) \
    OP(single_fadd64) \
    OP(single_fsub32) \
    OP(single_fsub64) \
    OP(single_fmul32) \
    OP(single_fmul64) \
    OP(single_fdiv32) \
    OP(single_fdiv64) \
    OP(single_fsqrt32) \
    OP(single_fsqrt64) \
    OP(cvtss2sd32) \
    OP(cvtsd2ss64) \
    OP(add_ps128) \
    OP(add_pd128) \
    OP(sub_ps128) \
    OP(sub_pd128) \
    OP(mul_ps128) \
    OP(mul_pd128) \
    OP(add_b128) \
    OP(add_w128) \
    OP(add_d128) \
    OP(add_q128) \
    OP(sub_b128) \
    OP(sub_w128) \
    OP(sub_d128) \
    OP(sub_q128) \
    OP(and_dq128) \
    OP(or_dq128) \
    OP(xor_dq128) \
    OP(andn128) \


#define OP_DECL(name) extern void gadget_vec_native_reg_##name(void), gadget_vec_native_read_##name(void);
#define MOV_DECL(name) OP_DECL(name) extern void gadget_vec_native_write_##name(void);
VEC_NATIVE_LIST(MOV_DECL, OP_DECL)
#define OP_ENTRY(name) {(void (*)(void)) vec_##name, gadget_vec_native_reg_##name, gadget_vec_native_read_##name, NULL},
#define MOV_ENTRY(name) {(void (*)(void)) vec_##name, gadget_vec_native_reg_##name, gadget_vec_native_read_##name, gadget_vec_native_write_##name},
static const struct vec_native {
    void (*helper)(void);
    gadget_t reg, read, write;
} vec_natives[] = {
    VEC_NATIVE_LIST(MOV_ENTRY, OP_ENTRY)
};

static const struct vec_native *find_vec_native(void (*helper)(void)) {
    for (size_t i = 0; i < array_size(vec_natives); i++)
        if (vec_natives[i].helper == helper)
            return &vec_natives[i];
    return NULL;
}
#endif

static inline bool gen_vec(enum arg src, enum arg dst, void (*helper)(void), gadget_t read_mem_gadget, gadget_t write_mem_gadget, gadget_t fast_read_mem_gadget, gadget_t fast_write_mem_gadget, struct gen_state *state, struct modrm *modrm, uint8_t imm, bool seg_gs, bool has_imm) {
    bool rm_is_src = !could_be_memory(dst);
    enum arg rm = rm_is_src ? src : dst;
    enum arg reg = rm_is_src ? dst : src;

    uint16_t reg_offset = cpu_reg_offset(reg, modrm->opcode);
    uint16_t rm_reg_offset = cpu_reg_offset(rm, modrm->rm_opcode);
    assert(reg_offset != 0);

    if (could_be_memory(rm) && modrm->type != modrm_reg)
        rm = arg_mem;

    uint64_t imm_arg = 0;
    if (has_imm)
        imm_arg = (uint64_t) imm << 32;

#if defined(__aarch64__)
    // The other gadgets are only needed if the helper uses general purpose registers
    if (reg != arg_modrm_reg && rm != arg_modrm_val) {
        extern void gadget_vec_fast_reg(void), gadget_vec_fast_imm(void);
        const struct vec_native *native = has_imm ? NULL : find_vec_native(helper);
        if (rm == arg_imm) {
            GEN(gadget_vec_fast_imm);
            GEN(helper);
            GEN(((uint16_t) imm) | (cpu_reg_offset(reg, modrm->rm_opcode) << 16));
        } else if (rm != arg_mem) {
            assert(rm_reg_offset != 0);
            uint64_t offsets = rm_is_src ?
                rm_reg_offset | (reg_offset << 16) :
                reg_offset | (rm_reg_offset << 16);
            if (native != NULL) {
                GEN(native->reg);
                GEN(offsets);
            } else {
                GEN(gadget_vec_fast_reg);
                GEN(helper);
                GEN(offsets | imm_arg);
            }
        } else {
            gen_addr(state, modrm, seg_gs);
            gadget_t native_gadget = native == NULL ? NULL : rm_is_src ? native->read : native->write;
            if (native_gadget != NULL) {
                GEN(native_gadget);
                GEN(state->orig_ip);
                GEN(reg_offset);
            } else {
                GEN(rm_is_src ? fast_read_mem_gadget : fast_write_mem_gadget);
                GEN(state->orig_ip);
                GEN(helper);
                GEN(reg_offset | imm_arg);
            }
        }
        return true;
    }
#endif

    switch (rm) {
        case arg_xmm_modrm_val:
        case arg_mm_modrm_val:
        case arg_modrm_val:
            assert(rm_reg_offset != 0);
            if (!has_imm)
                g(vec_helper_reg);
            else
                g(vec_helper_reg_imm);
            GEN(helper);
            // first byte is src, second byte is dst
            uint64_t arg;
            if (rm_is_src)
                arg = rm_reg_offset | (reg_offset << 16);
            else
                arg = reg_offset | (rm_reg_offset << 16);
            GEN(arg | imm_arg);
            break;

        case arg_mem:
            gen_addr(state, modrm, seg_gs);
            GEN(rm_is_src ? read_mem_gadget : write_mem_gadget);
            GEN(state->orig_ip);
            GEN(helper);
            GEN(reg_offset | imm_arg);
            break;

        case arg_imm:
            // TODO: support immediates and opcode
            g(vec_helper_imm);
            GEN(helper);
            // This is rm_opcode instead of opcode because PSRLQ is weird like that
            GEN(((uint16_t) imm) | (cpu_reg_offset(reg, modrm->rm_opcode) << 16));
            break;

        default: die("unimplemented vecarg");
    }
    return true;
}

#if defined(__aarch64__)
#define vec_fast_decl(z) extern void gadget_vec_fast_read##z(void), gadget_vec_fast_write##z(void)
#define vec_fast_read(z) gadget_vec_fast_read##z
#define vec_fast_write(z) gadget_vec_fast_write##z
#else
#define vec_fast_decl(z)
#define vec_fast_read(z) NULL
#define vec_fast_write(z) NULL
#endif
#define has_imm_ false
#define has_imm__imm true
#define _v(src, dst, helper, _imm, z) do { \
    extern void gadget_vec_helper_read##z##_imm(void); \
    extern void gadget_vec_helper_write##z##_imm(void); \
    vec_fast_decl(z); \
    if (!gen_vec(src, dst, (void (*)(void)) helper, gadget_vec_helper_read##z##_imm, gadget_vec_helper_write##z##_imm, vec_fast_read(z), vec_fast_write(z), state, &modrm, imm, seg_gs, has_imm_##_imm)) return false; \
} while (0)
#define v_(op, src, dst, _imm,z) _v(arg_##src, arg_##dst, vec_##op##z, _imm,z)
#define v(op, src, dst,z) v_(op, src, dst,,z)
#define v_imm(op, src, dst,z) v_(op, src, dst, _imm,z)

#define vec_dst_size_modrm_val 32
#define vec_dst_size_mm_modrm_val 64
#define vec_dst_size_mm_modrm_reg 64
#define vec_dst_size_xmm_modrm_val 128
#define vec_dst_size_xmm_modrm_reg 128
// you always want to merge when storing to memory
// default is to never merge otherwise
#define VMOV(src, dst, z) \
    if (could_be_memory(arg_##dst) && modrm.type != modrm_reg) { \
        v(merge, src, dst,z); \
    } else { \
        v(glue3(zero, vec_dst_size_##dst, _copy), src, dst,z); \
    }
// this will additionally merge if both src and dst are registers, e.g. movss
#define VMOV_MERGE_REG(src, dst, z) \
    if (modrm.type == modrm_reg || could_be_memory(arg_##dst)) { \
        v(merge, src, dst,z); \
    } else { \
        v(glue3(zero, vec_dst_size_##dst, _copy), src, dst,z); \
    }

#define VCOMPARE(src, dst,z) v(compare, src, dst,z)
#define V_OP(op, src, dst, z) v(op, src, dst, z)
#define V_OP_IMM(op, src, dst, z) v_imm(op, src, dst, z)

#define DECODER_RET static int
#define DECODER_NAME gen_step
#define DECODER_ARGS struct gen_state *state, struct tlb *tlb
#define DECODER_PASS_ARGS state, tlb

#define OP_SIZE 32
#include "emu/decode.h"
#undef OP_SIZE
#define OP_SIZE 16
#include "emu/decode.h"
#undef OP_SIZE
