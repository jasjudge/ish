#include <stdlib.h>
#include <string.h>
#if defined(__APPLE__)
// before misc.h, which redefines fallthrough
#include <mach/mach.h>
#include <sys/mman.h>
#include <libkern/OSCacheControl.h>
#include <unistd.h>
#endif
#include "asbestos/asbestos.h"
#include "asbestos/frame.h"
#include "asbestos/gen.h"
#include "asbestos/jit.h"
#include "emu/cpu.h"
#include "emu/tlb.h"

struct jit_stats jit_stats;

#if defined(__aarch64__) && defined(__APPLE__)

static char *jit_rx, *jit_rw;
static size_t jit_size, jit_used;
static lock_t jit_lock = LOCK_INITIALIZER;

void jit_init(void *rx, void *rw, size_t size) {
    jit_rw = rw;
    jit_size = jit_stats.size = size;
    jit_used = 0;
    __atomic_store_n(&jit_rx, rx, __ATOMIC_SEQ_CST);
}

bool jit_init_self(size_t size) {
    void *rw = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (rw == MAP_FAILED)
        return false;
    vm_address_t rx = 0;
    vm_prot_t cur, max;
    if (vm_remap(mach_task_self(), &rx, size, 0, VM_FLAGS_ANYWHERE, mach_task_self(), (vm_address_t) rw, FALSE, &cur, &max, VM_INHERIT_NONE) != KERN_SUCCESS)
        return false;
    if (mprotect((void *) rx, size, PROT_READ | PROT_EXEC) < 0)
        return false;
    jit_init((void *) rx, rw, size);
    return true;
}

// x16 = 1: allocate x1 bytes of executable memory, and return it in x0
// x16 = 0: detach
__attribute__((naked, noinline)) static void *debugger_allocate(void *UNUSED(addr), size_t UNUSED(size)) {
    __asm__("mov x16, #1\n brk #0xf00d\n ret");
}
__attribute__((naked, noinline)) static void debugger_detach(void) {
    __asm__("mov x16, #0\n brk #0xf00d\n ret");
}

bool jit_init_debugger(size_t size) {
    extern int csops(pid_t pid, unsigned ops, void *addr, size_t size);
    uint32_t flags = 0;
    while (csops(getpid(), 0 /* CS_OPS_STATUS */, &flags, sizeof(flags)) < 0 || !(flags & 0x10000000 /* CS_DEBUGGED */))
        usleep(100000);

    void *rx = debugger_allocate(NULL, size);
    bool ok = rx != NULL && (uintptr_t) rx % 16384 == 0;
    vm_address_t rw = 0;
    vm_prot_t cur, max;
    ok = ok && vm_remap(mach_task_self(), &rw, size, 0, VM_FLAGS_ANYWHERE, mach_task_self(), (vm_address_t) rx, FALSE, &cur, &max, VM_INHERIT_NONE) == KERN_SUCCESS;
    ok = ok && vm_protect(mach_task_self(), rw, size, FALSE, VM_PROT_READ | VM_PROT_WRITE) == KERN_SUCCESS;
    debugger_detach();
    if (ok)
        jit_init(rx, (void *) rw, size);
    return ok;
}

bool jit_enabled(void) {
    return jit_rx != NULL;
}

struct jit_op *jit_new_op(struct gen_state *state, int kind, unsigned start) {
    static struct jit_op dummy;
    if (!jit_enabled())
        return &dummy;
    if (state->jit_count >= state->jit_capacity) {
        state->jit_capacity = state->jit_capacity ? state->jit_capacity * 2 : 32;
        state->jit_ops = realloc(state->jit_ops, state->jit_capacity * sizeof(struct jit_op));
        if (state->jit_ops == NULL)
            die("out of memory for jit");
    }
    struct jit_op *op = &state->jit_ops[state->jit_count++];
    *op = (struct jit_op) {.kind = kind, .start = start, .end = state->size, .src_reg = -1, .dst_reg = -1, .base = -1, .index = -1};
    return op;
}

void jit_free_ops(struct gen_state *state) {
    free(state->jit_ops);
    state->jit_ops = NULL;
}

