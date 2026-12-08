/* PC native runtime - entry point and core.
 *
 * Every program of the game (src/gen/<module>, recompiled by tools/recomp.py)
 * runs on a fresh 4 GB guest address space loaded from the original
 * executable (game\cd\<EXE>); src/game/game.c (game_main) is the launcher
 * that decides which program runs with which arguments - for a game with a
 * DOS launcher (MCP.EXE, a batch file...) it is that launcher rewritten.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <SDL2/SDL.h>
#include "rt.h"

CPU cpu;
const FuncEnt *rt_functab;
int rt_nfuncs;
u32 rt_tail_ret;
u8 *MEM;
u8 rt_parity_tab[256];
FILE *rt_logf;
char rt_root[512];
u32 rt_game_var[8];

void rt_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (rt_logf) { vfprintf(rt_logf, fmt, ap); fflush(rt_logf); }
    va_end(ap);
}

void rt_fatal(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("FATAL: %s\n", buf);
    rt_log("regs: eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x\n",
           cpu.r[0], cpu.r[1], cpu.r[2], cpu.r[3], cpu.r[4], cpu.r[5], cpu.r[6], cpu.r[7]);
    for (int i = 0; i < 16; i++) rt_log(" [esp+%02x]=%08x", i * 4, RD32(cpu.r[4] + i * 4));
    rt_log("\n");
    if (!getenv(ENV("HIDDEN"))) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, GAME_TITLE, buf, NULL);
    exit(1);
}

/* ---- function dispatch ---- */
void (*rt_lookup(u32 addr))(void)
{
    int lo = 0, hi = rt_nfuncs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (rt_functab[mid].addr == addr) return rt_functab[mid].fn;
        if (rt_functab[mid].addr < addr) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

extern void irq_magic(u32 n);
static void magic_return(u32 target)
{
    /* the game chained to the handler that was installed before it: do what
       the original BIOS handler did, then return like iretd */
    irq_magic(target - MAGIC_IRET);
    cpu.r[R_ESP] += 12;
}

void rt_call(u32 target, u32 at)
{
    rt_poll();
    if (target >= MAGIC_IRET && target < MAGIC_IRET + 0x100) {
        /* far call/jmp to an old handler through a 48-bit pointer is handled
           by the caller sites; a near call into it just returns */
        irq_magic(target - MAGIC_IRET);
        cpu.r[R_ESP] += 4;
        return;
    }
    void (*fn)(void) = rt_lookup(target);
    if (!fn) {
        if (rt_jit_call(target)) return;
        rt_fatal("call to unknown code %08x from %08x", target, at);
    }
    fn();
}

/* ---- run-time generated code (copies of templates, tools/jit_<module>.txt) ---- */
u32 rt_jit_delta;
static struct { const FuncEnt *tab; const JitEnt *jit; } jit_regs[8];
static int njit_regs;

void rt_jit_register(const FuncEnt *tab, const JitEnt *jit)
{
    if (njit_regs < 8) { jit_regs[njit_regs].tab = tab; jit_regs[njit_regs].jit = jit; njit_regs++; }
}

/* at program load: templates that begin with the same fixed bytes - harmless
   now (a cache hit is checked against the whole template, jit_match), but
   worth knowing: before that check Future Shock's 2- and 3-light routines
   (same first 12 bytes) ran each other's code and walls went black */
static void jit_check_heads(void)
{
    for (int r = 0; r < njit_regs; r++) {
        if (jit_regs[r].tab != rt_functab) continue;
        for (const JitEnt *a = jit_regs[r].jit; a->addr; a++)
            for (const JitEnt *b = a + 1; b->addr; b++) {
                u32 k = 0, len = a->len < b->len ? a->len : b->len;
                while (k < len && a->mask[k] == '1' && b->mask[k] == '1' && MEM[a->addr + k] == MEM[b->addr + k]) k++;
                if (k >= 8) rt_log("jit: templates %08x and %08x begin with the same %u bytes\n", a->addr, b->addr, k);
            }
    }
}

/* which template is the code at addr a copy of?  (the bytes the program does
   not patch must match; small cache of recent buffers).  A cache hit is
   checked against the whole template: templates can share their first bytes
   (Future Shock's 2- and 3-light routines 475a8c / 475b18 have the same first
   12), and a buffer address reused by the other one ran the wrong routine -
   a wall hit by a bullet (its impact light makes 3 lights) went black. */
static int jit_match(u32 addr, const JitEnt *e)
{
    for (u32 k = 0; k < e->len; k++)
        if (e->mask[k] == '1' && MEM[addr + k] != MEM[e->addr + k]) return 0;
    return 1;
}

static const JitEnt *jit_find(u32 addr)
{
    static struct { u32 addr; const JitEnt *e; } cache[64];
    unsigned h = (addr >> 2) & 63;
    if (cache[h].addr == addr && cache[h].e && jit_match(addr, cache[h].e)) return cache[h].e;
    for (int r = 0; r < njit_regs; r++) {
        if (jit_regs[r].tab != rt_functab) continue;
        for (const JitEnt *e = jit_regs[r].jit; e->addr; e++) {
            if (jit_match(addr, e)) {
                cache[h].addr = addr; cache[h].e = e;
                return e;
            }
        }
    }
    return NULL;
}

/* a call into a buffer holding a copy of a code template: run the compiled
   template with its patched fields read from the copy */
int rt_jit_call(u32 target)
{
    const JitEnt *e = jit_find(target);
    if (!e) return 0;
    u32 save = rt_jit_delta;
    rt_jit_delta = target - e->addr;
    e->fn();
    rt_jit_delta = save;
    return 1;
}

/* call m16:32 (pushfd; call far [old handler]): an interrupt handler chaining
   to the one installed before it - that handler's iretd pops eip, cs, eflags */
void rt_call_far(u32 target, u32 at)
{
    if (target == MAGIC_IRET + 0xf1) {  /* far call into a native MIDI callback (Future Shock: SOS A003h driver) */
        extern void sound_midi_callback(void) __attribute__((weak));
        if (sound_midi_callback) sound_midi_callback(); else cpu.r[R_ESP] += 8;
        return;
    }
    if (target == MAGIC_SVC) {          /* far call into the (native) sound driver's service */
        extern void sound_service(void) __attribute__((weak));
        if (sound_service) sound_service();
        cpu.r[R_ESP] += 8;
        return;
    }
    if (target >= MAGIC_IRET && target < MAGIC_IRET + 0x100) {
        irq_magic(target - MAGIC_IRET);
        cpu.r[R_ESP] += 12;
        return;
    }
    rt_call(target, at);
}

/* retf from an interrupt handler into the handler that was there before it
   (Miles AIL chains the BIOS timer this way): run the BIOS side and drop the
   interrupt frame that handler's iretd would have popped */
void rt_magic_chain(u32 ra)
{
    irq_magic(ra - MAGIC_IRET);
    cpu.r[R_ESP] += 12;
}

/* non-local return: a ret to the return address of an OUTER frame (Terminator:
   Future Shock's game loop is left by a menu callback that pops its own return
   address and rets to the loop's caller).  The generated code after every call
   checks rt_unwind: the call site whose return address it is resumes there,
   every other frame returns at once. */
u32 rt_unwind;

static int is_return_site(u32 t)
{
    if (t < 0x10000u || t >= 0x40000000u) return 0;   /* code may sit in a data object too */
    if (RD8(t - 5) == 0xe8) return 1;                                   /* call rel32 */
    if (RD8(t - 2) == 0xff && (RD8(t - 1) & 0x38) == 0x10) return 1;    /* call reg / [reg] */
    if (RD8(t - 3) == 0xff && (RD8(t - 2) & 0x38) == 0x10) return 1;    /* call [reg+d8] */
    if (RD8(t - 6) == 0xff && (RD8(t - 5) & 0x38) == 0x10) return 1;    /* call [d32] / [reg+d32] */
    if (RD8(t - 7) == 0xff && (RD8(t - 6) & 0x38) == 0x10) return 1;    /* call [sib+d32] */
    return 0;
}

void rt_jump(u32 target, u32 at)
{
    if (target >= MAGIC_IRET && target < MAGIC_IRET + 0x100) { magic_return(target); return; }
    void (*fn)(void) = rt_lookup(target);
    if (!fn) {
        if (is_return_site(target)) {
            static int logged;
            if (logged++ < 20) rt_log("unwind: ret from %08x to outer return site %08x\n", at, target);
            rt_unwind = target;
            return;
        }
        rt_fatal("jump to unknown code %08x from %08x", target, at);
    }
    fn();
}

void rt_call_guest(u32 addr)
{
    void (*fn)(void) = rt_lookup(addr);
    if (!fn) rt_fatal("rt_call_guest: no function at %08x", addr);
    cpu.r[R_ESP] -= 4;
    WR32(cpu.r[R_ESP], MAGIC_IRET + 0xff);
    fn();
}

/* heuristic backtrace: return addresses into the code object found on the guest stack */
void rt_backtrace(const char *tag)
{
    u32 sp = cpu.r[R_ESP];
    int n = 0;
    rt_log("  %s backtrace:", tag);
    for (u32 i = 0; i < 256 && n < 12; i++) {
        u32 v = RD32(sp + i * 4);
        if (v >= rt_code_lo && v < rt_code_hi && RD8(v - 5) == 0xe8) { rt_log(" %08x", v - 5); n++; }
    }
    rt_log("\n");
}

static int unimpl_count;
void rt_unimpl(u32 at, const char *what)
{
    if (unimpl_count++ < 200) rt_log("unimplemented instruction at %08x: %s\n", at, what);
}
void rt_bad_code(u32 at) { rt_fatal("execution reached undecodable code at %08x", at); }
void rt_fell_off(u32 at) { rt_fatal("fell off the end of a block at %08x", at); }
void rt_noreturn(u32 at) { rt_fatal("noreturn call returned at %08x", at); }
/* #DE: call the program's exception 0 handler (DPMI 0203h) with a DPMI
   exception frame, like DOS/4GW.  Terminator: Future Shock's handler (478274)
   zeroes eax and moves the frame's eip past the div - its lighting code divides
   by zero on purpose.  Resuming anywhere else is not supported. */
void rt_divide_error(u32 at, u32 len)
{
    extern u32 dpmi_exc_handler(int n);
    {   /* <ENV>DIVLOG=1: each faulting address, first 3 times (an engine setup that overflows) */
        static int on = -1; static u32 seen[64]; static int cnt[64], ns;
        if (on < 0) on = getenv(ENV("DIVLOG")) != NULL;
        if (on) {
            int i = 0;
            while (i < ns && seen[i] != at) i++;
            if (i == ns && ns < 64) { seen[ns] = at; cnt[ns++] = 0; }
            if (i < 64 && cnt[i]++ < 3) rt_log("divide error at %08x (eax %08x edx %08x)\n", at, cpu.r[R_EAX], cpu.r[R_EDX]);
        }
    }
    u32 h = dpmi_exc_handler(0);
    void (*fn)(void) = h ? rt_lookup(h) : NULL;
    if (!fn) rt_fatal("divide error at %08x", at);
    u32 sp0 = cpu.r[R_ESP], sp = sp0 - 0x20;
    WR32(sp + 0x00, MAGIC_IRET + 0xfb);     /* handler's retf -> back here */
    WR32(sp + 0x04, SEL_CODE);
    WR32(sp + 0x08, 0);                     /* error code */
    WR32(sp + 0x0c, at);                    /* faulting eip */
    WR32(sp + 0x10, SEL_CODE);
    WR32(sp + 0x14, 0x202);
    WR32(sp + 0x18, sp0);
    WR32(sp + 0x1c, SEL_DATA);
    cpu.r[R_ESP] = sp;
    fn();
    u32 eip = RD32(sp + 0x0c);
    cpu.r[R_ESP] = sp0;
    if (eip != at + len) rt_fatal("divide error handler resumed at %08x (div at %08x)", eip, at);
}

/* ---- x87 helpers ---- */
long double rt_fround(long double v)
{
    switch ((cpu.fcw >> 10) & 3) {
    case 0: return nearbyintl(v);
    case 1: return floorl(v);
    case 2: return ceill(v);
    default: return truncl(v);
    }
}

s64 rt_fist(long double v, int bits)
{
    long double r = rt_fround(v);
    long double lim = bits == 16 ? 32768.0L : bits == 32 ? 2147483648.0L : 9223372036854775808.0L;
    if (!(r >= -lim && r < lim)) return bits == 16 ? (s64)(s16)0x8000 : bits == 32 ? (s64)(s32)0x80000000 : INT64_MIN;
    return (s64)r;
}

void rt_fpu_save(u32 a)
{
    memset(MEM + a, 0, 108);
    WR16(a, cpu.fcw);
    WR16(a + 4, FPU_SW());
    for (int i = 0; i < 8; i++) WRF80(a + 28 + i * 10, ST(i));
    FPU_INIT();
}

void rt_fpu_restore(u32 a)
{
    cpu.fcw = RD16(a);
    u16 sw = RD16(a + 4);
    cpu.fsw = sw & ~0x3800;
    cpu.ftop = (sw >> 11) & 7;
    for (int i = 0; i < 8; i++) ST(i) = RDF80(a + 28 + i * 10);
}

/* ---- guest memory ---- */
static u32 watch_page, watch_lo, watch_hi, watch_left;
static int watch_rearm;
void rt_backtrace(const char *tag);

/* AO_WATCH=<hex addr>[,<hex len>[,<max hits>]]: log every write into that
   guest range: the page is made read-only, a write faults, is logged
   (host code address -> tools/hostsym.py), single-stepped, and the page is
   protected again (debugging) */
void rt_watch_arm(void)
{
    const char *e = getenv(ENV("WATCH"));
    if (!e) return;
    char *end;
    watch_lo = (u32)strtoul(e, &end, 16);
    u32 len = *end == ',' ? (u32)strtoul(end + 1, &end, 16) : 4;
    watch_left = *end == ',' ? (u32)strtoul(end + 1, NULL, 10) : 200;
    watch_hi = watch_lo + len;
    watch_page = watch_lo & ~0xfffu;
    DWORD old;
    VirtualProtect(MEM + watch_page, 0x1000, PAGE_READONLY, &old);
    rt_log("watch: armed on %08x-%08x\n", watch_lo, watch_hi);
}

/* <ENV>VGUARD=1 (debugging Mode X ports): every access to the A0000h window
   by code that does not go through the native plane store faults once per
   host code address and is logged (tools/hostsym.py maps it to a function) */
static int vguard_on, vguard_rearm;
void rt_vguard_arm(void)
{
    static int checked = -1;
    if (checked < 0) checked = getenv(ENV("VGUARD")) != NULL;
    if (!checked) return;
    DWORD old;
    VirtualProtect(MEM + 0xa0000, 0x10000, PAGE_NOACCESS, &old);
    vguard_on = 1;
}

static LONG WINAPI guest_fault(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && vguard_rearm) {
        DWORD old;
        vguard_rearm = 0;
        VirtualProtect(MEM + 0xa0000, 0x10000, PAGE_NOACCESS, &old);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && vguard_on) {
        ULONG_PTR addr = ep->ExceptionRecord->ExceptionInformation[1];
        if (addr >= (ULONG_PTR)MEM + 0xa0000 && addr < (ULONG_PTR)MEM + 0xb0000) {
            static ULONG_PTR seen[256];
            static int nseen;
            ULONG_PTR rip = ep->ContextRecord->Rip;
            int k = 0;
            for (; k < nseen; k++) if (seen[k] == rip) break;
            if (k == nseen && nseen < 256) {
                seen[nseen++] = rip;
                rt_log("vguard: %s %08x host %p base %p\n", ep->ExceptionRecord->ExceptionInformation[0] ? "write" : "read",
                       (u32)(addr - (ULONG_PTR)MEM), (void *)rip, (void *)GetModuleHandleA(NULL));
            }
            DWORD old;
            VirtualProtect(MEM + 0xa0000, 0x10000, PAGE_READWRITE, &old);
            vguard_rearm = 1;
            ep->ContextRecord->EFlags |= 0x100;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_SINGLE_STEP && watch_rearm) {
        DWORD old;
        watch_rearm = 0;
        if (watch_left) VirtualProtect(MEM + watch_page, 0x1000, PAGE_READONLY, &old);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR addr = ep->ExceptionRecord->ExceptionInformation[1];
        if (addr >= (ULONG_PTR)MEM && addr < (ULONG_PTR)MEM + GUEST_RESERVE) {
            u32 ga = (u32)(addr - (ULONG_PTR)MEM);
            if (watch_page && (ga & ~0xfffu) == watch_page) {
                DWORD old;
                VirtualProtect(MEM + watch_page, 0x1000, PAGE_READWRITE, &old);
                if (ga >= watch_lo && ga < watch_hi && watch_left) {
                    watch_left--;
                    rt_log("watch: write to %08x (now %08x) host %p base %p esp %08x\n", ga, RD32(ga & ~3u),
                           (void *)ep->ContextRecord->Rip, (void *)GetModuleHandleA(NULL), cpu.r[R_ESP]);
                    if (getenv(ENV("WATCH_BT"))) rt_backtrace("watch");   /* guest call sites (writes inside C library copies) */
                    {   /* a write inside a C library routine (memmove for rep movs): name the
                           first caller in our exe from the host stack (hostsym.py maps it) */
                        HMODULE me = GetModuleHandleA(NULL);
                        IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((u8 *)me + ((IMAGE_DOS_HEADER *)me)->e_lfanew);
                        ULONG_PTR lo = (ULONG_PTR)me, hi = lo + nt->OptionalHeader.SizeOfImage, rip = ep->ContextRecord->Rip;
                        if (rip < lo || rip >= hi) {
                            ULONG_PTR *sp = (ULONG_PTR *)ep->ContextRecord->Rsp;
                            for (int k = 0; k < 64; k++)
                                if (sp[k] >= lo && sp[k] < hi) { rt_log("  watch caller host %p base %p\n", (void *)sp[k], (void *)me); break; }
                        }
                    }
                }
                watch_rearm = 1;
                ep->ContextRecord->EFlags |= 0x100;   /* single-step the write, then protect again */
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            /* commit on demand: guest code may touch memory it never asked for */
            if (VirtualAlloc((void *)(addr & ~(ULONG_PTR)0xffff), 0x10000, MEM_COMMIT, PAGE_READWRITE)) {
                static int warned;
                if (warned++ < 20) rt_log("note: committed guest page at %08x on demand host %p base %p\n", ga,
                                          (void *)ep->ContextRecord->Rip, (void *)GetModuleHandleA(NULL));
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            rt_log("guest access fault at %08x\n", ga);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* every program starts on zeroed guest memory */
static void mem_reset(void)
{
    VirtualFree(MEM, GUEST_RESERVE, MEM_DECOMMIT);
    if (!VirtualAlloc(MEM, GUEST_COMMIT, MEM_COMMIT, PAGE_READWRITE)) rt_fatal("cannot commit guest memory");
    VirtualAlloc(MEM + 0xe0000000u, 0x400000, MEM_COMMIT, PAGE_READWRITE);   /* VESA frame buffer */
}

static void mem_init(void)
{
    MEM = VirtualAlloc(NULL, GUEST_RESERVE, MEM_RESERVE, PAGE_NOACCESS);
    if (!MEM) rt_fatal("cannot reserve guest address space");
    if (!VirtualAlloc(MEM, GUEST_COMMIT, MEM_COMMIT, PAGE_READWRITE)) rt_fatal("cannot commit guest memory");
    AddVectoredExceptionHandler(1, guest_fault);
    for (int i = 0; i < 256; i++) {
        int b = i, p = 1;
        while (b) { p ^= b & 1; b >>= 1; }
        rt_parity_tab[i] = (u8)p;
    }
}

/* ---- the programs (src/rt/modules.inc, generated from port.json) ----
   name, function tables, the file to load (relative to the game root:
   cd\X.EXE = the CD copy, hd\DIR\X.EXE = installed on the game's C:) and the
   path DOS sees (its drive and directory are where the program starts) */
typedef struct {
    const char *name;
    const FuncEnt *tab;
    const int *n;
    const WrapEnt *wrap;
    const char *load, *dospath;
    u32 reloc;   /* LE objects below 4 MB move up by this (port.json "reloc", default 4 MB) */
} Module;
#include "modules.inc"
const char *rt_module = "";
u32 rt_code_lo, rt_code_hi;
int rt_start_state = 1;
static const WrapEnt *cur_wrap;

/* the original of a wrapped function in the running program */
void (*rt_wrap_orig(const char *native, u32 *addr))(void)
{
    for (const WrapEnt *w = cur_wrap; w && w->orig; w++)
        if (!strcmp(w->native, native)) { if (addr) *addr = w->addr; return w->orig; }
    return NULL;
}

static jmp_buf exit_jb;
static int exit_code;

/* int 21h/4Ch ends the program: back to the launcher */
void rt_exit(int code)
{
    exit_code = code;
    longjmp(exit_jb, 1);
}

/* DOS process for the program's own startup code: PSP at 0x1000 with the
   command line, environment at 0x1200 ending in the program path */
static void setup_process(const char *dospath, const char *args)
{
    u32 psp = 0x1000, env = 0x1200;
    memset(MEM + psp, 0, 0x100);
    WR16(psp, 0x20cd);
    WR16(psp + 0x2c, SEL_ENV);
    size_t n = strlen(args);
    if (n > 126) n = 126;
    WR8(psp + 0x80, (u8)(n + 1));
    WR8(psp + 0x81, ' ');
    memcpy(MEM + psp + 0x82, args, n);
    WR8(psp + 0x82 + n, 0x0d);
    char envs[512];
    int o = 0;
    o += sprintf(envs + o, "PATH=C:\\") + 1;
    o += sprintf(envs + o, "COMSPEC=C:\\COMMAND.COM") + 1;
    o += sprintf(envs + o, "DOS4G=QUIET") + 1;
    o += sprintf(envs + o, "DOS4GPATH=.;..;") + 1;
    envs[o++] = 0;
    envs[o++] = 1;
    envs[o++] = 0;
    o += sprintf(envs + o, "%s", dospath) + 1;
    memcpy(MEM + env, envs, o);
}

/* run one program like the DOS extender would; returns its exit code */
int rt_run_program(const char *name, const char *args)
{
    const Module *m = NULL;
    for (size_t i = 0; i < sizeof modules / sizeof modules[0]; i++)
        if (!_stricmp(modules[i].name, name)) m = &modules[i];
    if (!m) rt_fatal("unknown program %s", name);
    rt_log("==== %s %s\n", m->name, args);
    rt_module = m->name;
    mem_reset();
    dpmi_init();
    dos_reset();
    game_program_start(m->name);
    rt_functab = m->tab;
    rt_nfuncs = *m->n;
    cur_wrap = m->wrap;
    char exep[700];
    snprintf(exep, sizeof exep, "%s\\%s", rt_root, m->load);
    LoadInfo li;
    if (!le_load(exep, &li, m->reloc))
        rt_fatal("Could not load %s\nRun the installer first (it needs your " GAME_TITLE " CD).", exep);
    rt_code_lo = li.obj_base[0];
    rt_code_hi = li.obj_base[0] + li.obj_size[0];
    rt_log("loaded %s: entry %08x stack %08x\n", m->name, li.entry, li.stack);
    jit_check_heads();
    setup_process(m->dospath, args);
    dos_set_start(m->dospath);
    memset(&cpu, 0, sizeof cpu);
    FPU_INIT();
    cpu.r[R_ESP] = li.stack;
    rt_load_seg(S_CS, SEL_CODE);
    rt_load_seg(S_DS, SEL_DATA);
    rt_load_seg(S_SS, SEL_DATA);
    rt_load_seg(S_FS, 0);
    rt_load_seg(S_GS, 0);
    rt_load_seg(S_ES, SEL_PSP);
    if (setjmp(exit_jb)) {
        rt_log("==== %s exit %d\n", m->name, exit_code);
        return exit_code;
    }
    rt_call_guest(li.entry);
    rt_log("%s returned from its entry point\n", m->name);
    return cpu.r[R_EAX] & 0xff;
}

/* DOS exec (int 21h 4B00) of another program of the port, nested inside the
 * running one, like DOS/4GW running a second client: Alien Trilogy spawns its
 * movie player DUKDOS.EXE between levels and carries on when it ends.  The
 * child sits at its own address (port.json "reloc", e.g. 0x3000000, below the
 * DPMI heap) so the parent's memory stays as it is.  Saved around the child:
 * registers, PSP/environment, function table, interrupt vectors and timer
 * rate, DOS drive/dirs/DTA (files the child leaves open are closed), mouse
 * event handler; DPMI blocks the child did not free are released.  Returns
 * the child's exit code, or -1 if the program is not part of the port. */
extern void *irq_save(void), irq_restore(void *);
extern void *dos_save(void), dos_restore(void *, int);
extern void *dpmi_save(void), dpmi_restore(void *);
extern void irq_reset(void);
extern void mouse_save(u32 *, int *), mouse_restore(u32, int);
int rt_exec_program(const char *name, const char *args)
{
    const Module *m = NULL;
    for (size_t i = 0; i < sizeof modules / sizeof modules[0]; i++)
        if (!_stricmp(modules[i].name, name)) m = &modules[i];
    if (!m || !_stricmp(m->name, rt_module)) return -1;
    {   /* the game may skip it (src/game: an option like "skip the intro movies") */
        extern int game_exec_allow(const char *name, const char *args) __attribute__((weak));
        if (game_exec_allow && !game_exec_allow(m->name, args)) { rt_log("==== exec %s %s skipped\n", m->name, args); return 0; }
    }
    {   /* the game may change the command line (Alien Trilogy: skippable start-up movies) */
        extern const char *game_exec_args(const char *name, const char *args) __attribute__((weak));
        if (game_exec_args) args = game_exec_args(m->name, args);
    }
    rt_log("==== exec %s %s (from %s)\n", m->name, args, rt_module);
    CPU *sc = malloc(sizeof *sc);
    *sc = cpu;
    u8 *psp = malloc(0x400);
    memcpy(psp, MEM + 0x1000, 0x400);
    const char *s_mod = rt_module;
    const FuncEnt *s_tab = rt_functab;
    int s_n = rt_nfuncs;
    const WrapEnt *s_wrap = cur_wrap;
    u32 s_lo = rt_code_lo, s_hi = rt_code_hi, s_tail = rt_tail_ret;
    jmp_buf s_jb;
    memcpy(s_jb, exit_jb, sizeof s_jb);
    void *irq = irq_save(), *dos = dos_save(), *dpmi = dpmi_save();
    u32 m_off; int m_mask;
    mouse_save(&m_off, &m_mask);

    int code = -1;
    char exep[700];
    snprintf(exep, sizeof exep, "%s\\%s", rt_root, m->load);
    LoadInfo li;
    if (le_load(exep, &li, m->reloc)) {
        rt_module = m->name;
        rt_functab = m->tab;
        rt_nfuncs = *m->n;
        cur_wrap = m->wrap;
        rt_code_lo = li.obj_base[0];
        rt_code_hi = li.obj_base[0] + li.obj_size[0];
        irq_reset();
        mouse_restore(0, 0);
        game_program_start(m->name);
        setup_process(m->dospath, args);
        dos_set_start(m->dospath);
        memset(&cpu, 0, sizeof cpu);
        FPU_INIT();
        cpu.r[R_ESP] = li.stack;
        rt_load_seg(S_CS, SEL_CODE);
        rt_load_seg(S_DS, SEL_DATA);
        rt_load_seg(S_SS, SEL_DATA);
        rt_load_seg(S_FS, 0);
        rt_load_seg(S_GS, 0);
        rt_load_seg(S_ES, SEL_PSP);
        if (setjmp(exit_jb)) code = exit_code;
        else { rt_call_guest(li.entry); code = cpu.r[R_EAX] & 0xff; }
    } else rt_log("exec: cannot load %s\n", exep);

    memcpy(exit_jb, s_jb, sizeof s_jb);
    rt_module = s_mod; rt_functab = s_tab; rt_nfuncs = s_n; cur_wrap = s_wrap;
    rt_code_lo = s_lo; rt_code_hi = s_hi; rt_tail_ret = s_tail;
    irq_restore(irq);
    dos_restore(dos, code < 0 ? 0 : code);
    dpmi_restore(dpmi);
    mouse_restore(m_off, m_mask);
    memcpy(MEM + 0x1000, psp, 0x400);
    free(psp);
    cpu = *sc;
    free(sc);
    { extern void game_exec_end(const char *) __attribute__((weak)); if (game_exec_end) game_exec_end(m->name); }
    rt_log("==== exec %s exit %d, back in %s\n", m->name, code, rt_module);
    return code;
}

int main(int argc, char **argv)
{
    char exe[600];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    char *s = strrchr(exe, '\\');
    if (s) *s = 0;
    snprintf(rt_root, sizeof rt_root, "%s\\game", exe);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--root") && i + 1 < argc) snprintf(rt_root, sizeof rt_root, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--state") && i + 1 < argc) rt_start_state = (int)strtol(argv[++i], NULL, 16);
    }
    char logp[700];
    snprintf(logp, sizeof logp, "%s\\" GAME_SHORT ".log", exe);
    {   /* <ENV>LOG=<file>: another log (two test runs at once, e.g. a network game) */
        const char *e = getenv(ENV("LOG"));
        if (e) snprintf(logp, sizeof logp, "%s", e);
    }
    rt_logf = fopen(logp, "w");
    rt_log(GAME_TITLE " - PC native runtime\nroot: %s\n", rt_root);
    if (getenv(ENV("HIDDEN"))) SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    {   /* your copy of the game -> game\ (src/game/import.c): the installer's step, or asked on the first start */
        int game_import(const char *from, const char *patch), import_have_game(void), import_ask(void);
        const char *from = NULL, *patch = NULL;
        for (int i = 1; i + 1 < argc; i++) {
            if (!strcmp(argv[i], "--import")) from = argv[++i];
            else if (!strcmp(argv[i], "--patch")) patch = argv[++i];
        }
        if (from) {
            int r = game_import(from, patch);
            if (rt_logf) fclose(rt_logf);
            return r;
        }
        if (!import_have_game()) {
            rt_log("no game files in %s\n", rt_root);
            if (getenv(ENV("HIDDEN")) || import_ask()) { if (rt_logf) fclose(rt_logf); return 1; }
        }
    }
    { extern void prof_start(void); prof_start(); }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0) rt_fatal("SDL: %s", SDL_GetError());
    mem_init();
    dpmi_init();
    dos_init(rt_root);
    settings_load(exe);
    video_init();
    game_main(rt_start_state);
    rt_log("game finished\n");
    SDL_Quit();
    return 0;
}

/* function tracing (tools/trace.txt); <ENV>TRACE_AT=ms,len: only that window */
static int trace_on(void)
{
    static int lo = -1, hi;
    if (lo < 0) {
        const char *e = getenv(ENV("TRACE_AT"));
        lo = e ? atoi(e) : 0;
        const char *c = e ? strchr(e, ',') : NULL;
        hi = c ? lo + atoi(c + 1) : 0x7fffffff;
    }
    u64 t = SDL_GetTicks64();
    return t >= (u64)lo && t < (u64)hi;
}

void rt_trace_enter(u32 f)
{
    if (!trace_on()) return;
    rt_log("> %08x ra=%08x eax=%08x edx=%08x ebx=%08x ecx=%08x esi=%08x edi=%08x [esp+4]=%08x [esp+8]=%08x\n", f,
           RD32(cpu.r[4]), cpu.r[0], cpu.r[2], cpu.r[3], cpu.r[1], cpu.r[6], cpu.r[7], RD32(cpu.r[4] + 4), RD32(cpu.r[4] + 8));
}

void rt_trace_leave(u32 f)
{
    if (!trace_on()) return;
    rt_log("< %08x eax=%08x edx=%08x\n", f, cpu.r[0], cpu.r[2]);
}
