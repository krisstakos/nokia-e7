/*
 * QEMU TCG plugin for the E7 workload estimate.
 *
 * Counts executed ARM instructions by cost class, simulates the ARM1136's
 * L1 I- and D-caches (set-associative, LRU, 32-byte lines), and writes a
 * snapshot of all counters each time one of the marker functions runs.
 *
 *   qemu-arm -cpu arm1136 -plugin ./libe7insn.so,m0=0x..,m1=..,m4=..,out=insn.csv,\
 *            icache=16,dcache=16 ./sm64prof 3000 frames.csv
 *
 * m0..m4: entry addresses of e7prof_mark_{frame,gfx_begin,gfx_end,audio_begin,audio_end}
 * icache/dcache: sizes in KB (0 disables that simulation)
 * hot=<file>: also count executions + cache misses per translated block and
 *   write "vaddr,insns,execs,imiss,dmiss" lines there at exit (map the
 *   addresses to functions with nm; see sources/SpaghettiKart/e7/prof/hot.py)
 * hoton=<addr>,hotoff=<addr>: only count blocks between calls of these
 *   functions (default: always)
 * dmiss counts load misses only; smiss the store misses, which don't allocate (the
 *   ARM1136 D-cache is read-allocate)
 * sum=1: a marker writes the counters summed over all threads (vCPUs) instead of
 *   the calling thread's own: the work of every thread between two markers, which
 *   is what a one-core phone runs (NFSIISE: game, timer, mixer, message threads)
 *
 * (copy of sources/c1/prof/e7insn.c with sum=1 added, for sources/NFSIISE/e7/prof)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <glib.h>
#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

enum {
    C_ALU, C_MUL, C_LOAD, C_STORE, C_LDM, C_STM, C_LDSTM_REGS, C_BRANCH,
    C_VARITH, C_VDIV, C_VLDST, C_VMOV, C_INSN,
    C_IMISS, C_DMISS, C_DACCESS, C_SMISS,
    NC
};
static const char *cname[NC] = {
    "alu", "mul", "load", "store", "ldm", "stm", "ldstm_regs", "branch",
    "varith", "vdiv", "vldst", "vmov", "insn", "imiss", "dmiss", "daccess", "smiss",
};

struct Counters { uint64_t c[NC]; };
static struct qemu_plugin_scoreboard *sb;
static qemu_plugin_u64 ent[NC];

#define NMARK 16
static uint64_t marker[NMARK];
static FILE *out;

/* per translated block, when hot= is given (one per translation; the exit
   dump sums retranslations of the same address) */
struct Hot { uint64_t va; uint32_t n, len; uint64_t execs, imiss, dmiss; };
static const char *hot_path;
static GPtrArray *hots;
static uint64_t hot_on_va, hot_off_va;
static int hot_on = 1;
static void on_hot_switch(unsigned vcpu, void *ud) { (void)vcpu; hot_on = (int)(uintptr_t)ud; }

/* ---- cache model ---------------------------------------------------- */

#define LINE_SHIFT 5
#define WAYS 4
struct Cache { int sets; uint32_t *tag; uint8_t *age; };
static struct Cache icache, dcache;

static void cache_init(struct Cache *c, int kb) {
    c->sets = kb ? (kb * 1024) >> LINE_SHIFT >> 2 : 0;   /* /WAYS */
    if (!c->sets) return;
    c->tag = g_new0(uint32_t, c->sets * WAYS);
    c->age = g_new0(uint8_t, c->sets * WAYS);
    for (int i = 0; i < c->sets * WAYS; i++) { c->tag[i] = UINT32_MAX; c->age[i] = i % WAYS; }
}

/* returns 1 on miss */
static int cache_access_(struct Cache *c, uint64_t addr, int alloc) {
    const uint32_t line = (uint32_t)(addr >> LINE_SHIFT);
    const int set = line % c->sets;
    uint32_t *t = &c->tag[set * WAYS];
    uint8_t *a = &c->age[set * WAYS];
    int hit = -1, victim = 0;
    for (int w = 0; w < WAYS; w++) {
        if (t[w] == line) hit = w;
        if (a[w] > a[victim]) victim = w;
    }
    if (hit < 0 && !alloc) return 1;
    const int use = hit >= 0 ? hit : victim;
    const uint8_t old = a[use];
    for (int w = 0; w < WAYS; w++) if (a[w] < old) a[w]++;
    a[use] = 0;
    if (hit < 0) t[use] = line;
    return hit < 0;
}

static int cache_access(struct Cache *c, uint64_t addr) { return cache_access_(c, addr, 1); }

static struct Counters *cnt(unsigned vcpu) { return qemu_plugin_scoreboard_find(sb, vcpu); }

static void on_mem(unsigned vcpu, qemu_plugin_meminfo_t info, uint64_t vaddr, void *ud) {
    struct Counters *c = cnt(vcpu);
    c->c[C_DACCESS]++;
    /* ARM1136 L1 D: write-back, read-allocate: a store that misses goes to the write
       buffer and doesn't fill a line (smiss: cheap unless the buffer is full) */
    if (qemu_plugin_mem_is_store(info)) {
        c->c[C_SMISS] += cache_access_(&dcache, vaddr, 0);
        return;
    }
    const int miss = cache_access(&dcache, vaddr);
    c->c[C_DMISS] += miss;
    if (ud) ((struct Hot *)ud)->dmiss += miss & hot_on;
}

