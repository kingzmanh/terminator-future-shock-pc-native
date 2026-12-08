/* Your copy of the game -> the game folder.
 *
 * `tfshock.exe --import <copy> [--patch <update>]` (the installer's step) and
 * the first start without game files build <exe>\game from:
 *   - the game CD: a CloneCD (.ccd/.img), .iso, .cue/.bin or .nrg image, a
 *     drive or a folder with a copy of the disc.  The disc goes to game\cd
 *     (the game's D: drive) and its SHOCK folder - the full install, as the
 *     CD's installer copies it - to game\hd (C:\SHOCK).  The CD is v1.0; the
 *     port is built on v1.30, so the official update TFS130.EXE (or the zip
 *     it came in) is applied (rtpatch.c), the same files Bethesda's DOS patch
 *     program writes.
 *   - or a game folder that is already v1.30 (SHOCK.EXE 1,579,672 bytes),
 *     copied to game\hd as it is.
 * The game reads everything from game\hd; game\cd is only its D: drive. */
#include "rt.h"
#include "cdsrc.h"
#include "unzip.h"
#include "game.h"
#include <string.h>
#include <commdlg.h>

#define SIZE_V10  1347288u
#define SIZE_V130 1579672u

int tfs130_apply(const u8 *d, size_t n, const char *hd);
int tfs130_check(const u8 *d, size_t n);

void setup_log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    rt_log("import: %s\n", buf);
}

static u64 fsize(const char *p)
{
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &a)) return 0;
    return (u64)a.nFileSizeHigh << 32 | a.nFileSizeLow;
}

/* 1 = the game files are in place */
int import_have_game(void)
{
    char p[700];
    snprintf(p, sizeof p, "%s\\hd\\SHOCK.EXE", rt_root);
    if (fsize(p) != SIZE_V130) return 0;
    snprintf(p, sizeof p, "%s\\hd\\GAMEDATA\\MDMDBRIF.BSA", rt_root);
    return path_exists(p);
}

