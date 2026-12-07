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
# 8 and 16 are zero extended, s8 and s16 are sign extended
.macro do_load_all name, size, s
    .each_reg do_load \name, \size, \s,
    .macro x base_name, base
        .each_reg do_load_base \name, \size, \s, \base_name, \base,
    .endm
    .each_reg x
    .purgem x
    fused_array \name\()_mr, REG_LIST
    fused_array2 \name\()_br, REG_LIST
.endm
do_load_all loadm, 32,
do_load_all loadm8, 8, b
do_load_all loadm16, 16, h
do_load_all loadms8, 8, sb
do_load_all loadms16, 16, sh

# calculate an address from a base register, an index register, and an offset
# [base * 32 + index * 4 + shift]

.macro do_addr_si shift, base_name, base, index_name, index
    .gadget addr_si_\base_name\()_\index_name\()_\shift
        ldr _addr, [_ip]
        add _addr, _addr, \base
        add _addr, _addr, \index, lsl \shift
        gret 1
.endm
.macro do_addr_si_row shift, base_name, base
    .each_reg do_addr_si \shift, \base_name, \base,
.endm
.irp shift, 0,1,2,3
    .each_reg do_addr_si_row \shift,
.endr
.macro addr_si_array_entry base, index
    .quad NAME(gadget_addr_si_\base\()_\index\()_0)
    .quad NAME(gadget_addr_si_\base\()_\index\()_1)
    .quad NAME(gadget_addr_si_\base\()_\index\()_2)
    .quad NAME(gadget_addr_si_\base\()_\index\()_3)
.endm
.macro addr_si_array_row base, list:vararg
    .irp index, \list
        addr_si_array_entry \base, \index
    .endr
.endm
_gadget_array_start addr_si
.irp base, REG_LIST
    addr_si_array_row \base, REG_LIST
.endr
.popsection

# the end of a lea that's more complicated than a base and an offset
.macro x name, reg
    .gadget lea_mr_\name
        mov \reg, _addr
        gret
.endm
.each_reg x
.purgem x
fused_array lea_mr, REG_LIST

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

# mov reg8, mem and mov reg16, mem, with the address in _addr already
.macro do_store_small name, size, s, src_name, src
    .gadget \name\()_rm_\src_name
        write_prep \size, \name\()_rm_\src_name
        str\s \src, [_xaddr]
        write_done \size, \name\()_rm_\src_name
        gret 1
        write_bullshit \size, \name\()_rm_\src_name
.endm
.each_reg do_store_small storem8, 8, b,
.each_reg do_store_small storem16, 16, h,
fused_array storem8_rm, REG_LIST
fused_array storem16_rm, REG_LIST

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

# Arithmetic on a register, with a register, an immediate, or memory (with the
# address in _addr already). The _nf ones are the same but don't set the flags,
# for when nothing is going to look at them. They need to have the same
# arguments, because they get patched in later.

.gadget nop
    gret
.gadget nop_1
    gret 1

.macro do_alu_rr op, armop, nf, writeback, src_name, src, dst_name, dst
    .gadget alu_\op\nf\()_rr_\src_name\()_\dst_name
        .ifb \nf
            mov _tmp, \dst
            _do_op \armop, \src, 32,
            .if \writeback
                mov \dst, _tmp
            .endif
        .else
            \armop \dst, \dst, \src
        .endif
        gret
.endm
.macro do_alu_ri op, armop, nf, writeback, dst_name, dst
    .gadget alu_\op\nf\()_ri_\dst_name
        ldr w8, [_ip]
        .ifb \nf
            mov _tmp, \dst
            _do_op \armop, w8, 32,
            .if \writeback
                mov \dst, _tmp
            .endif
        .else
            \armop \dst, \dst, w8
        .endif
        gret 1
.endm
.macro do_alu_mr op, armop, nf, writeback, dst_name, dst
    .gadget alu_\op\nf\()_mr_\dst_name
        read_prep 32, alu_\op\nf\()_mr_\dst_name
        ldr w8, [_xaddr]
        .ifb \nf
            mov _tmp, \dst
            _do_op \armop, w8, 32,
            .if \writeback
                mov \dst, _tmp
            .endif
        .else
            \armop \dst, \dst, w8
        .endif
        gret 1
        read_bullshit 32, alu_\op\nf\()_mr_\dst_name
.endm
.macro do_alu_row op, armop, nf, writeback, src_name, src
    .each_reg do_alu_rr \op, \armop, \nf, \writeback, \src_name, \src,