// ==== assembler ====

// see gadgets.h for what the registers are used for
enum { CPU = 1, TLB = 2, ADDR = 3, IP = 28, ZR = 31 };
static const int guest_regs[] = {20, 22, 23, 21, 27, 26, 24, 25}; // sync with enum reg32
#define G(reg) guest_regs[reg]
// also used: w0, x8-x12 for temporary values, x19 for calling helpers
enum { EQ, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };

#define MAX_CODE 8192
#define MAX_SLOW 128
#define MAX_RUN_WORDS 400

struct slow_path {
    uint32_t *miss_branch, *cross_branch, *back;
    bool write;
    int bytes;
    uint32_t access; // the instruction to do, with the address in x3
    unsigned ip_off;
};

struct emitter {
    uint32_t code[MAX_CODE];
    uint32_t *p;
    bool overflow;
    struct slow_path slow[MAX_SLOW];
    int num_slow;
    struct { uint32_t *at; uint64_t value; } literals[MAX_SLOW * 4];
    int num_literals;
    struct { uint32_t *at; uint64_t target; } exits[16];
    int num_exits;
    unsigned start; // index of the first word in the run
    enum { live_none, live_sub, live_add, live_logic, live_inc, live_zs } live; // what set the host flags
};

static void emit(struct emitter *e, uint32_t insn) {
    if (e->p >= e->code + MAX_CODE) {
        e->overflow = true;
        e->p = e->code;
    }
    *e->p++ = insn;
}
#define E(insn) emit(e, insn)

static void mov_imm(struct emitter *e, int rd, uint32_t imm) {
    if ((imm & 0xffff0000) == 0) {
        E(0x52800000 | imm << 5 | rd); // movz
    } else if ((~imm & 0xffff0000) == 0) {
        E(0x12800000 | (~imm & 0xffff) << 5 | rd); // movn
    } else {
        E(0x52800000 | (imm & 0xffff) << 5 | rd);
        E(0x72a00000 | (imm >> 16) << 5 | rd); // movk lsl 16
    }
}
static void mov_reg(struct emitter *e, int rd, int rn) { if (rd != rn) E(0x2a0003e0 | rn << 16 | rd); }
// 32-bit, with an optional left shift
static void add_reg(struct emitter *e, int rd, int rn, int rm, int lsl) { E(0x0b000000 | rm << 16 | lsl << 10 | rn << 5 | rd); }
// 32-bit, without setting flags
static void add_imm(struct emitter *e, int rd, int rn, int32_t imm, int tmp) {
    if (imm == 0) {
        mov_reg(e, rd, rn);
    } else if (imm > 0 && imm < 4096) {
        E(0x11000000 | imm << 10 | rn << 5 | rd);
    } else if (imm < 0 && imm > -4096) {
        E(0x51000000 | -imm << 10 | rn << 5 | rd);
    } else {
        mov_imm(e, tmp, imm);
        add_reg(e, rd, rn, tmp, 0);
    }
}
static void ldr_w(struct emitter *e, int rt, int rn, unsigned off) { E(0xb9400000 | off / 4 << 10 | rn << 5 | rt); }
static void str_w(struct emitter *e, int rt, int rn, unsigned off) { E(0xb9000000 | off / 4 << 10 | rn << 5 | rt); }
static void ldr_x(struct emitter *e, int rt, int rn, unsigned off) { E(0xf9400000 | off / 8 << 10 | rn << 5 | rt); }
static void str_x(struct emitter *e, int rt, int rn, unsigned off) { E(0xf9000000 | off / 8 << 10 | rn << 5 | rt); }
static void strb_w(struct emitter *e, int rt, int rn, unsigned off) { E(0x39000000 | off << 10 | rn << 5 | rt); }
static void ldrb_w(struct emitter *e, int rt, int rn, unsigned off) { E(0x39400000 | off << 10 | rn << 5 | rt); }
static void cset(struct emitter *e, int rd, int cond) { E(0x1a9f07e0 | (cond ^ 1) << 12 | rd); }
static void br(struct emitter *e, int rn) { E(0xd61f0000 | rn << 5); }
static void blr(struct emitter *e, int rn) { E(0xd63f0000 | rn << 5); }