/* I-cache: touch every line a translated block spans, each time it runs */
static void on_tb(unsigned vcpu, void *ud) {
    const uint64_t span = (uintptr_t)ud;
    const uint64_t start = span >> 16, len = span & 0xffff;
    struct Counters *c = cnt(vcpu);
    for (uint64_t a = start & ~31ull; a < start + len; a += 32)
        c->c[C_IMISS] += cache_access(&icache, a);
}

static void on_tb_hot(unsigned vcpu, void *ud) {
    struct Hot *h = ud;
    struct Counters *c = cnt(vcpu);
    h->execs += hot_on;
    if (icache.sets)
        for (uint64_t a = h->va & ~31ull; a < h->va + h->len; a += 32) {
            const int miss = cache_access(&icache, a);
            c->c[C_IMISS] += miss;
            h->imiss += miss & hot_on;
        }
}

static int sum_all;
static GMutex out_lock;
static void on_marker(unsigned vcpu, void *ud) {
    const int id = (int)(uintptr_t)ud;
    struct Counters s;
    if (sum_all) {
        memset(&s, 0, sizeof s);
        const int nv = qemu_plugin_num_vcpus();
        for (int v = 0; v < nv; v++) {
            const struct Counters *c = cnt(v);
            for (int i = 0; i < NC; i++) s.c[i] += c->c[i];
        }
    } else {
        s = *cnt(vcpu);
    }
    g_mutex_lock(&out_lock);
    fprintf(out, "%d", id);
    for (int i = 0; i < NC; i++) fprintf(out, ",%llu", (unsigned long long)s.c[i]);
    fputc('\n', out);
    g_mutex_unlock(&out_lock);
}

/* ---- classification (capstone mnemonics) ----------------------------- */