.endm
.macro do_alu op, armop, writeback, nf
    .each_reg do_alu_row \op, \armop, \nf, \writeback,
    .each_reg do_alu_ri \op, \armop, \nf, \writeback,
    .each_reg do_alu_mr \op, \armop, \nf, \writeback,
    fused_array2 alu_\op\nf\()_rr, REG_LIST
    fused_array alu_\op\nf\()_ri, REG_LIST
    fused_array alu_\op\nf\()_mr, REG_LIST
.endm
do_alu add, add, 1,
do_alu sub, sub, 1,
do_alu and, and, 1,
do_alu or, orr, 1,
do_alu xor, eor, 1,
do_alu cmp, sub, 0,
do_alu test, and, 0,
do_alu add, add, 1, _nf
do_alu sub, sub, 1, _nf
do_alu and, and, 1, _nf
do_alu or, orr, 1, _nf
do_alu xor, eor, 1, _nf

# Shifts by an immediate, which must be between 1 and 31. See do_shift in bits.S
# for how the flags work.

.macro do_shift_ri op, armop, dst_name, dst
    .gadget alu_\op\()_ri_\dst_name
        ldr w8, [_ip]
        .ifc \op,shr
            lsr w10, \dst, 31
        .endif
        sub w8, w8, 1
        \armop w0, \dst, w8
        .ifc \op,shl
            ubfx w9, w0, 31, 1
            ubfx w10, w0, 30, 1
            eor w10, w10, w9
        .else
            and w9, w0, 1
        .endif
        .ifc \op,sar
            mov w10, 0
        .endif
        strb w9, [_cpu, CPU_cf]
        strb w10, [_cpu, CPU_of]
        \armop _tmp, w0, 1
        mov \dst, _tmp
        setf_zsp
        clearf_a
        gret 1
    .gadget alu_\op\()_nf_ri_\dst_name
        ldr w8, [_ip]
        \armop \dst, \dst, w8
        gret 1
.endm
.irp op, shl,shr,sar
    .ifc \op,shl
        .each_reg do_shift_ri shl, lsl,
    .else N .ifc \op,shr
        .each_reg do_shift_ri shr, lsr,
    .else
        .each_reg do_shift_ri sar, asr,
    .endif N .endif
    fused_array alu_\op\()_ri, REG_LIST
    fused_array alu_\op\()_nf_ri, REG_LIST
.endr

# Comparing memory with an immediate or a register, with the address in _addr
# already. mi arguments: original ip, immediate. rm arguments: original ip

.macro do_cmp_mem op, armop, size, s, ext
    .gadget alu_\op\size\()_mi
        read_prep \size, alu_\op\size\()_mi
        ldr\s _tmp, [_xaddr]
        ldr w8, [_ip, 8]
        _do_op \armop, w8, \size, \s
        gret 2
        read_bullshit \size, alu_\op\size\()_mi
.endm
do_cmp_mem cmp, sub, 32,
do_cmp_mem cmp, sub, 8, b
do_cmp_mem test, and, 8, b

.macro x name, reg
    .gadget alu_cmp32_rm_\name
        read_prep 32, alu_cmp32_rm_\name
        ldr _tmp, [_xaddr]
        _do_op sub, \reg, 32,
        gret 1
        read_bullshit 32, alu_cmp32_rm_\name
.endm
.each_reg x
.purgem x
fused_array alu_cmp32_rm, REG_LIST

# cmp and test on the low byte of a register

.macro x name, reg
    .gadget alu_test8_self_\name
        mov _tmp, \reg
        _do_op and, \reg, 8, b
        gret
    .gadget alu_cmp8_ri_\name
        mov _tmp, \reg
        ldr w8, [_ip]
        _do_op sub, w8, 8, b
        gret 1
.endm
.each_reg x
.purgem x
fused_array alu_test8_self, REG_LIST
fused_array alu_cmp8_ri, REG_LIST

# mov imm, mem. arguments: original ip, immediate

.gadget storem_im
    write_prep 32, storem_im
    ldr w8, [_ip, 8]
    str w8, [_xaddr]
    write_done 32, storem_im
    gret 2
    write_bullshit 32, storem_im

# movzx reg8, reg, for the low byte only

.macro x src_name, src, dst_name, dst
    .gadget movzx8_rr_\src_name\()_\dst_name
        uxtb \dst, \src
        gret
.endm
.macro xx name, reg
    .each_reg x \name, \reg,
.endm
.each_reg xx
.purgem x
.purgem xx
fused_array2 movzx8_rr, REG_LIST