static void patch(uint32_t *at, uint32_t *target) {
    int32_t d = target - at;
    if ((*at & 0xfc000000) == 0x14000000) // b
        *at |= d & 0x3ffffff;
    else if ((*at & 0x7e000000) == 0x36000000) // tbz, tbnz
        *at |= (d & 0x3fff) << 5;
    else // b.cond, cbz, cbnz, ldr literal
        *at |= (d & 0x7ffff) << 5;
}
static uint32_t *branch(struct emitter *e, uint32_t insn) { E(insn); return e->p - 1; }
#define B 0x14000000
#define B_COND(cond) (0x54000000 | (cond))
#define CBNZ_W(rt) (0x35000000 | (rt))
#define TBZ_31(rt) (0x36f80000 | (rt))
#define TBNZ_63(rt) (0xb7f80000 | (rt))

static void load_literal(struct emitter *e, int rt, uint64_t value) {
    if (e->num_literals >= (int) array_size(e->literals)) {
        e->overflow = true;
        return;
    }
    e->literals[e->num_literals].value = value;
    e->literals[e->num_literals++].at = branch(e, 0x58000000 | rt);
}

// ==== flags ====

#define FLAG_OFF(field) offsetof(struct cpu_state, field)

static void store_res(struct emitter *e, int res, bool af) {
    str_w(e, res, CPU, FLAG_OFF(res));
    E(0x52800000 | (af ? ZF_RES|SF_RES|PF_RES|AF_OPS : ZF_RES|SF_RES|PF_RES) << 5 | 9);
    strb_w(e, 9, CPU, FLAG_OFF(flags_res));
    if (!af) {
        ldr_w(e, 9, CPU, FLAG_OFF(eflags));
        E(0x121b7800 | 9 << 5 | 9); // and w9, w9, ~AF_FLAG
        str_w(e, 9, CPU, FLAG_OFF(eflags));
    }
}
static void store_oc(struct emitter *e, int carry_cond) {
    cset(e, 9, VS);
    strb_w(e, 9, CPU, FLAG_OFF(of));
    cset(e, 9, carry_cond);
    strb_w(e, 9, CPU, FLAG_OFF(cf));
}
static void clear_oc(struct emitter *e) {
    strb_w(e, ZR, CPU, FLAG_OFF(of));
    strb_w(e, ZR, CPU, FLAG_OFF(cf));
}

// returns the host condition for an x86 condition, or -1 if it can't be used
static int host_cond(struct emitter *e, int cond) {
    enum { O, C, Z, CZ, S, P, SXO, SXOZ }; // sync with enum cond in gen.c
    switch (e->live) {
        case live_sub:
            switch (cond) { case O: return VS; case C: return CC; case Z: return EQ; case CZ: return LS; case S: return MI; case SXO: return LT; case SXOZ: return LE; }
            break;
        case live_add:
            switch (cond) { case O: return VS; case C: return CS; case Z: return EQ; case S: return MI; case SXO: return LT; case SXOZ: return LE; }
            break;
        case live_inc:
            switch (cond) { case O: return VS; case Z: return EQ; case S: return MI; case SXO: return LT; case SXOZ: return LE; }
            break;
        case live_logic: // overflow and carry are 0
            switch (cond) { case Z: case CZ: return EQ; case S: case SXO: return MI; case SXOZ: return LE; }
            break;
        case live_zs:
            switch (cond) { case Z: return EQ; case S: return MI; }
            break;
        case live_none: break;
    }
    return -1;
}

// ==== memory ====

static void gen_address(struct emitter *e, struct jit_op *op) {
    if (op->base < 0)
        mov_imm(e, ADDR, op->offset);
    else
        add_imm(e, ADDR, G(op->base), op->offset, 8);
    if (op->index >= 0)
        add_reg(e, ADDR, ADDR, G(op->index), op->shift);
    if (op->gs) {
        ldr_w(e, 8, CPU, FLAG_OFF(tls_ptr));
        add_reg(e, ADDR, ADDR, 8, 0);
    }
}

