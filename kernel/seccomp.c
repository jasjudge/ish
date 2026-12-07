#include <string.h>
#include "kernel/calls.h"
#include "kernel/seccomp.h"
#include "kernel/signal.h"
#include "kernel/task.h"

#define SECCOMP_SET_MODE_FILTER_ 1

#define SECCOMP_RET_KILL_PROCESS_ 0x80000000
#define SECCOMP_RET_KILL_THREAD_ 0x00000000
#define SECCOMP_RET_TRAP_ 0x00030000
#define SECCOMP_RET_ERRNO_ 0x00050000
#define SECCOMP_RET_TRACE_ 0x7ff00000
#define SECCOMP_RET_LOG_ 0x7ffc0000
#define SECCOMP_RET_ALLOW_ 0x7fff0000
#define SECCOMP_RET_ACTION_ 0xffff0000
#define SECCOMP_RET_DATA_ 0x0000ffff

#define AUDIT_ARCH_AARCH64_ 0xc00000b7

struct seccomp_data {
    dword_t nr;
    dword_t arch;
    qword_t ip;
    qword_t args[6];
};

struct bpf_insn {
    word_t code;
    byte_t jt, jf;
    dword_t k;
};
struct bpf_prog {
    word_t len;
    word_t pad[3];
    addr_t insns;
};
static_assert(sizeof(struct bpf_prog) == 16, "bpf_prog size");
#define BPF_MAX_INSNS 4096
#define BPF_MEM_WORDS 16

struct seccomp_filter {
    atomic_uint refcount;
    struct seccomp_filter *prev;
    unsigned len;
    struct bpf_insn insns[];
};

// opcodes, which are combinations of these
enum {
    BPF_LD = 0x00, BPF_LDX = 0x01, BPF_ST = 0x02, BPF_STX = 0x03,
    BPF_ALU = 0x04, BPF_JMP = 0x05, BPF_RET = 0x06, BPF_MISC = 0x07,
    // sizes are always 32-bit, which is 0
    BPF_IMM = 0x00, BPF_ABS = 0x20, BPF_MEM = 0x60, BPF_LEN = 0x80,
    BPF_ADD = 0x00, BPF_SUB = 0x10, BPF_MUL = 0x20, BPF_DIV = 0x30, BPF_OR = 0x40,
    BPF_AND = 0x50, BPF_LSH = 0x60, BPF_RSH = 0x70, BPF_NEG = 0x80, BPF_XOR = 0xa0,
    BPF_JA = 0x00, BPF_JEQ = 0x10, BPF_JGT = 0x20, BPF_JGE = 0x30, BPF_JSET = 0x40,
    BPF_K = 0x00, BPF_X = 0x08, BPF_A = 0x10,
    BPF_TAX = 0x00, BPF_TXA = 0x80,
};

// Makes sure seccomp_run can't do anything bad or get stuck. Jumps only go forward.
static bool seccomp_validate(const struct bpf_insn *insns, unsigned len) {
    for (unsigned i = 0; i < len; i++) {
        const struct bpf_insn *insn = &insns[i];
        unsigned left = len - i - 1; // instructions after this one
        switch (insn->code) {
            case BPF_LD | BPF_ABS:
                if (insn->k % 4 != 0 || insn->k >= sizeof(struct seccomp_data))
                    return false;
                break;
            case BPF_LD | BPF_MEM: case BPF_LDX | BPF_MEM:
            case BPF_ST: case BPF_STX:
                if (insn->k >= BPF_MEM_WORDS)
                    return false;
                break;
            case BPF_ALU | BPF_DIV | BPF_K:
                if (insn->k == 0)
                    return false;
                break;
            case BPF_ALU | BPF_LSH | BPF_K: case BPF_ALU | BPF_RSH | BPF_K:
                if (insn->k >= 32)
                    return false;
                break;
            case BPF_JMP | BPF_JA:
                if (insn->k >= left)
                    return false;
                break;
            case BPF_JMP | BPF_JEQ | BPF_K: case BPF_JMP | BPF_JEQ | BPF_X:
            case BPF_JMP | BPF_JGT | BPF_K: case BPF_JMP | BPF_JGT | BPF_X:
            case BPF_JMP | BPF_JGE | BPF_K: case BPF_JMP | BPF_JGE | BPF_X:
            case BPF_JMP | BPF_JSET | BPF_K: case BPF_JMP | BPF_JSET | BPF_X:
                if (insn->jt >= left || insn->jf >= left)
                    return false;
                break;
            case BPF_LD | BPF_IMM: case BPF_LDX | BPF_IMM:
            case BPF_LD | BPF_LEN: case BPF_LDX | BPF_LEN:
            case BPF_ALU | BPF_ADD | BPF_K: case BPF_ALU | BPF_ADD | BPF_X:
            case BPF_ALU | BPF_SUB | BPF_K: case BPF_ALU | BPF_SUB | BPF_X:
            case BPF_ALU | BPF_MUL | BPF_K: case BPF_ALU | BPF_MUL | BPF_X:
            case BPF_ALU | BPF_DIV | BPF_X:
            case BPF_ALU | BPF_OR | BPF_K: case BPF_ALU | BPF_OR | BPF_X:
            case BPF_ALU | BPF_AND | BPF_K: case BPF_ALU | BPF_AND | BPF_X:
            case BPF_ALU | BPF_LSH | BPF_X: case BPF_ALU | BPF_RSH | BPF_X:
            case BPF_ALU | BPF_XOR | BPF_K: case BPF_ALU | BPF_XOR | BPF_X:
            case BPF_ALU | BPF_NEG:
            case BPF_MISC | BPF_TAX: case BPF_MISC | BPF_TXA:
            case BPF_RET | BPF_K: case BPF_RET | BPF_A:
                break;
            default:
                return false;
        }
    }
    word_t last = insns[len - 1].code;
    return last == (BPF_RET | BPF_K) || last == (BPF_RET | BPF_A);
}

