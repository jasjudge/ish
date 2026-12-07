#include <fenv.h>
#define DEFAULT_CHANNEL instr
#include "debug.h"
#include "asbestos/asbestos.h"
#include "asbestos/gen.h"
#include "asbestos/frame.h"
#include "emu/cpu.h"
#include "emu/vec.h"
#include "emu/interrupt.h"
#include "util/list.h"

extern int current_pid(void);

static void fiber_block_disconnect(struct asbestos *asbestos, struct fiber_block *block);
static void fiber_block_free(struct asbestos *asbestos, struct fiber_block *block);
static void fiber_free_jetsam(struct asbestos *asbestos);
static void fiber_resize_hash(struct asbestos *asbestos, size_t new_size);

static void asbestos_new_generation(struct asbestos *asbestos) {
    static _Atomic uint64_t last_generation = 0;
    __atomic_store_n(&asbestos->generation, ++last_generation, __ATOMIC_SEQ_CST);
}

struct asbestos *asbestos_new(struct mmu *mmu) {
    struct asbestos *asbestos = calloc(1, sizeof(struct asbestos));
    asbestos->mmu = mmu;
    fiber_resize_hash(asbestos, FIBER_INITIAL_HASH_SIZE);
    asbestos->page_hash = calloc(FIBER_PAGE_HASH_SIZE, sizeof(*asbestos->page_hash));
    asbestos->writable_code = calloc(MEM_PAGES / 8, 1);
    if (asbestos->writable_code == NULL)
        die("out of memory for asbestos");
    list_init(&asbestos->jetsam);
    lock_init(&asbestos->lock);
    wrlock_init(&asbestos->jetsam_lock);
    asbestos_new_generation(asbestos);
    return asbestos;
}

void asbestos_free(struct asbestos *asbestos) {
    for (size_t i = 0; i < asbestos->hash_size; i++) {
        struct fiber_block *block, *tmp;
        if (list_null(&asbestos->hash[i]))
            continue;
        list_for_each_entry_safe(&asbestos->hash[i], block, tmp, chain) {
            fiber_block_free(asbestos, block);
        }
    }
    fiber_free_jetsam(asbestos);
    free(asbestos->page_hash);
    free(asbestos->writable_code);
    free(asbestos->hash);
    free(asbestos);
}

static inline struct list *blocks_list(struct asbestos *asbestos, page_t page, int i) {
    // TODO is this a good hash function?
    return &asbestos->page_hash[page % FIBER_PAGE_HASH_SIZE].blocks[i];
}

// Invalidates blocks in one bucket of the page hash, if they're in range
static bool invalidate_bucket(struct asbestos *asbestos, size_t bucket, page_t start, page_t end) {
    bool invalidated = false;
    for (int i = 0; i <= 1; i++) {
        struct list *blocks = &asbestos->page_hash[bucket].blocks[i];
        if (list_null(blocks))
            continue;
        struct fiber_block *block, *tmp;
        list_for_each_entry_safe(blocks, block, tmp, page[i]) {
            // other pages can have the same hash
            page_t page = PAGE(i == 0 ? block->addr : block->end_addr);
            if (page < start || page >= end)
                continue;
            fiber_block_disconnect(asbestos, block);
            block->is_jetsam = true;
            list_add(&asbestos->jetsam, &block->jetsam);
            invalidated = true;
        }
    }
    return invalidated;
}

void asbestos_invalidate_range(struct asbestos *asbestos, page_t start, page_t end) {
    lock(&asbestos->lock);
    bool invalidated = false;
    if (end - start >= FIBER_PAGE_HASH_SIZE) {
        // every bucket has something in range, so only look at each one once
        for (size_t bucket = 0; bucket < FIBER_PAGE_HASH_SIZE; bucket++)
            invalidated |= invalidate_bucket(asbestos, bucket, start, end);
    } else {
        for (page_t page = start; page < end; page++)
            invalidated |= invalidate_bucket(asbestos, page % FIBER_PAGE_HASH_SIZE, start, end);
    }
    if (invalidated)
        asbestos_new_generation(asbestos);
    unlock(&asbestos->lock);
}

void asbestos_invalidate_page(struct asbestos *asbestos, page_t page) {
    asbestos_invalidate_range(asbestos, page, page + 1);
}
void asbestos_invalidate_all(struct asbestos *asbestos) {
    asbestos_invalidate_range(asbestos, 0, MEM_PAGES);
}