// Does a load or store with the address in w3. This doesn't change the host flags.
static void gen_access(struct emitter *e, struct jit_op *op, bool write, int size, bool sign, int rt) {
    if (e->num_slow >= MAX_SLOW) {
        e->overflow = true;
        return;
    }
    struct slow_path *slow = &e->slow[e->num_slow++];
    int bytes = size / 8;
    *slow = (struct slow_path) {.write = write, .bytes = bytes, .ip_off = (op->ip_index - e->start - 1) * 8};
    if (bytes > 1) {
        E(0x12002c00 | ADDR << 5 | 8); // and w8, w3, 0xfff
        E(0x51000000 | (0x1001 - bytes) << 10 | 8 << 5 | 8); // sub w8, w8, 0x1001-bytes
        slow->cross_branch = branch(e, TBZ_31(8));
    }
    E(0x530c5400 | ADDR << 5 | 9); // ubfx w9, w3, 12, 10
    E(0x4a400000 | ADDR << 16 | 22 << 10 | 9 << 5 | 9); // eor w9, w9, w3, lsr 22
    E(0x8b000000 | 9 << 16 | 4 << 10 | TLB << 5 | 9); // add x9, x2, x9, lsl 4
    ldr_w(e, 10, 9, write ? offsetof(struct tlb_entry, page_if_writable) : offsetof(struct tlb_entry, page));
    E(0x12144c00 | ADDR << 5 | 8); // and w8, w3, 0xfffff000
    E(0x4a000000 | 8 << 16 | 10 << 5 | 10); // eor w10, w10, w8
    slow->miss_branch = branch(e, CBNZ_W(10));
    ldr_x(e, 10, 9, offsetof(struct tlb_entry, data_minus_addr));

    // size, and what kind of access it is
    uint32_t sz = bytes == 4 ? 2 : bytes == 2 ? 1 : 0;
    uint32_t opc = write ? 0 : sign && bytes < 4 ? 3 : 1;
    E(0x38206800 | sz << 30 | opc << 22 | ADDR << 16 | 10 << 5 | rt); // [x10, x3]
    slow->access = 0x39000000 | sz << 30 | opc << 22 | ADDR << 5 | rt; // [x3]
    slow->back = e->p;
}

extern void handle_read_miss(void) __asm__("handle_read_miss");
extern void handle_write_miss(void) __asm__("handle_write_miss");
extern void crosspage_load(void) __asm__("crosspage_load");
extern void crosspage_store(void) __asm__("crosspage_store");
extern void fiber_ret(void) __asm__("fiber_ret");
extern void fiber_poke(void) __asm__("fiber_poke");

static void call(struct emitter *e, void (*func)(void)) {
    load_literal(e, 8, (uint64_t) func);
    blr(e, 8);
}

static void gen_slow_path(struct emitter *e, struct slow_path *slow) {
    for (int cross = 0; cross <= 1; cross++) {
        uint32_t *from = cross ? slow->cross_branch : slow->miss_branch;
        if (from == NULL)
            continue;
        patch(from, e->p);
        // the helpers preserve x12, and they need _ip to point to the original ip
        E(0xd53b4200 | 12); // mrs x12, nzcv
        if (slow->ip_off)
            E(0x91000000 | slow->ip_off << 10 | IP << 5 | IP);
        if (cross) {
            E(0x52800000 | slow->bytes << 5 | 19);
            call(e, crosspage_load);
        } else {
            call(e, slow->write ? handle_write_miss : handle_read_miss);
        }
        E(slow->access);
        if (cross && slow->write) {
            E(0x52800000 | slow->bytes << 5 | 19);
            call(e, crosspage_store);
        }
        if (slow->ip_off)
            E(0xd1000000 | slow->ip_off << 10 | IP << 5 | IP);
        E(0xd51b4200 | 12); // msr nzcv, x12
        patch(branch(e, B), slow->back);
    }
}

// ==== instructions ====

