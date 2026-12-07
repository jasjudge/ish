.macro do_add op, dst, src, s
    # setting flags: a horror story
    .ifb \s
        # for 32-bit operands, we can just do the operation and the chip
        # will set v and c right, which we copy
        \op\()s \dst, \dst, \src
        cset w10, vs
        strb w10, [_cpu, CPU_of]
        .ifin(\op, add,adc)
            cset w10, cs
        .endifin
        .ifin(\op, sub,sbc)
            cset w10, cc
        .endifin
        strb w10, [_cpu, CPU_cf]
    .else
        # for 16 or 8 bit operands...
        # first figure out unsigned overflow
        uxt\s w10, \dst
        .ifin(\op, add,sub)
            \op w10, w10, \src, uxt\s
        .endifin
        .ifin(\op, adc,sbc)
            uxt\s w9, \src
            \op w10, w10, w9
        .endifin
        .ifc \s,b
            lsr w10, w10, 8
        .else
            lsr w10, w10, 16
        .endif
        strb w10, [_cpu, CPU_cf]
        # now signed overflow
        sxt\s w10, \dst
        .ifin(\op, add,sub)
            \op \dst, w10, \src, sxt\s
        .endifin
        .ifin(\op, adc,sbc)
            # help me
            sxt\s w9, \src
            \op \dst, w10, w9
        .endifin
        cmp \dst, \dst, sxt\s
        cset w10, ne
        strb w10, [_cpu, CPU_of]
    .endif
.endm

# this would have been just a few nice compact nested loops, but gas said "nuh uh"

.macro _do_op op, arg, size, s
    .ifc \op,load
        movs _tmp, \arg, \s
        uxts _tmp, _tmp, \s
        .exitm
    .else N .ifc \op,store
        movs \arg, _tmp, \s
        .exitm
    .endif N .endif

    .ifin(\op, add,sub,adc,sbc)
        setf_a \arg, _tmp
    .endifin
    .ifin(\op, and,orr,eor)
        clearf_a
        clearf_oc
    .endifin
    .ifin(\op, adc,sbc)
        ldrb w10, [_cpu, CPU_cf]
        .ifc \op,adc
            cmp w10, 1
        .else
            mvn w10, w10
            cmn w10, 1
        .endif
    .endifin

    .ifin(\op, and,orr,eor)
        \op _tmp, _tmp, \arg
    .endifin

    .ifin(\op, add,sub,adc,sbc)
        do_add \op, _tmp, \arg, \s
    .endifin

    .ifc \op,imul
        .ifnb \s
            sxt\s w10, \arg
            mul _tmp, _tmp, w10
            cmp _tmp, _tmp, sxt\s
        .else
            smull _xtmp, _tmp, \arg
            cmp _xtmp, _tmp, sxtw
        .endif
        cset w10, ne
        strb w10, [_cpu, CPU_cf]
        strb w10, [_cpu, CPU_of]
    .endif

    .ifin(\op, bsf,bsr)
        .ifnb \s
            uxt\s w10, \arg
        .else
            mov w10, \arg
        .endif
        .ifc \op,bsf
            .if \size != 32
                orr w10, w10, 1<<\size
            .endif
            rbit w10, w10
            clz w10, w10
            cmp w10, \size
        .else
            clz w10, w10
            .if \size != 32
                sub w10, w10, 32-\size
            .endif
            cmp w10, \size
            mov w9, \size-1
            sub w10, w9, w10
        .endif
        csel _tmp, w10, _tmp, ne
        cset w10, eq
        ldrb w9, [_cpu, CPU_eflags]
        bic w9, w9, ZF_FLAG
        orr w9, w9, w10, lsl 6
        strb w9, [_cpu, CPU_eflags]
        ldrb w9, [_cpu, CPU_flags_res]
        bic w9, w9, ZF_RES
        strb w9, [_cpu, CPU_flags_res]
    .endifin

    .ifc \op,xchg
        mov w9, _tmp
        mov _tmp, \arg
        movs \arg, w9, \s
    .endif

    .ifin(\op, add,sub,adc,sbc,and,orr,eor)
        setf_zsp \s
    .endifin
.endm

# vim: ft=gas
