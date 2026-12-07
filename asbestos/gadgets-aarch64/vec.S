#include "gadgets.h"

# Faster versions of the vec_helper gadgets, for when none of the operands are
# general purpose registers. See gen_vec in gen.c.

# First, gadgets that still call a helper function, but don't save and load all
# of the registers. The helper won't look at the general purpose registers, and
# they're in callee-saved registers so they won't get clobbered. Nothing else
# needs to be preserved from one x86 instruction to the next. The arguments are
# the same as the regular vec_helper gadgets.

.macro save_c_vec
    stp x1, x2, [sp, -0x20]!
    str x3, [sp, 0x10]
.endm
.macro restore_c_vec
    ldr x3, [sp, 0x10]
    ldp x1, x2, [sp], 0x20
.endm

.macro do_vec_fast rm, size=
    .gadget vec_fast_\rm\size
        .ifin(\rm, read,write)
            \rm\()_prep (\size), vec_fast_\rm\size
        .endifin
        save_c_vec
        mov x0, _cpu
        .ifc \rm,reg
            ldrh w1, [_ip, 8]
            add x1, x0, x1
            ldrh w2, [_ip, 10]
            add x2, x0, x2
            ldr w3, [_ip, 12]
            ldr x8, [_ip]
        .endif
        .ifc \rm,imm
            ldrh w1, [_ip, 8]
            ldrh w2, [_ip, 10]
            add x2, x0, x2
            ldr x8, [_ip]
        .endif
        .ifc \rm,read
            ldrh w2, [_ip, 16]
            add x2, x0, x2
            mov x1, _xaddr
            ldr w3, [_ip, 20]
            ldr x8, [_ip, 8]
        .endif
        .ifc \rm,write
            ldrh w1, [_ip, 16]
            add x1, x0, x1
            mov x2, _xaddr
            ldr w3, [_ip, 20]
            ldr x8, [_ip, 8]
        .endif
        blr x8
        restore_c_vec
        .ifc \rm,write
            write_done (\size), vec_fast_\rm\size
        .endif
        .ifin(\rm, reg,imm)
            gret 2
        .endifin
        .ifin(\rm, read,write)
            gret 3
        .endifin
        .ifin(\rm, read,write)
            \rm\()_bullshit (\size), vec_fast_\rm\size
        .endifin
.endm
do_vec_fast reg
do_vec_fast imm
.irp size, SIZE_LIST,64,128
    do_vec_fast read, \size
    do_vec_fast write, \size
.endr

# Then, gadgets that don't need a helper. These do the same thing as the helper
# with the same name. The source is loaded into v0, the destination is loaded
# into v1, and the result is whatever's in v1 afterwards.
# reg arguments: source offset, destination offset
# read arguments: original ip, destination offset

.macro vec_op name, size, src, dst, insn:vararg
    .gadget vec_native_reg_\name
        ldrh w8, [_ip]
        ldrh w9, [_ip, 2]
        ldr \src\()0, [_cpu, x8]
        ldr \dst\()1, [_cpu, x9]
        \insn
        str \dst\()1, [_cpu, x9]
        gret 1
    .gadget vec_native_read_\name
        read_prep \size, vec_native_read_\name
        ldrh w9, [_ip, 8]
        ldr \src\()0, [_xaddr]
        ldr \dst\()1, [_cpu, x9]
        \insn
        str \dst\()1, [_cpu, x9]
        gret 2
        read_bullshit \size, vec_native_read_\name
.endm
# moves don't need to load the destination
.macro vec_mov name, size, src, dst
    .gadget vec_native_reg_\name
        ldrh w8, [_ip]
        ldrh w9, [_ip, 2]
        ldr \src\()0, [_cpu, x8]
        str \dst\()0, [_cpu, x9]
        gret 1
    .gadget vec_native_read_\name
        read_prep \size, vec_native_read_\name
        ldrh w9, [_ip, 8]
        ldr \src\()0, [_xaddr]
        str \dst\()0, [_cpu, x9]
        gret 2
        read_bullshit \size, vec_native_read_\name
    .gadget vec_native_write_\name
        write_prep \size, vec_native_write_\name
        ldrh w8, [_ip, 8]
        ldr \src\()0, [_cpu, x8]
        str \dst\()0, [_xaddr]
        write_done \size, vec_native_write_\name
        gret 2
        write_bullshit \size, vec_native_write_\name
.endm

vec_mov merge32, 32, s, s
vec_mov merge64, 64, d, d
vec_mov merge128, 128, q, q
# loading a smaller register zeroes the rest of it
vec_mov zero128_copy32, 32, s, q
vec_mov zero128_copy64, 64, d, q
vec_mov zero128_copy128, 128, q, q

vec_op single_fadd32, 32, s, s, fadd s1, s1, s0
vec_op single_fadd64, 64, d, d, fadd d1, d1, d0
vec_op single_fsub32, 32, s, s, fsub s1, s1, s0
vec_op single_fsub64, 64, d, d, fsub d1, d1, d0
vec_op single_fmul32, 32, s, s, fmul s1, s1, s0
vec_op single_fmul64, 64, d, d, fmul d1, d1, d0
vec_op single_fdiv32, 32, s, s, fdiv s1, s1, s0
vec_op single_fdiv64, 64, d, d, fdiv d1, d1, d0
vec_op single_fsqrt32, 32, s, s, fsqrt s1, s0
vec_op single_fsqrt64, 64, d, d, fsqrt d1, d0
vec_op cvtss2sd32, 32, s, d, fcvt d1, s0
vec_op cvtsd2ss64, 64, d, s, fcvt s1, d0

vec_op add_ps128, 128, q, q, fadd v1.4s, v1.4s, v0.4s
vec_op add_pd128, 128, q, q, fadd v1.2d, v1.2d, v0.2d
vec_op sub_ps128, 128, q, q, fsub v1.4s, v1.4s, v0.4s
vec_op sub_pd128, 128, q, q, fsub v1.2d, v1.2d, v0.2d
vec_op mul_ps128, 128, q, q, fmul v1.4s, v1.4s, v0.4s
vec_op mul_pd128, 128, q, q, fmul v1.2d, v1.2d, v0.2d

vec_op add_b128, 128, q, q, add v1.16b, v1.16b, v0.16b
vec_op add_w128, 128, q, q, add v1.8h, v1.8h, v0.8h
vec_op add_d128, 128, q, q, add v1.4s, v1.4s, v0.4s
vec_op add_q128, 128, q, q, add v1.2d, v1.2d, v0.2d
vec_op sub_b128, 128, q, q, sub v1.16b, v1.16b, v0.16b
vec_op sub_w128, 128, q, q, sub v1.8h, v1.8h, v0.8h
vec_op sub_d128, 128, q, q, sub v1.4s, v1.4s, v0.4s
vec_op sub_q128, 128, q, q, sub v1.2d, v1.2d, v0.2d
vec_op and_dq128, 128, q, q, and v1.16b, v1.16b, v0.16b
vec_op or_dq128, 128, q, q, orr v1.16b, v1.16b, v0.16b
vec_op xor_dq128, 128, q, q, eor v1.16b, v1.16b, v0.16b
vec_op andn128, 128, q, q, bic v1.16b, v0.16b, v1.16b