// jump to the block pointed to by a word, see ret_chain in control.S
static void gen_chain(struct emitter *e, unsigned word) {
    ldr_x(e, IP, IP, (word - e->start - 1) * 8);
    e->exits[e->num_exits].target = (uint64_t) fiber_ret;
    e->exits[e->num_exits++].at = branch(e, TBNZ_63(IP));
    ldr_x(e, 8, CPU, FLAG_OFF(poked_ptr));
    ldrb_w(e, 8, 8, 0);
    e->exits[e->num_exits].target = (uint64_t) fiber_poke;
    e->exits[e->num_exits++].at = branch(e, CBNZ_W(8));
    E(0xd1000000 | offsetof(struct fiber_block, code) << 10 | IP << 5 | 8);
    str_x(e, 8, CPU, offsetof(struct fiber_frame, last_block));
    E(0xf8408400 | IP << 5 | 8); // ldr x8, [x28], 8
    br(e, 8);
}

// rs and rd are host registers. size is 8 or 32.
static void gen_alu(struct emitter *e, int alu, int size, int rd, int rs, bool flags) {
    bool writeback = alu != jit_cmp && alu != jit_test;
    int res = writeback ? rd : 0;
    bool is_add = alu == jit_add, is_sub = alu == jit_sub || alu == jit_cmp;
    if (!flags) {
        static const uint32_t ops[] = {[jit_add] = 0x0b000000, [jit_sub] = 0x4b000000, [jit_and] = 0x0a000000, [jit_or] = 0x2a000000, [jit_xor] = 0x4a000000};
        if (writeback)
            E(ops[alu] | rs << 16 | rd << 5 | rd);
        return;
    }
    if (is_add || is_sub) {
        str_w(e, rs, CPU, FLAG_OFF(op1));
        str_w(e, rd, CPU, FLAG_OFF(op2));
        if (size == 8) {
            // move to the top so that the flags come out right
            E(0x53081c00 | rd << 5 | 10); // lsl w10, rd, 24
            E(0x6b000000 | rs << 16 | 24 << 10 | 10 << 5 | 10); // subs w10, w10, rs, lsl 24
            E(0x13187c00 | 10 << 5 | 0); // asr w0, w10, 24
            res = 0;
        } else {
            E((is_add ? 0x2b000000 : 0x6b000000) | rs << 16 | rd << 5 | res);
        }
        store_oc(e, is_add ? CS : CC);
        store_res(e, res, true);
        e->live = is_add ? live_add : live_sub;
    } else {
        if (alu == jit_and || alu == jit_test) {
            E((size == 8 ? 0x0a000000 : 0x6a000000) | rs << 16 | rd << 5 | res);
        } else {
            E((alu == jit_or ? 0x2a000000 : 0x4a000000) | rs << 16 | rd << 5 | res);
        }
        if (size == 8)
            E(0x13001c00 | res << 5 | res); // sxtb
        if (size == 8 || alu == jit_or || alu == jit_xor)
            E(0x6a00001f | res << 16 | res << 5); // tst res, res
        clear_oc(e);
        store_res(e, res, false);
        e->live = live_logic;
    }
}

static void gen_shift(struct emitter *e, int alu, int rd, int n, bool flags) {
    if (flags) {
        if (alu == jit_shl) {
            E(0x53007c00 | (32 - n) << 16 | (32 - n) << 10 | rd << 5 | 9); // lsr w9, rd, 32-n, so the last bit out is bit 0
            E(0x12000000 | 9 << 5 | 10); // and w10, w9, 1
            strb_w(e, 10, CPU, FLAG_OFF(cf));
            E(0x53007c00 | (31 - n) << 16 | rd << 5 | 9); // lsr w9, rd, 31-n, the new top bit
            E(0x4a000000 | 10 << 16 | 9 << 5 | 9);
            E(0x12000000 | 9 << 5 | 9);
            strb_w(e, 9, CPU, FLAG_OFF(of));
        } else {
            E(0x53000000 | (n - 1) << 16 | (n - 1) << 10 | rd << 5 | 9); // ubfx w9, rd, n-1, 1
            strb_w(e, 9, CPU, FLAG_OFF(cf));
            if (alu == jit_shr) {
                E(0x531f7c00 | rd << 5 | 9); // lsr w9, rd, 31
                strb_w(e, 9, CPU, FLAG_OFF(of));
            } else {
                strb_w(e, ZR, CPU, FLAG_OFF(of));
            }
        }
    }
    if (alu == jit_shl)
        E(0x53000000 | (32 - n) << 16 | (31 - n) << 10 | rd << 5 | rd);
    else
        E((alu == jit_shr ? 0x53007c00 : 0x13007c00) | n << 16 | rd << 5 | rd);
    if (flags) {
        E(0x6a00001f | rd << 16 | rd << 5);
        store_res(e, rd, false);
        e->live = live_zs;
    }
}