static void fiber_resize_hash(struct asbestos *asbestos, size_t new_size) {
    TRACE_(verbose, "%d resizing hash to %lu, using %lu bytes for gadgets\n", current_pid(), new_size, asbestos->mem_used);
    struct list *new_hash = calloc(new_size, sizeof(struct list));
    for (size_t i = 0; i < asbestos->hash_size; i++) {
        if (list_null(&asbestos->hash[i]))
            continue;
        struct fiber_block *block, *tmp;
        list_for_each_entry_safe(&asbestos->hash[i], block, tmp, chain) {
            list_remove(&block->chain);
            list_init_add(&new_hash[block->addr % new_size], &block->chain);
        }
    }
    free(asbestos->hash);
    asbestos->hash = new_hash;
    asbestos->hash_size = new_size;
}

static void fiber_insert(struct asbestos *asbestos, struct fiber_block *block) {
    asbestos->mem_used += block->used;
    asbestos->num_blocks++;
    // target an average hash chain length of 1-2
    if (asbestos->num_blocks >= asbestos->hash_size * 2)
        fiber_resize_hash(asbestos, asbestos->hash_size * 2);

    list_init_add(&asbestos->hash[block->addr % asbestos->hash_size], &block->chain);
    list_init_add(blocks_list(asbestos, PAGE(block->addr), 0), &block->page[0]);
    if (PAGE(block->addr) != PAGE(block->end_addr))
        list_init_add(blocks_list(asbestos, PAGE(block->end_addr), 1), &block->page[1]);
}

static struct fiber_block *fiber_lookup(struct asbestos *asbestos, addr_t addr) {
    struct list *bucket = &asbestos->hash[addr % asbestos->hash_size];
    if (list_null(bucket))
        return NULL;
    struct fiber_block *block;
    list_for_each_entry(bucket, block, chain) {
        if (block->addr == addr)
            return block;
    }
    return NULL;
}

static struct fiber_block *fiber_block_compile(addr_t ip, struct tlb *tlb) {
    struct gen_state state;
    TRACE("%d %08x --- compiling:\n", current_pid(), ip);
    gen_start(ip, &state);
    while (true) {
        if (!gen_step(&state, tlb))
            break;
        // no block should span more than 2 pages
        // guarantee this by limiting total block size to 1 page
        // guarantee that by stopping as soon as there's less space left than
        // the maximum length of an x86 instruction
        // TODO refuse to decode instructions longer than 15 bytes
        if (state.ip - ip >= PAGE_SIZE - 15) {
            gen_exit(&state);
            break;
        }
    }
    gen_end(&state);
    assert(state.ip - ip <= PAGE_SIZE);
    jit_compile(&state);
    jit_free_ops(&state);
    state.block->used = state.capacity;
    return state.block;
}

// Remove all pointers to the block. It can't be freed yet because another
// thread may be executing it.
static void fiber_block_disconnect(struct asbestos *asbestos, struct fiber_block *block) {
    if (asbestos != NULL) {
        asbestos->mem_used -= block->used;
        asbestos->num_blocks--;
    }
    list_remove(&block->chain);
    for (int i = 0; i <= 1; i++) {
        list_remove(&block->page[i]);
        list_remove_safe(&block->jumps_from_links[i]);

        struct fiber_block *prev_block, *tmp;
        list_for_each_entry_safe(&block->jumps_from[i], prev_block, tmp, jumps_from_links[i]) {
            if (prev_block->jump_ip[i] != NULL)
                *prev_block->jump_ip[i] = prev_block->old_jump_ip[i];
            list_remove(&prev_block->jumps_from_links[i]);
        }
    }
}

static void fiber_block_free(struct asbestos *asbestos, struct fiber_block *block) {
    fiber_block_disconnect(asbestos, block);
    free(block);
}

static void fiber_free_jetsam(struct asbestos *asbestos) {
    struct fiber_block *block, *tmp;
    list_for_each_entry_safe(&asbestos->jetsam, block, tmp, jetsam) {
        list_remove(&block->jetsam);
        free(block);
    }
}

int fiber_enter(struct fiber_block *block, struct fiber_frame *frame, struct tlb *tlb);

