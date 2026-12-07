#include "gadgets.h"
#include "math.h"

# Gadgets that do the work of a few of the other gadgets in one go. Jumping to
# the next gadget takes longer than what most gadgets actually do, so it's worth
# doing this for the most common 32-bit instructions. See gen_fused_* in gen.c,
# which falls back to the regular gadgets for everything else.
#
# When a memory access misses the TLB, _ip must point to the original ip, in
# case it turns into a segfault. This means all other arguments have to be read
# first.

# arrays indexed by register, sync with enum reg32

.macro fused_array name, list:vararg
    _gadget_array_start \name
    .irp reg, \list
        .quad NAME(gadget_\name\()_\reg)
    .endr
    .popsection
.endm
# [first register * 8 + second register]
.macro fused_array2_row name, reg1, list:vararg
    .irp reg2, \list
        .quad NAME(gadget_\name\()_\reg1\()_\reg2)
    .endr
.endm
.macro fused_array2 name, list:vararg
    _gadget_array_start \name
    .irp reg1, \list
        fused_array2_row \name, \reg1, REG_LIST
    .endr
    .popsection
.endm

# mov reg, reg

.macro x src_name, src, dst_name, dst
    .gadget mov_rr_\src_name\()_\dst_name
        mov \dst, \src
        gret
.endm
.macro xx name, reg
    .each_reg x \name, \reg,
.endm
.each_reg xx
.purgem x
.purgem xx
fused_array2 mov_rr, REG_LIST

# mov imm, reg

.macro x name, reg
    .gadget mov_ri_\name
        ldr \reg, [_ip]
        gret 1
.endm
.each_reg x
.purgem x
fused_array mov_ri, REG_LIST

# lea offset(base), reg

.macro x base_name, base, dst_name, dst
    .gadget lea_br_\base_name\()_\dst_name
        ldr w8, [_ip]
        add \dst, w8, \base
        gret 1
.endm
.macro xx name, reg
    .each_reg x \name, \reg,
.endm
.each_reg xx
.purgem x
.purgem xx
fused_array2 lea_br, REG_LIST

# mov mem, reg and movzx mem8, reg
# _mr has the address in _addr already, _br calculates it from a base register
# and an offset

.macro do_load name, size, s, dst_name, dst
    .gadget \name\()_mr_\dst_name
        read_prep \size, \name\()_mr_\dst_name
        ldr\s \dst, [_xaddr]
        gret 1
        read_bullshit \size, \name\()_mr_\dst_name
.endm
.macro do_load_base name, size, s, base_name, base, dst_name, dst
    .gadget \name\()_br_\base_name\()_\dst_name
        ldr _addr, [_ip], 8
        add _addr, _addr, \base
        read_prep \size, \name\()_br_\base_name\()_\dst_name
        ldr\s \dst, [_xaddr]
        gret 1
        read_bullshit \size, \name\()_br_\base_name\()_\dst_name
.endm
.macro x name, reg
    do_load loadm, 32, , \name, \reg
    do_load loadm8, 8, b, \name, \reg
    .each_reg do_load_base loadm, 32, , \name, \reg,
    .each_reg do_load_base loadm8, 8, b, \name, \reg,
.endm
.each_reg x
.purgem x
fused_array loadm_mr, REG_LIST
fused_array loadm8_mr, REG_LIST
fused_array2 loadm_br, REG_LIST
fused_array2 loadm8_br, REG_LIST

# mov reg, mem

.macro x src_name, src
    .gadget storem_rm_\src_name
        write_prep 32, storem_rm_\src_name
        str \src, [_xaddr]
        write_done 32, storem_rm_\src_name
        gret 1
        write_bullshit 32, storem_rm_\src_name
.endm
.each_reg x
.purgem x
.macro x base_name, base, src_name, src
    .gadget storem_rb_\base_name\()_\src_name
        ldr _addr, [_ip], 8
        add _addr, _addr, \base
        write_prep 32, storem_rb_\base_name\()_\src_name
        str \src, [_xaddr]
        write_done 32, storem_rb_\base_name\()_\src_name
        gret 1
        write_bullshit 32, storem_rb_\base_name\()_\src_name
.endm
.macro xx name, reg
    .each_reg x \name, \reg,
.endm
.each_reg xx
.purgem x
.purgem xx
fused_array storem_rm, REG_LIST
fused_array2 storem_rb, REG_LIST

# push reg and pop reg

.macro x name, reg
    .gadget push_r_\name
        sub _addr, esp, 4
        write_prep 32, push_r_\name
        str \reg, [_xaddr]
        write_done 32, push_r_\name
        sub esp, esp, 4
        gret 1
        write_bullshit 32, push_r_\name
    .gadget pop_r_\name
        mov _addr, esp
        read_prep 32, pop_r_\name
        ldr w8, [_xaddr]
        add esp, esp, 4
        mov \reg, w8
        gret 1
        read_bullshit 32, pop_r_\name
.endm
.each_reg x
.purgem x
fused_array push_r, REG_LIST
fused_array pop_r, REG_LIST

# arithmetic on a register, with a register or an immediate

.macro do_alu_rr op, armop, writeback, src_name, src, dst_name, dst
    .gadget alu_\op\()_rr_\src_name\()_\dst_name
        mov _tmp, \dst
        _do_op \armop, \src, 32,
        .if \writeback
            mov \dst, _tmp
        .endif
        gret
.endm
.macro do_alu_ri op, armop, writeback, dst_name, dst
    .gadget alu_\op\()_ri_\dst_name
        mov _tmp, \dst
        ldr w8, [_ip]
        _do_op \armop, w8, 32,
        .if \writeback
            mov \dst, _tmp
        .endif
        gret 1
.endm
.macro do_alu_row op, armop, writeback, src_name, src
    .each_reg do_alu_rr \op, \armop, \writeback, \src_name, \src,
.endm
.macro do_alu op, armop, writeback
    .each_reg do_alu_row \op, \armop, \writeback,
    .each_reg do_alu_ri \op, \armop, \writeback,
    fused_array2 alu_\op\()_rr, REG_LIST
    fused_array alu_\op\()_ri, REG_LIST
.endm
do_alu add, add, 1
do_alu sub, sub, 1
do_alu and, and, 1
do_alu or, orr, 1
do_alu xor, eor, 1
do_alu cmp, sub, 0
do_alu test, and, 0