// returns false if this one needs to be done by the regular gadgets
static bool gen_op_native(struct emitter *e, struct jit_op *op, unsigned long *code) {
    bool flags = op->flags_index == 0 || code[op->flags_index] == op->flags_gadget;
    int rs = op->src_reg >= 0 ? G(op->src_reg) : -1;
    int rd = op->dst_reg >= 0 ? G(op->dst_reg) : -1;
    int cond;
    switch (op->kind) {
        case jit_barrier:
            return false;
        case jit_mov:
            if (rs >= 0)
                mov_reg(e, rd, rs);
            else
                mov_imm(e, rd, op->imm);
            break;
        case jit_lea:
            if (op->base >= 0 && op->index < 0 && !op->gs) {
                add_imm(e, rd, G(op->base), op->offset, 8);
            } else {
                gen_address(e, op);
                mov_reg(e, rd, ADDR);
            }
            break;
        case jit_load:
            gen_address(e, op);
            gen_access(e, op, false, op->size, op->sign, rd);
            break;
        case jit_store:
            gen_address(e, op);
            if (rs < 0) {
                mov_imm(e, 11, op->imm);
                rs = 11;
            }
            gen_access(e, op, true, op->size, false, rs);
            break;
        case jit_alu:
            if (op->has_mem) {
                gen_address(e, op);
                gen_access(e, op, false, 32, false, 11);
                rs = 11;
            } else if (rs < 0) {
                mov_imm(e, 11, op->imm);
                rs = 11;
            }
            gen_alu(e, op->alu, op->size, rd, rs, flags);
            break;
        case jit_alu_mem_dst:
            gen_address(e, op);
            gen_access(e, op, false, op->size, false, 0);
            if (rs < 0) {
                mov_imm(e, 11, op->imm);
                rs = 11;
            }
            gen_alu(e, op->alu, op->size, 0, rs, true);
            break;
        case jit_shift:
            gen_shift(e, op->alu, rd, op->imm, flags);
            break;
        case jit_movzx8:
            E(0x53001c00 | rs << 5 | rd); // uxtb
            break;
        case jit_push:
            E(0x51001000 | G(4) << 5 | ADDR);
            gen_access(e, op, true, 32, false, rs);
            E(0x51001000 | G(4) << 5 | G(4));
            break;
        case jit_pop:
            mov_reg(e, ADDR, G(4));
            gen_access(e, op, false, 32, false, 11);
            E(0x11001000 | G(4) << 5 | G(4));
            mov_reg(e, rd, 11);
            break;
        case jit_incdec:
            mov_imm(e, 9, 1);
            str_w(e, 9, CPU, FLAG_OFF(op1));
            str_w(e, rd, CPU, FLAG_OFF(op2));
            E((op->negate ? 0x71000400 : 0x31000400) | rd << 5 | rd);
            cset(e, 9, VS);
            strb_w(e, 9, CPU, FLAG_OFF(of));
            store_res(e, rd, true);
            e->live = live_inc;
            break;
        case jit_cmov:
            cond = host_cond(e, op->cond);
            if (cond < 0)
                return false;
            E(0x1a800000 | rd << 16 | (op->negate ? cond ^ 1 : cond) << 12 | rs << 5 | rd); // csel rd, rs, rd, cond
            break;
        case jit_jcc:
            cond = host_cond(e, op->cond);
            if (cond < 0)
                return false;
            uint32_t *taken = branch(e, B_COND(cond));
            gen_chain(e, op->start + 2);
            patch(taken, e->p);
            gen_chain(e, op->start + 1);
            break;
        case jit_jmp:
            gen_chain(e, op->start + 1);
            break;
    }
    return true;
}

