/* The official 1.30 update, applied without DOS: Bethesda shipped it as
 * TFS130.EXE ("TFS-PATCH3 (3/29-96)"), a .RTPatch 3.10 EZPatch (Pocket Soft):
 * a DOS apply program with the patch data appended.  This reads that data
 * and rebuilds the same 18 files the DOS program writes into a v1.0 install
 * (checked byte for byte against it).
 *
 * The patch data (from file offset 0xEC79) holds one record per file step:
 * ... name[14] attr[2] new_size[4] dos_time[4] 10 bytes, then a compressed
 * stream (magic B59C).  ADD steps decompress to the new file; HISTORY and
 * MODIFY steps decompress to a command list run against the previous version
 * of the file.  The steps used by this patch are listed in steps[] below.
 *
 * Stream: bit stream read high bit first.  Header: 16 magic, 8 raw-literals
 * flag, 8 unused, 12 c, 12 a (tree rebuild periods), 4 window (8 = 8K).
 * Then tokens: 0 + literal / 1 + match (low distance bits raw, high bits and
 * length from adaptive Huffman trees; distance 0 ends the stream).  Copies
 * reach dist+1 bytes back; bytes before the start read as 0.  The trees are
 * adaptive with an escape symbol (new symbols follow it raw) and are rebuilt
 * from the symbol counts every c symbols; the tree code below keeps the
 * original's table layout in a 64K word space so its behaviour is the same.
 *
 * Commands (numbers: bit 7 sign, then a run of 1 bits from bit 6 down = count
 * of extra bytes, which follow low byte first; the first byte's remaining
 * bits are the top part): 01 end, 02 n (unused), 03 off len copy from the old
 * file, 04 gap off len (leave gap bytes for later, then copy), 05 fill the
 * gaps in order from the stream, then the rest up to the new size, 08 off len
 * add to a copy table, 09 i copy table[i], 0A gap i, 0D count {delta byte}
 * add byte to the file at a running position. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

/* ---------------- decompressor ---------------- */
static u8 M[0x10000];
static u16 W(u32 a) { a &= 0xffff; return (u16)(M[a] | M[(a + 1) & 0xffff] << 8); }
static void S(u32 a, u32 v) { a &= 0xffff; M[a] = (u8)v; M[(a + 1) & 0xffff] = (u8)(v >> 8); }
static void ADDW(u32 a, int d) { S(a, (u16)(W(a) + d)); }
static u16 sar16(u16 v) { return (u16)((v >> 1) | (v & 0x8000)); }

typedef struct { const u8 *d; size_t n, di; int ch; } Bits;
static u8 byte_at(const Bits *b, size_t i) { return i < b->n ? b->d[i] : 0; }
static u32 getbits(Bits *b, int n)
{
    u32 v = 0;
    while (n--) {
        v = v << 1 | ((byte_at(b, b->di) >> (b->ch - 1)) & 1);
        if (--b->ch == 0) { b->di++; b->ch = 8; }
    }
    return v;
}

static u32 tree_init(u32 t, u32 ax, u32 c, u32 a)
{
    S(t, c); S(t + 2, c); S(t + 0x1a, a); S(t + 0x1c, a); S(t + 0x24, c); S(t + 0x22, a);
    u32 bits = ax & 0xff, L = ax >> 8, dxx = 2u << bits;
    S(t + 6, bits); S(t + 4, L);
    u32 A = t + 0x28, B = A + 2 * L, P = B + 2 * L + 2, F = P + dxx + 4, T = F + dxx + 4;
    S(t + 0xc, A); S(t + 0x16, B); S(t + 0x14, P); S(t + 0x12, F); S(t + 0xe, T); S(t + 0x10, T);
    S(t + 8, 1); S(t + 0xa, 1);
    S(A, 2);
    for (u32 k = 1; k < L; k++) S(A + 2 * k, 0);
    S(B, P);
    for (u32 k = 1; k <= L; k++) S(B + 2 * k, P + 4);
    S(P, F + dxx);
    for (u32 k = 1; k < dxx / 2 + 2; k++) S(P + 2 * k, F + dxx + 2 * k);
    for (u32 k = 0; k < dxx / 2; k++) S(F + 2 * k, 0x8000);
    S(F + dxx, 0); S(F + dxx + 2, 0);
    S(t + 0x18, 1u << bits);
    for (u32 k = 0; k < 0x60; k++) S(T + 2 * k, 0);
    return T + 0xc0;
}