static dword_t seccomp_run(const struct seccomp_filter *filter, const struct seccomp_data *data) {
    dword_t a = 0, x = 0;
    dword_t mem[BPF_MEM_WORDS] = {};
    for (const struct bpf_insn *insn = filter->insns;; insn++) {
        dword_t k = insn->k;
        dword_t operand = insn->code & BPF_X ? x : k;
        switch (insn->code) {
            case BPF_LD | BPF_ABS: memcpy(&a, (const char *) data + k, sizeof(a)); break;
            case BPF_LD | BPF_IMM: a = k; break;
            case BPF_LDX | BPF_IMM: x = k; break;
            case BPF_LD | BPF_LEN: a = sizeof(*data); break;
            case BPF_LDX | BPF_LEN: x = sizeof(*data); break;
            case BPF_LD | BPF_MEM: a = mem[k]; break;
            case BPF_LDX | BPF_MEM: x = mem[k]; break;
            case BPF_ST: mem[k] = a; break;
            case BPF_STX: mem[k] = x; break;
            case BPF_MISC | BPF_TAX: x = a; break;
            case BPF_MISC | BPF_TXA: a = x; break;

            case BPF_ALU | BPF_ADD | BPF_K: case BPF_ALU | BPF_ADD | BPF_X: a += operand; break;
            case BPF_ALU | BPF_SUB | BPF_K: case BPF_ALU | BPF_SUB | BPF_X: a -= operand; break;
            case BPF_ALU | BPF_MUL | BPF_K: case BPF_ALU | BPF_MUL | BPF_X: a *= operand; break;
            case BPF_ALU | BPF_DIV | BPF_K: case BPF_ALU | BPF_DIV | BPF_X:
                if (operand == 0)
                    return SECCOMP_RET_KILL_THREAD_;
                a /= operand;
                break;
            case BPF_ALU | BPF_OR | BPF_K: case BPF_ALU | BPF_OR | BPF_X: a |= operand; break;
            case BPF_ALU | BPF_AND | BPF_K: case BPF_ALU | BPF_AND | BPF_X: a &= operand; break;
            case BPF_ALU | BPF_XOR | BPF_K: case BPF_ALU | BPF_XOR | BPF_X: a ^= operand; break;
            case BPF_ALU | BPF_LSH | BPF_K: case BPF_ALU | BPF_LSH | BPF_X: a <<= operand & 31; break;
            case BPF_ALU | BPF_RSH | BPF_K: case BPF_ALU | BPF_RSH | BPF_X: a >>= operand & 31; break;
            case BPF_ALU | BPF_NEG: a = -a; break;

            case BPF_JMP | BPF_JA: insn += k; break;
            case BPF_JMP | BPF_JEQ | BPF_K: case BPF_JMP | BPF_JEQ | BPF_X: insn += a == operand ? insn->jt : insn->jf; break;
            case BPF_JMP | BPF_JGT | BPF_K: case BPF_JMP | BPF_JGT | BPF_X: insn += a > operand ? insn->jt : insn->jf; break;
            case BPF_JMP | BPF_JGE | BPF_K: case BPF_JMP | BPF_JGE | BPF_X: insn += a >= operand ? insn->jt : insn->jf; break;
            case BPF_JMP | BPF_JSET | BPF_K: case BPF_JMP | BPF_JSET | BPF_X: insn += a & operand ? insn->jt : insn->jf; break;

            case BPF_RET | BPF_K: return k;
            case BPF_RET | BPF_A: return a;
            default: return SECCOMP_RET_KILL_PROCESS_; // can't happen
        }
    }
}