static void finish_run(struct emitter *e, struct fiber_block *block, unsigned end, bool jumped, int count) {
    if (!jumped) {
        // go to the next gadget
        ldr_x(e, 8, IP, (end - e->start - 1) * 8);
        E(0x91000000 | ((end - e->start) * 8) << 10 | IP << 5 | IP);
        br(e, 8);
    }
    for (int i = 0; i < e->num_slow; i++)
        gen_slow_path(e, &e->slow[i]);
    for (int i = 0; i < e->num_exits; i++) {
        patch(e->exits[i].at, e->p);
        load_literal(e, 8, e->exits[i].target);
        br(e, 8);
    }
    if ((e->p - e->code) % 2 != 0)
        E(0xd503201f); // nop, to align the literals
    for (int i = 0; i < e->num_literals && !e->overflow; i++) {
        patch(e->literals[i].at, e->p);
        E((uint32_t) e->literals[i].value);
        E(e->literals[i].value >> 32);
    }
    // nothing to gain from replacing one gadget with another one
    if (e->overflow || (count < 2 && !jumped))
        return;

    size_t size = (e->p - e->code) * sizeof(uint32_t);
    lock(&jit_lock);
    size_t at = (jit_used + 15) & ~15;
    if (at + size > jit_size) {
        unlock(&jit_lock);
        return;
    }
    jit_used = jit_stats.used = at + size;
    jit_stats.runs++;
    jit_stats.ops += count;
    jit_stats.words_jitted += end - e->start;
    unlock(&jit_lock);
    memcpy(jit_rw + at, e->code, size);
    sys_icache_invalidate(jit_rx + at, size);
    block->code[e->start] = (unsigned long) (jit_rx + at);
}

static void reset(struct emitter *e, unsigned start) {
    e->p = e->code;
    e->overflow = false;
    e->num_slow = e->num_literals = e->num_exits = 0;
    e->start = start;
    e->live = live_none;
}

void jit_compile(struct gen_state *state) {
    if (!jit_enabled() || state->jit_count == 0)
        return;
    static __thread struct emitter *e;
    if (e == NULL)
        e = malloc(sizeof(*e));
    if (e == NULL)
        return;
    struct fiber_block *block = state->block;
    jit_stats.blocks++;
    jit_stats.words += state->size;

    unsigned end = 0; // of the current run
    int count = 0;
    for (unsigned i = 0; i < state->jit_count; i++) {
        struct jit_op *op = &state->jit_ops[i];
        if (count > 0 && (op->start != end || op->kind == jit_barrier || op->end - e->start > MAX_RUN_WORDS)) {
            finish_run(e, block, end, false, count);
            count = 0;
        }
        if (op->kind == jit_barrier)
            continue;
        if (count == 0)
            reset(e, op->start);
        uint32_t *before = e->p;
        if (!gen_op_native(e, op, block->code)) {
            e->p = before;
            if (count > 0)
                finish_run(e, block, end, false, count);
            count = 0;
            continue;
        }
        count++;
        end = op->end;
        if (op->kind == jit_jcc || op->kind == jit_jmp) {
            finish_run(e, block, end, true, count);
            count = 0;
        }
    }
    if (count > 0)
        finish_run(e, block, end, false, count);
}

#else
void jit_init(void *UNUSED(rx), void *UNUSED(rw), size_t UNUSED(size)) {}
bool jit_init_self(size_t UNUSED(size)) { return false; }
bool jit_init_debugger(size_t UNUSED(size)) { return false; }
bool jit_enabled(void) { return false; }
struct jit_op *jit_new_op(struct gen_state *UNUSED(state), int UNUSED(kind), unsigned UNUSED(start)) { static struct jit_op dummy; return &dummy; }
void jit_free_ops(struct gen_state *UNUSED(state)) {}
void jit_compile(struct gen_state *UNUSED(state)) {}
#endif
