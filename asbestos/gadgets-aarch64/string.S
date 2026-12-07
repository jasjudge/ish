#include "gadgets.h"
#include "math.h"

#define REP_LIST once,rep,repnz

.gadget cld
    ldr w8, [_cpu, CPU_eflags]
    bic w8, w8, DF_FLAG
    str w8, [_cpu, CPU_eflags]
    gret

.gadget std
    ldr w8, [_cpu, CPU_eflags]
    orr w8, w8, DF_FLAG
    str w8, [_cpu, CPU_eflags]
    gret

# Copies or fills as much as possible in one go, instead of looking up the address
# of every element. The elements that are left have to be done the normal way.
# Expects the count to not be zero, and df_offset to be in w12. Jumps to \done if
# there's nothing left.
.macro do_strop_bulk op, size, shift, done
    tbnz w12, 31, 7f // going backwards is too complicated
5:
    // bytes to copy = x13, limited to what's left of each page
    ubfiz x13, xcx, \shift, 32
    mov w9, 0x1000
    and w8, edi, 0xfff
    sub w8, w9, w8
    cmp x13, x8
    csel x13, x13, x8, lo
    .ifc \op,movs
        and w8, esi, 0xfff
        sub w8, w9, w8
        cmp x13, x8
        csel x13, x13, x8, lo
        // if the destination overlaps with the rest of the source, the copied
        // data needs to get copied again
        sub w8, edi, esi
        cmp w8, w13
        b.lo 7f
    .endif
    ands x13, x13, ~63
    b.eq 7f

    .ifc \op,movs
        mov _addr, esi
        read_prep 8, \op\size\()_bulk
        mov x11, _xaddr
        mov _addr, edi
        write_prep 8, \op\size\()_bulk2
        mov w9, w13
    6:
        ldp q0, q1, [x11], 32
        ldp q2, q3, [x11], 32
        stp q0, q1, [_xaddr], 32
        stp q2, q3, [_xaddr], 32
        subs w9, w9, 64
        b.ne 6b
        add esi, esi, w13
    .else
        mov _addr, edi
        write_prep 8, \op\size\()_bulk2
        .if \size == 8
            dup v0.16b, eax
        .elseif \size == 16
            dup v0.8h, eax
        .else
            dup v0.4s, eax
        .endif
        mov w9, w13
    6:
        stp q0, q0, [_xaddr], 32
        stp q0, q0, [_xaddr], 32
        subs w9, w9, 64
        b.ne 6b
    .endif
    // there's no write_done because this never crosses a page, but write_bullshit needs this
back_write_done_\op\size\()_bulk2 :
    add edi, edi, w13
    sub ecx, ecx, w13, lsr \shift
    cbz ecx, \done
    b 5b
7:
.endm

# FIXME non 32 bit
.macro do_strop op, size, rep, s=
    # repnz is only a thing for cmps and scas
    .ifc \rep,repnz
        .ifnc \op,cmps N .ifnc \op,scas
            .exitm
        .endif N .endif
    .endif

    .gadget \op\size\()_\rep
        .ifnc \rep,once
            cbz ecx, 2f
        .endif
        # df_offset = w12
        mov w12, (\size/8)
        ldr w8, [_cpu, CPU_eflags]
        tst w8, DF_FLAG
        cneg w12, w12, ne
        .ifc \rep,rep
            .ifin(\op, movs,stos)
                .if \size == 8
                    do_strop_bulk \op, \size, 0, 2f
                .elseif \size == 16
                    do_strop_bulk \op, \size, 1, 2f
                .else
                    do_strop_bulk \op, \size, 2, 2f
                .endif
            .endifin
        .endif
    1:

        .ifc \op,lods
            mov _addr, esi
            read_prep \size, \op\size\()_\rep
            ldrs eax, [_xaddr], \s

        .else N .ifc \op,stos
            mov _addr, edi
            write_prep \size, \op\size\()_\rep
            str\s eax, [_xaddr]
            write_done \size, \op\size\()_\rep

        .else N .ifc \op,movs
            mov _addr, esi
            read_prep \size, \op\size\()_\rep
            ldr\s _tmp, [_xaddr]
            mov _addr, edi
            write_prep \size, \op\size\()_\rep\()2
            str\s _tmp, [_xaddr]
            write_done \size, \op\size\()_\rep\()2

        .else N .ifc \op, scas
            mov _addr, edi
            read_prep \size, \op\size\()_\rep
            ldr\s w8, [_xaddr]
            mov _tmp, eax
            setf_a src=w8, dst=_tmp
            do_add sub, _tmp, w8, \s
            setf_zsp \s

        .else N .ifc \op, cmps
            mov _addr, esi
            read_prep \size, \op\size\()_\rep
            ldr\s _tmp, [_xaddr]
            mov _addr, edi
            read_prep \size, \op\size\()_\rep\()2
            ldr\s w8, [_xaddr]
            setf_a src=w8, dst=_tmp
            do_add sub, _tmp, w8, \s
            setf_zsp \s
        .endif N .endif N .endif N .endif N .endif

        .ifin(\op, lods,movs,cmps)
            add esi, esi, w12
        .endifin
        .ifin(\op, movs,stos,cmps,scas)
            add edi, edi, w12
        .endifin

        .ifnc \rep,once
            sub ecx, ecx, 1
            .ifin(\op, scas,cmps)
                .ifc \rep,rep
                    cbnz _tmp, 2f
                .else N .ifc \rep,repnz
                    cbz _tmp, 2f
                .endif N .endif
            .endifin
            .ifc \rep,rep
                // after getting to a new page, there might be enough to do in one go again
                .ifin(\op, movs,stos)
                    cbz ecx, 2f
                    tbnz w12, 31, 1b
                    ands wzr, edi, 0xfff
                    b.eq 5b
                    .ifc \op,movs
                        ands wzr, esi, 0xfff
                        b.eq 5b
                    .endif
                .endifin
            .endif
            cbnz ecx, 1b
    2:
        .endif
        gret 1
        .ifin(\op, lods,movs,scas,cmps)
            read_bullshit \size, \op\size\()_\rep
        .endifin
        .ifc \op,stos
            write_bullshit \size, \op\size\()_\rep
        .endif
        .ifc \op,movs
            write_bullshit \size, \op\size\()_\rep\()2
        .endif
        .ifc \op,cmps
            read_bullshit \size, \op\size\()_\rep\()2
        .endif
        .ifc \rep,rep
            .ifc \op,movs
                read_bullshit 8, \op\size\()_bulk
            .endif
            .ifin(\op, movs,stos)
                write_bullshit 8, \op\size\()_bulk2
            .endifin
        .endif
.endm

.irp op, lods,stos,movs,scas,cmps
    .irp size, 8,16,32
        .irp rep, REP_LIST
            .if \size == 8
                do_strop \op, \size, \rep, b
            .elseif \size == 16
                do_strop \op, \size, \rep, h
            .elseif \size == 32
                do_strop \op, \size, \rep
            .endif
        .endr
    .endr
    .gadget_list_size \op, REP_LIST
.endr
# temporary