void seccomp_retain(struct seccomp_filter *filter) {
    if (filter != NULL)
        filter->refcount++;
}

void seccomp_release(struct seccomp_filter *filter) {
    while (filter != NULL && --filter->refcount == 0) {
        struct seccomp_filter *prev = filter->prev;
        free(filter);
        filter = prev;
    }
}

int_t seccomp_add_filter(addr_t prog_addr) {
    // otherwise this could be used to confuse setuid programs
    if (!current->no_new_privs && !superuser())
        return _EACCES;
    struct bpf_prog prog;
    if (user_get(prog_addr, prog))
        return _EFAULT;
    if (prog.len == 0 || prog.len > BPF_MAX_INSNS)
        return _EINVAL;
    size_t size = prog.len * sizeof(struct bpf_insn);
    struct seccomp_filter *filter = malloc(sizeof(*filter) + size);
    if (filter == NULL)
        return _ENOMEM;
    if (user_read(prog.insns, filter->insns, size)) {
        free(filter);
        return _EFAULT;
    }
    if (!seccomp_validate(filter->insns, prog.len)) {
        free(filter);
        return _EINVAL;
    }
    filter->len = prog.len;
    filter->refcount = 1;
    filter->prev = current->seccomp; // takes over the reference
    current->seccomp = filter;
    return 0;
}

int_t sys_seccomp(uint_t op, uint_t flags, addr_t args) {
    STRACE("seccomp(%d, %#x, %#x)", op, flags, args);
    // flags would be for other threads and things that aren't implemented
    if (op != SECCOMP_SET_MODE_FILTER_ || flags != 0)
        return _EINVAL;
    return seccomp_add_filter(args);
}

bool seccomp_check(void) {
    struct cpu_state *cpu = &current->cpu;
    struct seccomp_data data = {
        .nr = cpu->regs[8],
        .arch = AUDIT_ARCH_AARCH64_,
        .ip = cpu->pc,
        .args = {cpu->regs[0], cpu->regs[1], cpu->regs[2], cpu->regs[3], cpu->regs[4], cpu->regs[5]},
    };
    // All of them run, and the strictest one wins. That's the lowest number, except
    // that KILL_PROCESS is negative.
    dword_t result = SECCOMP_RET_ALLOW_;
    for (struct seccomp_filter *filter = current->seccomp; filter != NULL; filter = filter->prev) {
        dword_t res = seccomp_run(filter, &data);
        if ((int32_t) (res & SECCOMP_RET_ACTION_) < (int32_t) (result & SECCOMP_RET_ACTION_))
            result = res;
    }

    switch (result & SECCOMP_RET_ACTION_) {
        case SECCOMP_RET_ALLOW_:
        case SECCOMP_RET_LOG_:
            return true;
        case SECCOMP_RET_ERRNO_: {
            dword_t err = result & SECCOMP_RET_DATA_;
            cpu->regs[0] = -(int64_t) (err > 4095 ? 4095 : err);
            return false;
        }
        case SECCOMP_RET_TRACE_:
            cpu->regs[0] = (int64_t) _ENOSYS;
            return false;
        case SECCOMP_RET_TRAP_:
            deliver_signal(current, SIGSYS_, (struct siginfo_) {.code = 1 /* SYS_SECCOMP */});
            return false;
        case SECCOMP_RET_KILL_THREAD_:
            printk("%d(%s) killed by seccomp for syscall %d\n", current->pid, current->comm, data.nr);
            do_exit(SIGSYS_);
        default:
            printk("%d(%s) killed by seccomp for syscall %d\n", current->pid, current->comm, data.nr);
            do_exit_group(SIGSYS_);
    }
}