static inline size_t fiber_cache_hash(addr_t ip) {
    return (ip ^ (ip >> 12)) % FIBER_CACHE_SIZE;
}

// Block pointers each thread keeps from one interrupt to the next. They're only
// valid while holding the jetsam_lock of an asbestos with the same generation.
struct fiber_thread {
    uint64_t generation;
    struct fiber_frame frame;
};
static pthread_key_t fiber_thread_key;
__attribute__((constructor)) static void create_fiber_thread_key(void) {
    pthread_key_create(&fiber_thread_key, free);
}

static struct fiber_thread *fiber_thread_get(struct asbestos *asbestos) {
    struct fiber_thread *thread = pthread_getspecific(fiber_thread_key);
    if (thread == NULL) {
        thread = calloc(1, sizeof(*thread));
        if (thread == NULL)
            die("out of memory for fiber cache");
        pthread_setspecific(fiber_thread_key, thread);
    }
    uint64_t generation = __atomic_load_n(&asbestos->generation, __ATOMIC_SEQ_CST);
    if (thread->generation != generation) {
        memset(thread->frame.block_cache, 0, sizeof(thread->frame.block_cache));
        memset(thread->frame.ret_cache, 0, sizeof(thread->frame.ret_cache));
        thread->generation = generation;
    }
    return thread;
}

// Whether one of the jumps at the end of a block goes to an address, and hasn't
// been replaced with a pointer to the target block yet
static inline bool fiber_block_jumps_to(struct fiber_block *block, int i, addr_t addr) {
    if (block->jump_ip[i] == NULL)
        return false;
    unsigned long target = __atomic_load_n(block->jump_ip[i], __ATOMIC_RELAXED);
    // See fake_ip in gen.c. The top bit means it's an address and not a pointer.
    // Adding the jump offset can leave garbage in the bits below that.
    return (target >> 63) != 0 && (addr_t) target == addr;
}

// Make sure that writing to the code in this block gets noticed
static void watch_for_writes(struct asbestos *asbestos, struct fiber_block *block, struct tlb *tlb) {
    for (page_t page = PAGE(block->addr); page <= PAGE(block->end_addr); page++) {
        uint8_t bit = 1 << (page % 8);
        if (asbestos->writable_code[page / 8] & bit)
            continue;
        if (mmu_translate(asbestos->mmu, page << PAGE_BITS, MEM_WRITE) == NULL)
            continue;
        __atomic_fetch_or(&asbestos->writable_code[page / 8], bit, __ATOMIC_SEQ_CST);
        // Other threads flush their TLBs the next time they look at this
        __atomic_fetch_add(&asbestos->mmu->changes, 1, __ATOMIC_SEQ_CST);
        tlb_flush(tlb);
    }
}

void asbestos_write_miss(struct asbestos *asbestos, page_t page) {
    uint8_t bit = 1 << (page % 8);
    if (!(__atomic_load_n(&asbestos->writable_code[page / 8], __ATOMIC_SEQ_CST) & bit))
        return;
    __atomic_fetch_and(&asbestos->writable_code[page / 8], ~bit, __ATOMIC_SEQ_CST);
    asbestos_invalidate_page(asbestos, page);
    // This thread still has pointers to those blocks in its caches. Stop at the end of
    // the current block to get rid of them.
    struct fiber_thread *thread = pthread_getspecific(fiber_thread_key);
    if (thread != NULL && thread->frame.cpu.poked_ptr != NULL)
        __atomic_store_n(thread->frame.cpu.poked_ptr, true, __ATOMIC_SEQ_CST);
}