static void tables(u32 t, u32 bx)
{
    bx = (bx - W(t + 0x16)) & 0xffff;
    u32 di = (bx * 4 + W(t + 0xe)) & 0xffff, cx = bx >> 1;
    bx = (bx + W(t + 0xc)) & 0xffff;
    u32 ax = cx == 0 ? 1 : W(di - 8);
    cx = (W(t + 4) - cx) & 0xffff;
    if (!cx) return;
    ax = (ax << 1) & 0xffff;
    while (cx) {
        ax = (ax - W(bx)) & 0xffff;
        S(di, ax); S(di + 2, ax << 1); S(di + 4, ax << 2); S(di + 6, ax << 4);
        ax = (ax << 1) & 0xffff;
        bx += 2; di += 8; cx--;
    }
}

static u32 addsym(u32 t, u32 sym)
{
    u32 bx = (sym * 2 + W(t + 0x12)) & 0xffff;
    S(bx, 1);
    u32 si = (W(t + 8) * 2 + W(t + 0x14)) & 0xffff;
    S(si, bx);
    ADDW(t + 8, 1);
    if (W(t + 8) == 2) return W(t + 0x16);
    bx = W(t + 0xa);
    if (bx < W(t + 4)) {
        bx = ((bx - 1) * 2 + W(t + 0xc)) & 0xffff;
        ADDW(t + 0xa, 1);
    } else {
        bx = ((bx - 2) * 2 + W(t + 0xc)) & 0xffff;
        while (W(bx) == 0) bx -= 2;
    }
    u32 cx = ((bx - W(t + 0xc)) & 0xffff) >> 1;
    cx = (W(t + 4) - (cx + 1)) & 0xffff;
    ADDW(bx, -1);
    ADDW(bx + 2, 2);
    bx = (bx - W(t + 0xc) + W(t + 0x16)) & 0xffff;
    u32 ret = bx;
    bx += 4;
    ADDW(bx - 2, -2);
    do { ADDW(bx, 2); bx += 2; cx = (cx - 1) & 0xffff; } while (cx);
    return ret;
}