static int starts(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

static int is_branch(const char *m) {
    if (m[0] != 'b') return 0;
    if (starts(m, "bic") || starts(m, "bfc") || starts(m, "bfi") || starts(m, "bkpt")) return 0;
    return 1;   /* b, bl, bx, blx + condition codes */
}

static int count_regs(const char *ops) {
    const char *l = strchr(ops, '{'), *r = strchr(ops, '}');
    if (!l || !r) return 1;
    int n = 1;
    for (const char *p = l; p < r; p++) {
        if (*p == ',') n++;
        if (*p == '-') n += 3;   /* ranges like r4-r7: rough */
    }
    return n;
}

static int classify(const char *dis, int *nregs) {
    char m[32];
    int i = 0;
    while (dis[i] && dis[i] != ' ' && i < 31) { m[i] = dis[i]; i++; }
    m[i] = 0;
    *nregs = 0;
    if (starts(m, "vdiv") || starts(m, "vsqrt")) return C_VDIV;
    if (starts(m, "vldr") || starts(m, "vstr") || starts(m, "vldm") || starts(m, "vstm") ||
        starts(m, "vpush") || starts(m, "vpop")) return C_VLDST;
    if (starts(m, "vmov") || starts(m, "vmrs") || starts(m, "vmsr")) return C_VMOV;
    if (m[0] == 'v') return C_VARITH;
    if (starts(m, "ldm") || starts(m, "pop")) { *nregs = count_regs(dis + i); return C_LDM; }
    if (starts(m, "stm") || starts(m, "push")) { *nregs = count_regs(dis + i); return C_STM; }
    if (starts(m, "ldr")) return C_LOAD;
    if (starts(m, "str")) return C_STORE;
    if (is_branch(m)) return C_BRANCH;
    if (starts(m, "mul") || starts(m, "mla") || starts(m, "mls") || starts(m, "umull") ||
        starts(m, "smull") || starts(m, "umlal") || starts(m, "smlal") || starts(m, "smul") ||
        starts(m, "smla")) return C_MUL;
    return C_ALU;
}

static void on_trans(qemu_plugin_id_t id, struct qemu_plugin_tb *tb) {
    (void)id;
    const size_t n = qemu_plugin_tb_n_insns(tb);
    qemu_plugin_register_vcpu_tb_exec_inline_per_vcpu(tb, QEMU_PLUGIN_INLINE_ADD_U64, ent[C_INSN], n);

    struct Hot *hot = NULL;
    if (hot_path && n) {
        struct qemu_plugin_insn *last = qemu_plugin_tb_get_insn(tb, n - 1);
        hot = g_new0(struct Hot, 1);
        hot->va = qemu_plugin_tb_vaddr(tb);
        hot->n = n;
        hot->len = qemu_plugin_insn_vaddr(last) + qemu_plugin_insn_size(last) - hot->va;
        g_ptr_array_add(hots, hot);
        qemu_plugin_register_vcpu_tb_exec_cb(tb, on_tb_hot, QEMU_PLUGIN_CB_NO_REGS, hot);
    } else if (icache.sets && n) {
        struct qemu_plugin_insn *last = qemu_plugin_tb_get_insn(tb, n - 1);
        const uint64_t start = qemu_plugin_tb_vaddr(tb);
        const uint64_t len = qemu_plugin_insn_vaddr(last) + qemu_plugin_insn_size(last) - start;
        qemu_plugin_register_vcpu_tb_exec_cb(tb, on_tb, QEMU_PLUGIN_CB_NO_REGS,
                                             (void *)(uintptr_t)((start << 16) | (len & 0xffff)));
    }

    for (size_t i = 0; i < n; i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        const uint64_t va = qemu_plugin_insn_vaddr(insn);
        if (hot_path && hot_on_va && va == hot_on_va)
            qemu_plugin_register_vcpu_insn_exec_cb(insn, on_hot_switch, QEMU_PLUGIN_CB_NO_REGS, (void *)1);
        if (hot_path && hot_off_va && va == hot_off_va)
            qemu_plugin_register_vcpu_insn_exec_cb(insn, on_hot_switch, QEMU_PLUGIN_CB_NO_REGS, (void *)0);
        for (int k = 0; k < NMARK; k++)
            if (marker[k] && va == marker[k])
                qemu_plugin_register_vcpu_insn_exec_cb(insn, on_marker, QEMU_PLUGIN_CB_NO_REGS,
                                                       (void *)(uintptr_t)k);
        char *dis = qemu_plugin_insn_disas(insn);
        int nregs;
        const int cls = classify(dis ? dis : "", &nregs);
        g_free(dis);
        qemu_plugin_register_vcpu_insn_exec_inline_per_vcpu(insn, QEMU_PLUGIN_INLINE_ADD_U64, ent[cls], 1);
        if (nregs)
            qemu_plugin_register_vcpu_insn_exec_inline_per_vcpu(insn, QEMU_PLUGIN_INLINE_ADD_U64,
                                                                ent[C_LDSTM_REGS], nregs);
        if (dcache.sets && (cls == C_LOAD || cls == C_STORE || cls == C_LDM || cls == C_STM || cls == C_VLDST))
            qemu_plugin_register_vcpu_mem_cb(insn, on_mem, QEMU_PLUGIN_CB_NO_REGS, QEMU_PLUGIN_MEM_RW, hot);
    }
}

static void plugin_exit(qemu_plugin_id_t id, void *ud) {
    (void)id; (void)ud;
    if (out) fclose(out);
    if (hot_path && hots) {
        FILE *h = fopen(hot_path, "w");
        if (h) {
            for (guint i = 0; i < hots->len; i++) {
                const struct Hot *x = g_ptr_array_index(hots, i);
                if (x->execs)
                    fprintf(h, "%llx,%u,%llu,%llu,%llu\n", (unsigned long long)x->va, x->n,
                            (unsigned long long)x->execs, (unsigned long long)x->imiss,
                            (unsigned long long)x->dmiss);
            }
            fclose(h);
        }
    }
    qemu_plugin_scoreboard_free(sb);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                           int argc, char **argv) {
    (void)info;
    const char *path = "insn.csv";
    int ikb = 16, dkb = 16;
    for (int i = 0; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) continue;
        *eq = 0;
        const char *k = argv[i], *v = eq + 1;
        if (k[0] == 'm' && !k[2]) {
            int hv = (k[1] >= '0' && k[1] <= '9') ? k[1] - '0' : (k[1] >= 'a' && k[1] <= 'f') ? k[1] - 'a' + 10 : -1;
            if (hv >= 0 && hv < NMARK) marker[hv] = strtoull(v, NULL, 0);
            else { fprintf(stderr, "e7insn: unknown arg %s\n", k); return -1; }
        }
        else if (!strcmp(k, "out")) path = v;
        else if (!strcmp(k, "icache")) ikb = atoi(v);
        else if (!strcmp(k, "dcache")) dkb = atoi(v);
        else if (!strcmp(k, "hot")) { hot_path = v; hots = g_ptr_array_new(); }
        else if (!strcmp(k, "hoton")) { hot_on_va = strtoull(v, NULL, 0); hot_on = 0; }
        else if (!strcmp(k, "hotoff")) hot_off_va = strtoull(v, NULL, 0);
        else if (!strcmp(k, "sum")) sum_all = atoi(v);
        else { fprintf(stderr, "e7insn: unknown arg %s\n", k); return -1; }
    }
    out = fopen(path, "w");
    if (!out) return -1;
    fprintf(out, "marker");
    for (int i = 0; i < NC; i++) fprintf(out, ",%s", cname[i]);
    fputc('\n', out);

    cache_init(&icache, ikb);
    cache_init(&dcache, dkb);
    sb = qemu_plugin_scoreboard_new(sizeof(struct Counters));
    for (int i = 0; i < NC; i++)
        ent[i] = (qemu_plugin_u64){ sb, offsetof(struct Counters, c) + i * sizeof(uint64_t) };

    qemu_plugin_register_vcpu_tb_trans_cb(id, on_trans);
    qemu_plugin_register_atexit_cb(id, plugin_exit, NULL);
    return 0;
}