static int cpu_step_to_interrupt(struct cpu_state *cpu, struct tlb *tlb) {
    struct asbestos *asbestos = cpu->mmu->asbestos;
    read_wrlock(&asbestos->jetsam_lock);

    struct fiber_thread *thread = fiber_thread_get(asbestos);
    struct fiber_frame *frame = &thread->frame;
    struct fiber_block **cache = frame->block_cache;
    frame->last_block = NULL;
    frame->cpu = *cpu;
    assert(asbestos->mmu == cpu->mmu);

    int interrupt = INT_NONE;
    while (interrupt == INT_NONE) {
        addr_t ip = frame->cpu.eip;
        size_t cache_index = fiber_cache_hash(ip);
        struct fiber_block *block = cache[cache_index];
        if (block == NULL || block->addr != ip) {
            lock(&asbestos->lock);
            block = fiber_lookup(asbestos, ip);
            if (block == NULL) {
                block = fiber_block_compile(ip, tlb);
                fiber_insert(asbestos, block);
                watch_for_writes(asbestos, block, tlb);
            } else {
                TRACE("%d %08x --- missed cache\n", current_pid(), ip);
            }
            cache[cache_index] = block;
            unlock(&asbestos->lock);
        }
        struct fiber_block *last_block = frame->last_block;
        // Check if there's anything to do before taking the lock, because
        // every thread in the process fights over it
        if (last_block != NULL &&
                (fiber_block_jumps_to(last_block, 0, block->addr) ||
                 fiber_block_jumps_to(last_block, 1, block->addr))) {
            lock(&asbestos->lock);
            // can't mint new pointers to a block that has been marked jetsam
            // and is thus assumed to have no pointers left
            if (!last_block->is_jetsam && !block->is_jetsam) {
                for (int i = 0; i <= 1; i++) {
                    if (fiber_block_jumps_to(last_block, i, block->addr)) {
                        __atomic_store_n(last_block->jump_ip[i], (unsigned long) block->code, __ATOMIC_RELEASE);
                        list_add(&block->jumps_from[i], &last_block->jumps_from_links[i]);
                    }
                }
            }

            unlock(&asbestos->lock);
        }
        frame->last_block = block;

        // block may be jetsam, but that's ok, because it can't be freed until
        // every thread on this asbestos is not executing anything

        TRACE("%d %08x --- cycle %ld\n", current_pid(), ip, frame->cpu.cycle);

        interrupt = fiber_enter(block, frame, tlb);
        if (interrupt == INT_NONE && __atomic_exchange_n(cpu->poked_ptr, false, __ATOMIC_SEQ_CST))
            interrupt = INT_TIMER;
        if (interrupt == INT_NONE && ++frame->cpu.cycle % (1 << 10) == 0)
            interrupt = INT_TIMER;
    }
    *cpu = frame->cpu;

    read_wrunlock(&asbestos->jetsam_lock);
    return interrupt;
}

static int cpu_single_step(struct cpu_state *cpu, struct tlb *tlb) {
    struct gen_state state;
    gen_start(cpu->eip, &state);
    gen_step(&state, tlb);
    gen_exit(&state);
    gen_end(&state);
    jit_free_ops(&state);

    struct fiber_block *block = state.block;
    struct fiber_frame frame = {.cpu = *cpu};
    int interrupt = fiber_enter(block, &frame, tlb);
    *cpu = frame.cpu;
    fiber_block_free(NULL, block);
    if (interrupt == INT_NONE)
        interrupt = INT_DEBUG;
    return interrupt;
}

int cpu_run_to_interrupt(struct cpu_state *cpu, struct tlb *tlb) {
    if (cpu->poked_ptr == NULL)
        cpu->poked_ptr = &cpu->_poked;
    tlb_refresh(tlb, cpu->mmu);
    if (unlikely(cpu->mxcsr_changed != 0))
        vec_set_rounding(cpu);
    int interrupt = (cpu->tf ? cpu_single_step : cpu_step_to_interrupt)(cpu, tlb);
    if (unlikely(cpu->mxcsr_changed != 0))
        fesetround(FE_TONEAREST);
    cpu->trapno = interrupt;

    struct asbestos *asbestos = cpu->mmu->asbestos;
    // Don't bother with the lock if there's nothing to free. If this misses
    // something that was just added, it'll get freed next time.
    if (list_empty(&asbestos->jetsam))
        return interrupt;
    lock(&asbestos->lock);
    if (!list_empty(&asbestos->jetsam)) {
        // write-lock the jetsam_lock to wait until other asbestos threads get
        // to this point, so they will all clear out their block pointers
        // TODO: use RCU for better performance
        unlock(&asbestos->lock);
        write_wrlock(&asbestos->jetsam_lock);
        lock(&asbestos->lock);
        fiber_free_jetsam(asbestos);
        asbestos_new_generation(asbestos);
        write_wrunlock(&asbestos->jetsam_lock);
    }
    unlock(&asbestos->lock);

    return interrupt;
}

void cpu_poke(struct cpu_state *cpu) {
    __atomic_store_n(cpu->poked_ptr, true, __ATOMIC_SEQ_CST);
}