/* files copied from a CD stay read-only: make a folder writable again */
static void make_writable(const char *dir, int depth)
{
    char pat[MAX_PATH * 2];
    snprintf(pat, sizeof pat, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        char p[MAX_PATH * 2];
        snprintf(p, sizeof p, "%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 8) make_writable(p, depth + 1); }
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static int copy_tree(const char *src, const char *dst)
{
    CdSrc *c = cd_open(src);
    if (!c) return 0;
    int ok = cd_copy_all(c, dst, NULL);
    cd_close(c);
    return ok;
}

static int want_tfs130(const char *name, void *ud) { (void)ud; return !_stricmp(name, "TFS130.EXE"); }

/* the update: TFS130.EXE itself or a zip holding it */
static u8 *read_update(const char *patch, size_t *n)
{
    const char *ext = strrchr(patch, '.');
    if (!ext || _stricmp(ext, ".zip")) return read_file(patch, n);
    char tmp[MAX_PATH], dir[MAX_PATH * 2], f[MAX_PATH * 2];
    GetTempPathA(sizeof tmp, tmp);
    snprintf(dir, sizeof dir, "%stfshock_update_%lu", tmp, GetCurrentProcessId());
    make_dirs(dir);
    u8 *d = NULL;
    if (zip_extract(patch, dir, want_tfs130, NULL, NULL) > 0) {
        snprintf(f, sizeof f, "%s\\TFS130.EXE", dir);
        d = read_file(f, n);
    }
    delete_tree(dir);
    return d;
}

/* 0 = done, else a reason (logged): 2 not readable, 3 not this game,
   4 can't write, 5 copy failed, 7 the CD needs the update file, 8 the
   update file is not TFS130.EXE, 9 applying it failed, 10 unknown version */
int game_import(const char *from, const char *patch)
{
    char src[MAX_PATH * 2], hd[700], cd[700], p[800];
    snprintf(src, sizeof src, "%s", from);
    size_t n = strlen(src);
    while (n > 3 && (src[n - 1] == '\\' || src[n - 1] == '/')) src[--n] = 0;
    if (n == 2 && src[1] == ':') strcat(src, "\\");
    const char *base = strrchr(src, '\\');
    base = base ? base + 1 : src;
    if (!_stricmp(base, "SHOCK.EXE") && base > src) src[base - src - 1] = 0;   /* the program: its folder */
    snprintf(hd, sizeof hd, "%s\\hd", rt_root);
    snprintf(cd, sizeof cd, "%s\\cd", rt_root);
    rt_log("import: from %s%s%s\n", src, patch ? ", update " : "", patch ? patch : "");
    if (!make_dirs(hd) || !make_dirs(cd)) { rt_log("import: cannot create %s\n", rt_root); return 4; }
    make_writable(hd, 0);

    snprintf(p, sizeof p, "%s\\SHOCK.EXE", src);
    if (is_dir(src) && path_exists(p)) {
        /* an installed game folder */
        rt_log("import: copying the game folder %s\n", src);
        if (!copy_tree(src, hd)) return 5;
    } else {
        CdSrc *c = cd_open(src);
        if (!c) { rt_log("import: not a readable disc, image or folder\n"); return 2; }
        if (!cd_exists(c, "SHOCK\\SHOCK.EXE") || !cd_exists(c, "SHOCK\\GAMEDATA\\MDMDOBJS.BSA")) {
            rt_log("import: SHOCK\\SHOCK.EXE is missing - this is not the " GAME_TITLE " CD\n");
            cd_close(c);
            return 3;
        }
        rt_log("import: copying %s (%llu MB)\n", cd_describe(c), (unsigned long long)(cd_total_bytes(c) >> 20));
        int ok = cd_copy_all(c, cd, NULL);
        cd_close(c);
        if (!ok) { rt_log("import: copying the CD failed\n"); return 5; }
        make_writable(cd, 0);
        snprintf(p, sizeof p, "%s\\SHOCK", cd);
        if (!copy_tree(p, hd)) { rt_log("import: copying the game files failed\n"); return 5; }
    }
    make_writable(hd, 0);

    snprintf(p, sizeof p, "%s\\SHOCK.EXE", hd);
    u64 sz = fsize(p);
    if (sz == SIZE_V10) {
        if (!patch || !*patch) { rt_log("import: this is version 1.0 - the 1.30 update (TFS130.EXE) is needed\n"); return 7; }
        size_t un;
        u8 *u = read_update(patch, &un);
        if (!u || !tfs130_check(u, un)) { free(u); rt_log("import: %s is not the 1.30 update TFS130.EXE\n", patch); return 8; }
        int r = tfs130_apply(u, un, hd);
        free(u);
        if (r) return 9;
    } else if (sz != SIZE_V130) {
        rt_log("import: SHOCK.EXE has an unknown size (%llu)\n", (unsigned long long)sz);
        return 10;
    }
    /* what the game's own installer writes: a full install, run from its folder */
    snprintf(p, sizeof p, "%s\\INSTALL.DAT", hd);
    if (!path_exists(p)) {
        static const char dat[] = "sourcepath=.\r\nshock_installpath=.\r\nshock_installtype=shock_full\r\n";
        write_file(p, dat, sizeof dat - 1);
    }
    rt_log("import: done\n");
    return import_have_game() ? 0 : 10;
}

static int pick(char *f, size_t fn, const char *filter, const char *title)
{
    f[0] = 0;
    OPENFILENAMEA o = { sizeof o };
    o.lpstrFilter = filter;
    o.lpstrFile = f;
    o.nMaxFile = (DWORD)fn;
    o.lpstrTitle = title;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    return GetOpenFileNameA(&o);
}

#define COPY_FILTER "Terminator: Future Shock CD or game (*.ccd, *.img, *.iso, *.cue, *.bin, *.nrg, SHOCK.EXE)\0*.ccd;*.img;*.iso;*.cue;*.bin;*.nrg;SHOCK.EXE\0All files\0*.*\0"
#define PATCH_FILTER "The 1.30 update (TFS130.EXE or its .zip)\0TFS130.EXE;*.zip\0All files\0*.*\0"

/* first start without the game files: ask for the copy (0 = go on) */
int import_ask(void)
{
    for (;;) {
        if (MessageBoxA(NULL, GAME_TITLE " needs your copy of the game.\n\n"
                        "Pick the CD image (.ccd, .img, .iso, .cue, .bin or .nrg), or SHOCK.EXE in a game folder.\n"
                        "The CD is version 1.0; you will then be asked for Bethesda's 1.30 update (TFS130.EXE).",
                        GAME_TITLE, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return 1;
        char f[MAX_PATH * 2], u[MAX_PATH * 2] = "";
        if (!pick(f, sizeof f, COPY_FILTER, "Your " GAME_TITLE " CD or game")) return 1;
        HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
        int r = game_import(f, NULL);
        SetCursor(old);
        while (r == 7 || r == 8 || r == 9) {
            if (MessageBoxA(NULL, r == 7 ? "This is the 1.0 CD. Now pick the official 1.30 update: TFS130.EXE, or the .zip it came in."
                                         : r == 8 ? "That is not the 1.30 update (TFS130.EXE, 3/29/96). Pick TFS130.EXE or the .zip it came in."
                                                  : "The 1.30 update could not be applied to these files (see tfshock.log).",
                            GAME_TITLE, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return 1;
            if (!pick(u, sizeof u, PATCH_FILTER, "The 1.30 update")) return 1;
            old = SetCursor(LoadCursor(NULL, IDC_WAIT));
            r = game_import(f, u);
            SetCursor(old);
        }
        if (!r) return 0;
        MessageBoxA(NULL, r == 3 ? "That is not the " GAME_TITLE " CD." : "The game could not be copied from there (see tfshock.log).",
                    GAME_TITLE, MB_ICONERROR);
    }
}