static void rebuild(u32 t)
{
    u32 bx, cx, si, ax, dx, di;
    S(t + 0x1e, (W(t + 4) - 1) * 2 + W(t + 0x16));
    S(t + 0x26, 0);
    bx = W(t + 0x14); cx = W(t + 8);
    si = (W(t + 0x1a) - 1) & 0xffff; S(t + 0x1a, si);
    ax = 0;
    do {
        di = W(bx); dx = W(di);
        if (si == 0) { dx >>= 1; S(di, dx); }
        if (ax < dx) ax = dx;
        bx += 2;
    } while (--cx);
    if (ax) {
        /* order the symbol list by count, highest bit first */
        u32 stack[64]; int sp = 0;
        dx = 0x8000;
        while (!(dx & ax)) dx = sar16((u16)dx);
        bx = W(t + 0x14); cx = W(t + 8);
    e087:
        stack[sp++] = cx;
        if (W(W(bx)) & dx) goto e0c3;
        cx = (cx - 1) & 0xffff;
        if (cx == 0) goto e0c3;
        si = bx + 2;
        for (;;) {
            if (W(W(si)) & dx) {
                u32 a = W(bx), b = W(si);
                S(si, a); S(bx, b);
                si -= 2;
                if (si == bx) goto e0c3;
                si += 2;
                stack[sp - 1] = (stack[sp - 1] - 1) & 0xffff;
                bx += 2;
            }
            si += 2;
            cx = (cx - 1) & 0xffff;
            if (cx == 0) break;
        }
        cx = stack[--sp];
        dx = sar16((u16)dx);
        if ((dx & 1) == 0) goto e087;
        goto lengths;
    e0c3:
        cx = stack[--sp];
        bx += 2; cx = (cx - 1) & 0xffff;
        if (cx) goto e087;
    }
lengths:
    for (;;) {
        int restart = 0;
        cx = W(t + 0xa);
        S(t + 0x20, (cx - 1) * 2 + W(t + 0x16));
        bx = W(t + 0x16);
        si = (W(t + 0xc) - bx) & 0xffff;
        for (;;) {
            if (W(bx + si) != 0) {
                u32 scx = cx, sbx = bx, ssi = si;
                if (W(bx + si) >= 3 && bx != W(t + 0x1e)) {
                    u32 dxp = W(bx + 2);
                    ax = W(W(W(bx)));
                    ax = (ax - W(W(dxp - 2))) & 0xffff;
                    ax = (ax - W(W(dxp - 4))) & 0xffff;
                    if (!(ax & 0x8000)) {
                        ADDW(t + 0x26, 1);
                        ADDW(bx + si - 2, 1);
                        ADDW(bx + si, -3);
                        ADDW(bx + si + 2, 2);
                        ADDW(bx, 2);
                        ADDW(bx + 2, -4);
                        if (bx == W(t + 0x20)) ADDW(t + 0xa, 1);
                        restart = 1; break;
                    }
                }
                if (cx > 2) {
                    int hit = 0;
                    cx -= 2;
                    ax = W(W(W(bx + 2) - 2));
                    bx += 4;
                    for (;;) {
                        u32 dxp = W(bx);
                        ax = (ax - W(W(W(bx)))) & 0xffff;
                        if (W(bx + si) >= 2 && ((ax & 0x8000) || ax < W(W(dxp + 2)))) { hit = 1; break; }
                        bx += 2;
                        if (--cx == 0) break;
                    }
                    if (hit) {
                        ADDW(t + 0x26, 1);
                        dx = (bx - 2) & 0xffff;
                        cx = scx; bx = sbx; si = ssi;
                        ADDW(bx + si, -1);
                        ADDW(bx + 2, -2);
                        bx += 2;
                        ADDW(bx + si, 2);
                        ADDW(bx + 2, 2);
                        while (bx != dx) { bx += 2; ADDW(bx + 2, 2); }
                        ADDW(bx + si, 1);
                        ADDW(bx + 2, 2);
                        ADDW(bx + si + 2, -2);
                        bx = W(t + 0x20);
                        if (W(bx + si) == 0) ADDW(t + 0xa, -1);
                        restart = 1; break;
                    }
                }
                cx = scx; bx = sbx; si = ssi;
            }
            bx += 2;
            cx = (cx - 1) & 0xffff;
            if (cx == 0) break;
        }
        if (!restart) break;
    }
    ax = W(t + 0x26);
    if (ax >= 0x10) { S(t + 2, W(t + 0x24)); S(t + 0x1c, W(t + 0x22)); }
    else if (ax < 8 && W(t + 0x1c) != 1) { S(t + 2, W(t + 2) << 1); S(t + 0x1c, W(t + 0x1c) >> 1); S(t + 0x1a, W(t + 0x1a) >> 1); }
    S(t, W(t + 2));
    if (W(t + 0x1a) == 0) S(t + 0x1a, W(t + 0x1c));
}

static u32 decode(u32 t, Bits *br)
{
    int n = br->ch, cl = n, ch = 0;
    u32 ax = byte_at(br, br->di) & ((1u << n) - 1);
    u32 bx = (u32)(n - 1) * 8 + W(t + 0xe);
    while (ax < W(bx)) {
        ax = (ax & 0xff) << 8 | byte_at(br, br->di + 1);
        br->di++; cl += 8; bx += 0x40;
    }
    bx -= 6; cl--;
    while (cl) {
        if (ax < W(bx)) break;
        ax >>= 1; bx -= 8; ch++; cl--;
    }
    bx += 6;
    ax = (ax - W(bx)) & 0xffff;
    ax = (ax << 1) & 0xffff;
    u32 idx = ((bx - W(t + 0xe)) & 0xffff) >> 2;
    bx = W(W(t + 0x16) + idx);
    bx = (bx + ax) & 0xffff;
    ax = ((W(bx) - W(t + 0x12)) & 0xffff) >> 1;
    br->ch = ch;
    if (ch == 0) { br->di++; br->ch = 8; }
    ADDW(ax * 2 + W(t + 0x12), 1);
    ADDW(t, -1);
    if (W(t) == 0) { rebuild(t); tables(t, W(t + 0x16)); }
    if (ax == W(t + 0x18)) {
        ax = getbits(br, W(t + 6));
        tables(t, addsym(t, ax));
    }
    return ax;
}

/* 0 = bad stream; *out malloc'd */
static int decompress(const u8 *d, size_t n, size_t pos, u8 **out, size_t *outn)
{
    Bits br = { d, n, pos, 8 };
    if (getbits(&br, 16) != 0xb59c) return 0;
    u32 e = getbits(&br, 8);
    getbits(&br, 8);
    u32 c = getbits(&br, 12), a = getbits(&br, 12), w = getbits(&br, 4);
    int lowbits = w == 8 ? 7 : 6;
    memset(M, 0, sizeof M);
    u32 t = 0x100, lit = 0, lenT, dstT;
    if (e != 1) { lit = t; t = tree_init(t, 0x1008, c, a); }
    lenT = t; t = tree_init(t, 0x0c06, c, a);
    dstT = t; tree_init(t, 0x0c06, c, a);
    size_t cap = 1 << 16, len = 0;
    u8 *o = malloc(cap);
    for (;;) {
        if (br.di >= n) { free(o); return 0; }
        if (len + 128 > cap) { cap *= 2; o = realloc(o, cap); }
        if (getbits(&br, 1)) {
            u32 low = getbits(&br, lowbits);
            u32 hi = decode(dstT, &br);
            u32 dist = (low | hi << lowbits) & 0xffff;
            if (dist == 0) break;
            u32 ln = decode(lenT, &br);
            for (u32 k = 0; k < ln; k++) {
                long src = (long)len - (long)dist - 1;
                o[len] = src >= 0 ? o[src] : 0;
                len++;
            }
        } else
            o[len++] = (u8)(e == 1 ? getbits(&br, 8) : decode(lit, &br));
    }
    *out = o; *outn = len;
    return 1;
}

/* ---------------- commands ---------------- */
typedef struct { const u8 *b; size_t n, i; int bad; } Cmd;
static u32 cmd_byte(Cmd *c) { if (c->i >= c->n) { c->bad = 1; return 0; } return c->b[c->i++]; }
static long cmd_num(Cmd *c)
{
    u32 b0 = cmd_byte(c), bit = 0x40, mask = 0x3f, v = 0;
    int n = 0;
    while (n < 4 && (b0 & bit)) { n++; bit >>= 1; mask >>= 1; }
    for (int k = 0; k < n; k++) v |= cmd_byte(c) << (8 * k);
    if (n < 4) v |= (b0 & mask) << (8 * n);
    return (b0 & 0x80) ? -(long)v : (long)v;
}

typedef struct { u32 pos, n; } Gap;
typedef struct { long off, n; } Tab;

/* 0 = failed; *out malloc'd (newsize bytes) */
static int apply_cmds(const u8 *old, size_t oldn, const u8 *cmds, size_t cmdn, u32 newsize, u8 **out)
{
    Cmd c = { cmds, cmdn, 0, 0 };
    u8 *o = calloc(1, newsize + 1);
    size_t len = 0;
    Gap *gaps = NULL; size_t ng = 0, capg = 0;
    Tab *tab = NULL; size_t nt = 0, capt = 0;
    int ok = 0;
#define COPY(off, cnt) do { long o_ = (off), n_ = (cnt); \
        if (o_ < 0 || n_ < 0 || (size_t)(o_ + n_) > oldn || len + n_ > newsize) goto done; \
        memcpy(o + len, old + o_, n_); len += n_; } while (0)
#define GAP(cnt) do { long n_ = (cnt); if (n_ < 0 || len + n_ > newsize) goto done; \
        if (ng == capg) { capg = capg ? capg * 2 : 256; gaps = realloc(gaps, capg * sizeof *gaps); } \
        gaps[ng].pos = (u32)len; gaps[ng].n = (u32)n_; ng++; len += n_; } while (0)
    for (;;) {
        u32 op = cmd_byte(&c);
        if (c.bad) goto done;
        if (op == 0x01) break;
        else if (op == 0x02) cmd_num(&c);
        else if (op == 0x03) { long off = cmd_num(&c); COPY(off, cmd_num(&c)); }
        else if (op == 0x04) { GAP(cmd_num(&c)); long off = cmd_num(&c); COPY(off, cmd_num(&c)); }
        else if (op == 0x05) {
            for (size_t k = 0; k < ng; k++) {
                if (c.i + gaps[k].n > c.n) goto done;
                memcpy(o + gaps[k].pos, c.b + c.i, gaps[k].n); c.i += gaps[k].n;
            }
            ng = 0;
            if (len < newsize) {
                size_t r = newsize - len;
                if (c.i + r > c.n) goto done;
                memcpy(o + len, c.b + c.i, r); c.i += r; len = newsize;
            }
        }
        else if (op == 0x08) {
            if (nt == capt) { capt = capt ? capt * 2 : 256; tab = realloc(tab, capt * sizeof *tab); }
            tab[nt].off = cmd_num(&c); tab[nt].n = cmd_num(&c); nt++;
        }
        else if (op == 0x09) { long i = cmd_num(&c); if (i < 0 || (size_t)i >= nt) goto done; COPY(tab[i].off, tab[i].n); }
        else if (op == 0x0a) { GAP(cmd_num(&c)); long i = cmd_num(&c); if (i < 0 || (size_t)i >= nt) goto done; COPY(tab[i].off, tab[i].n); }
        else if (op == 0x0d) {
            long cnt = cmd_num(&c), pos = 0;
            for (long k = 0; k < cnt; k++) {
                pos += cmd_num(&c);
                u32 b = cmd_byte(&c);
                if (pos < 0 || (size_t)pos >= newsize) goto done;
                o[pos] = (u8)(o[pos] + b);
            }
        }
        else goto done;                     /* a command this patch doesn't use */
        if (c.bad) goto done;
    }
    ok = len == newsize;
done:
#undef COPY
#undef GAP
    free(gaps); free(tab);
    if (!ok) { free(o); return 0; }
    *out = o;
    return 1;
}

/* ---------------- the TFS130.EXE steps ---------------- */
enum { ADD, DIFF };
static const struct { u32 pos; int kind; const char *file; } steps[] = {
    { 0x0ef3f, ADD, "READ.ME" }, { 0x0fb18, DIFF, "READ.ME" }, { 0x0fc9b, DIFF, "READ.ME" },
    { 0x0fd29, DIFF, "SHOCK.EXE" }, { 0x274dd, DIFF, "SHOCK.EXE" }, { 0x425c3, DIFF, "SHOCK.EXE" },
    { 0x5d5fd, ADD, "SHOCK.ICO" },
    { 0x5d80c, DIFF, "GAMEDATA\\FONT0000.FNT" }, { 0x5dab9, DIFF, "GAMEDATA\\FONT0000.FNT" }, { 0x5dc35, DIFF, "GAMEDATA\\FONT0000.FNT" },
    { 0x5dd60, DIFF, "GAMEDATA\\FONT0004.FNT" }, { 0x5dea9, DIFF, "GAMEDATA\\FONT0004.FNT" },
    { 0x5df7c, DIFF, "GAMEDATA\\FONT0007.FNT" }, { 0x5e1db, DIFF, "GAMEDATA\\FONT0007.FNT" },
    { 0x5e361, ADD, "GAMEDATA\\MDMDBRIF.BSA" }, { 0x6f0be, DIFF, "GAMEDATA\\MDMDBRIF.BSA" }, { 0x70bc2, DIFF, "GAMEDATA\\MDMDBRIF.BSA" },
    { 0x70e64, ADD, "LOADPATS.EXE" }, { 0x77c32, ADD, "PATCHES.INI" },
    { 0x77f08, DIFF, "SETUP.INI" }, { 0x77ffa, DIFF, "GAMEDATA\\FONT0001.FNT" },
    { 0x78133, ADD, "GAMEDATA\\MDMAIM2.IMG" }, { 0x7819a, ADD, "GAMEDATA\\MDMARRWD.IMG" }, { 0x781fb, ADD, "GAMEDATA\\MDMARRWU.IMG" },
    { 0x7825a, ADD, "GAMEDATA\\FONT0008.FNT" }, { 0x78ace, ADD, "GAMEDATA\\FONT0009.FNT" },
    { 0x7913f, ADD, "GAMEDATA\\FONT0010.FNT" }, { 0x7987d, ADD, "GAMEDATA\\FONT0011.FNT" },
};
/* the files the DOS program leaves (CRC-32) */
static const struct { const char *file; u32 crc, size; } result[] = {
    { "READ.ME", 0xe2c00cf1, 6216 }, { "SHOCK.EXE", 0xc8223d0f, 1579672 }, { "SHOCK.ICO", 0xcbbd5e06, 766 },
    { "GAMEDATA\\FONT0000.FNT", 0xec3cdaac, 8644 }, { "GAMEDATA\\FONT0004.FNT", 0x5291674c, 8644 },
    { "GAMEDATA\\FONT0007.FNT", 0x9f412ec9, 8644 }, { "GAMEDATA\\MDMDBRIF.BSA", 0x2795c2a5, 91978 },
    { "LOADPATS.EXE", 0x066c5e51, 49194 }, { "PATCHES.INI", 0xa10e7e50, 2131 }, { "SETUP.INI", 0x4d87a5b1, 3637 },
    { "GAMEDATA\\FONT0001.FNT", 0xfb056d05, 8644 }, { "GAMEDATA\\MDMAIM2.IMG", 0x7ad11368, 93 },
    { "GAMEDATA\\MDMARRWD.IMG", 0x52bcd489, 44 }, { "GAMEDATA\\MDMARRWU.IMG", 0x5305b084, 44 },
    { "GAMEDATA\\FONT0008.FNT", 0xa276365f, 8644 }, { "GAMEDATA\\FONT0009.FNT", 0xdaf9d842, 8644 },
    { "GAMEDATA\\FONT0010.FNT", 0xe663918e, 8644 }, { "GAMEDATA\\FONT0011.FNT", 0x82d9151e, 8644 },
};
#define NSTEP (sizeof steps / sizeof *steps)
#define NRES (sizeof result / sizeof *result)

extern u32 crc32_buf(const void *d, size_t n);
extern u8 *read_file(const char *path, size_t *n);
extern int write_file(const char *path, const void *data, size_t n);
extern void setup_log(const char *fmt, ...);

int tfs130_check(const u8 *d, size_t n) { return n == 499545 && crc32_buf(d, n) == 0xe3e79b22; }

/* apply TFS130.EXE (its bytes) to the v1.0 game folder hd: 0 = done */
int tfs130_apply(const u8 *d, size_t n, const char *hd)
{
    if (!tfs130_check(d, n)) { setup_log("the update file is not TFS130.EXE (1.30, 3/29/96)"); return 1; }
    u8 *cur[NRES] = { 0 };
    size_t curn[NRES] = { 0 };
    int r = 0;
    for (size_t s = 0; s < NSTEP && !r; s++) {
        size_t k = 0;
        while (k < NRES && strcmp(result[k].file, steps[s].file)) k++;
        u32 newsize = d[steps[s].pos - 18] | d[steps[s].pos - 17] << 8 | d[steps[s].pos - 16] << 16 | (u32)d[steps[s].pos - 15] << 24;
        u8 *data; size_t dn;
        if (!decompress(d, n, steps[s].pos, &data, &dn)) { setup_log("update: bad stream for %s", steps[s].file); r = 2; break; }
        if (steps[s].kind == ADD) {
            if (dn != newsize) { free(data); setup_log("update: %s has the wrong size", steps[s].file); r = 2; break; }
            free(cur[k]); cur[k] = data; curn[k] = dn;
            continue;
        }
        if (!cur[k]) {
            char p[MAX_PATH * 2];
            snprintf(p, sizeof p, "%s\\%s", hd, steps[s].file);
            cur[k] = read_file(p, &curn[k]);
            if (!cur[k]) { free(data); setup_log("update: %s is missing", p); r = 3; break; }
        }
        u8 *o;
        if (!apply_cmds(cur[k], curn[k], data, dn, newsize, &o)) {
            free(data); setup_log("update: %s is not the version the update expects (v1.0 from the CD)", steps[s].file); r = 4; break;
        }
        free(data); free(cur[k]); cur[k] = o; curn[k] = newsize;
    }
    for (size_t k = 0; k < NRES && !r; k++)
        if (!cur[k] || curn[k] != result[k].size || crc32_buf(cur[k], curn[k]) != result[k].crc) {
            setup_log("update: %s came out different from the official 1.30 file", result[k].file); r = 5;
        }
    for (size_t k = 0; k < NRES && !r; k++) {
        char p[MAX_PATH * 2];
        snprintf(p, sizeof p, "%s\\%s", hd, result[k].file);
        SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
        if (!write_file(p, cur[k], curn[k])) { setup_log("update: cannot write %s", p); r = 6; }
    }
    for (size_t k = 0; k < NRES; k++) free(cur[k]);
    if (!r) setup_log("update: 1.30 applied (%u files)", (unsigned)NRES);
    return r;
}
