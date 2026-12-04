/* host.c — implements host.h on the real C library (and POSIX/Win32 dirs). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>
#include "host.h"

#if defined(_WIN32)
#include <windows.h>
#include <direct.h>
#include <malloc.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#endif

/* values this file writes through pointers into the caller's memory: on the
 * Xbox 360 the callers live in the little-endian world (xbox360/tools/
 * leswap.py), so they are stored little-endian there */
static void out_int(void *p, unsigned int v)
{
#if defined(__XBOX360__)
    unsigned char *b = (unsigned char *)p;
    b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); b[2] = (unsigned char)(v >> 16); b[3] = (unsigned char)(v >> 24);
#else
    *(unsigned int *)p = v;
#endif
}

/* strtol / strtoul whose end pointer goes back into the caller's memory */
long host_strtol(const char *s, char **end, int base)
{
    char *e;
    long v = strtol(s, &e, base);
    if (end) out_int(end, (unsigned int)(unsigned long)e);
    return v;
}
unsigned long host_strtoul(const char *s, char **end, int base)
{
    char *e;
    unsigned long v = strtoul(s, &e, base);
    if (end) out_int(end, (unsigned int)(unsigned long)e);
    return v;
}

/* malloc with a size header so HeapSize/GlobalSize work */
typedef struct { unsigned int size, magic; } Hdr;
#define HMAGIC 0x48454150u

void *host_malloc(unsigned int n)
{
    Hdr *h = (Hdr *)malloc(sizeof(Hdr) + (n ? n : 1));
    if (!h) return NULL;
    h->size = n;
    h->magic = HMAGIC;
    return h + 1;
}

void *host_calloc(unsigned int n, unsigned int sz)
{
    void *p = host_malloc(n * sz);
    if (p) memset(p, 0, n * sz);
    return p;
}

void host_free(void *p)
{
    Hdr *h;
    if (!p) return;
    h = (Hdr *)p - 1;
    if (h->magic != HMAGIC) return;   /* not ours: leak rather than corrupt */
    h->magic = 0;
    free(h);
}

unsigned int host_msize(void *p)
{
    Hdr *h;
    if (!p) return 0;
    h = (Hdr *)p - 1;
    return h->magic == HMAGIC ? h->size : 0;
}

void *host_realloc(void *p, unsigned int n)
{
    void *q;
    unsigned int old;
    if (!p) return host_malloc(n);
    old = host_msize(p);
    q = host_malloc(n);
    if (!q) return NULL;
    memcpy(q, p, old < n ? old : n);
    host_free(p);
    return q;
}

int host_snprintf(char *buf, unsigned int n, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int host_vsprintf_va(char *buf, const char *fmt, void *ap)
{
    return vsprintf(buf, fmt, *(va_list *)ap);
}

unsigned int host_strlen(const char *s) { return (unsigned int)strlen(s); }
int host_stricmp(const char *a, const char *b)
{
    while (*a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}
int host_strnicmp(const char *a, const char *b, unsigned int n)
{
    while (n && *a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; n--; }
    return n ? tolower((unsigned char)*a) - tolower((unsigned char)*b) : 0;
}
char *host_strcpy(char *d, const char *s) { return strcpy(d, s); }
char *host_strncpy(char *d, const char *s, unsigned int n) { return strncpy(d, s, n); }
char *host_strcat(char *d, const char *s) { return strcat(d, s); }
char *host_strchr(const char *s, int c) { return strchr(s, c); }
char *host_strrchr(const char *s, int c) { return strrchr(s, c); }
int host_strcmp(const char *a, const char *b) { return strcmp(a, b); }
int host_memcmp(const void *a, const void *b, unsigned int n) { return memcmp(a, b, n); }
void *host_memmove(void *d, const void *s, unsigned int n) { return memmove(d, s, n); }
int host_atoi(const char *s) { return atoi(s); }
const char *host_strstr_i(const char *h, const char *n)
{
    size_t ln = strlen(n);
    for (; *h; h++) if (host_strnicmp(h, n, (unsigned)ln) == 0) return h;
    return NULL;
}

#if defined(__XBOX360__)
/* the 360's kernel wants back slashes (game:\Resource\...) */
static const char *native_path(const char *p, char *buf, unsigned int n)
{
    unsigned int i;
    for (i = 0; p[i] && i < n - 1; i++) buf[i] = p[i] == '/' ? '\\' : p[i];
    buf[i] = 0;
    return buf;
}
#define NATIVE(p) native_path(p, _np, sizeof _np)
#define NP_BUF char _np[512]
#else
#define NATIVE(p) (p)
#define NP_BUF
#endif

#if defined(__XBOX360__)
/* The 360's C runtime reads through stdio in small blocks (a 7 MB MP3 took
 * many seconds, so the music started late): files here are plain
 * descriptors, and each read is one kernel read of the size asked for. */
#include <fcntl.h>
typedef struct { int fd; } HFile;
void *host_fopen(const char *path, const char *mode)
{
    NP_BUF;
    int fl = O_RDONLY, fd;
    HFile *h;
    if (strchr(mode, 'w')) fl = O_WRONLY | O_CREAT | O_TRUNC;
    else if (strchr(mode, 'a')) fl = O_WRONLY | O_CREAT | O_APPEND;
    if (strchr(mode, '+')) fl = (fl & ~(O_RDONLY | O_WRONLY)) | O_RDWR;
#ifdef O_BINARY
    fl |= O_BINARY;
#endif
    fd = open(NATIVE(path), fl, 0666);
    if (fd < 0) return NULL;
    h = (HFile *)malloc(sizeof *h);
    if (!h) { close(fd); return NULL; }
    h->fd = fd;
    return h;
}
int host_fread(void *f, void *buf, unsigned int n)
{
    unsigned int done = 0;
    while (done < n) {
        int r = (int)read(((HFile *)f)->fd, (char *)buf + done, n - done);
        if (r <= 0) break;
        done += (unsigned int)r;
    }
    return (int)done;
}
int host_fwrite(void *f, const void *buf, unsigned int n) { return (int)write(((HFile *)f)->fd, buf, n); }
int host_fseek(void *f, int off, int whence) { return lseek(((HFile *)f)->fd, off, whence) < 0 ? -1 : 0; }
int host_ftell(void *f) { return (int)lseek(((HFile *)f)->fd, 0, SEEK_CUR); }
void host_fclose(void *f) { close(((HFile *)f)->fd); free(f); }
#else
void *host_fopen(const char *path, const char *mode) { NP_BUF; return fopen(NATIVE(path), mode); }
int host_fread(void *f, void *buf, unsigned int n) { return (int)fread(buf, 1, n, (FILE *)f); }
int host_fwrite(void *f, const void *buf, unsigned int n) { return (int)fwrite(buf, 1, n, (FILE *)f); }
int host_fseek(void *f, int off, int whence) { return fseek((FILE *)f, off, whence); }
int host_ftell(void *f) { return (int)ftell((FILE *)f); }
void host_fclose(void *f) { fclose((FILE *)f); }
#endif

/* a whole file in one buffer (malloc; NULL if missing) */
void *host_read_all(const char *path, unsigned int *len)
{
    void *f = host_fopen(path, "rb");
    unsigned char *buf;
    int n;
    if (!f) return NULL;
#if !defined(__XBOX360__)
    setvbuf((FILE *)f, NULL, _IONBF, 0);   /* one big read straight from the file (the Vita: no 1 KB steps) */
#endif
    host_fseek(f, 0, SEEK_END);
    n = host_ftell(f);
    host_fseek(f, 0, SEEK_SET);
    buf = n > 0 ? (unsigned char *)malloc((size_t)n) : NULL;
    if (buf && host_fread(f, buf, (unsigned int)n) != n) { free(buf); buf = NULL; }
    host_fclose(f);
    out_int(len, n > 0 ? (unsigned int)n : 0);
    return buf;
}
int host_fexists(const char *path) { NP_BUF; FILE *f = fopen(NATIVE(path), "rb"); if (f) { fclose(f); return 1; } return 0; }

#if defined(_WIN32)
int host_mkdir(const char *path) { return _mkdir(path); }
#else
int host_mkdir(const char *path) { NP_BUF; return mkdir(NATIVE(path), 0777); }
#endif
int host_remove(const char *path) { NP_BUF; return remove(NATIVE(path)); }

#if defined(_WIN32)
typedef struct { HANDLE h; WIN32_FIND_DATAA fd; int first; } WDir;
void *host_opendir(const char *dir)
{
    char pat[600];
    WDir *d = (WDir *)calloc(1, sizeof *d);
    snprintf(pat, sizeof pat, "%s/*", dir);
    d->h = FindFirstFileA(pat, &d->fd);
    if (d->h == INVALID_HANDLE_VALUE) { free(d); return NULL; }
    d->first = 1;
    return d;
}
int host_readdir(void *dv, char *name, unsigned int namesz, int *isdir, unsigned int *size)
{
    WDir *d = (WDir *)dv;
    if (!d->first && !FindNextFileA(d->h, &d->fd)) return 0;
    d->first = 0;
    snprintf(name, namesz, "%s", d->fd.cFileName);
    *isdir = (d->fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    *size = d->fd.nFileSizeLow;
    return 1;
}
void host_closedir(void *dv) { WDir *d = (WDir *)dv; FindClose(d->h); free(d); }
#else
typedef struct { DIR *d; char path[512]; } PDir;
void *host_opendir(const char *dir)
{
    PDir *p;
    NP_BUF;
    DIR *d = opendir(NATIVE(dir));
    if (!d) return NULL;
    p = (PDir *)calloc(1, sizeof *p);
    p->d = d;
    snprintf(p->path, sizeof p->path, "%s", dir);
    return p;
}
int host_readdir(void *dv, char *name, unsigned int namesz, int *isdir, unsigned int *size)
{
    PDir *p = (PDir *)dv;
    struct dirent *e = readdir(p->d);
    struct stat st;
    char full[1024];
    NP_BUF;
    if (!e) return 0;
    snprintf(name, namesz, "%s", e->d_name);
    snprintf(full, sizeof full, "%s/%s", p->path, e->d_name);
    if (stat(NATIVE(full), &st) == 0) { out_int(isdir, S_ISDIR(st.st_mode) ? 1 : 0); out_int(size, (unsigned int)st.st_size); }
    else { out_int(isdir, 0); out_int(size, 0); }
    return 1;
}
void host_closedir(void *dv) { PDir *p = (PDir *)dv; closedir(p->d); free(p); }
#endif

void host_localtime(HostTime *t)
{
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    out_int(&t->year, tm->tm_year + 1900); out_int(&t->month, tm->tm_mon + 1); out_int(&t->wday, tm->tm_wday);
    out_int(&t->day, tm->tm_mday); out_int(&t->hour, tm->tm_hour); out_int(&t->min, tm->tm_min);
    out_int(&t->sec, tm->tm_sec); out_int(&t->ms, 0);
}

void host_exit(int code) { exit(code); }

/* one lock for the log: several threads write it (the game, the heartbeat,
 * the music loader) and the 360's C runtime does not lock its FILEs */
#if defined(_MSC_VER)
#include <intrin.h>
static volatile long s_loglock;
void host_log_lock(void) { while (_InterlockedExchange(&s_loglock, 1)) Sleep(0); }
void host_log_unlock(void) { _InterlockedExchange(&s_loglock, 0); }
#else
static volatile int s_loglock;
void host_log_lock(void) { while (__atomic_exchange_n(&s_loglock, 1, __ATOMIC_ACQUIRE)) { } }
void host_log_unlock(void) { __atomic_store_n(&s_loglock, 0, __ATOMIC_RELEASE); }
#endif
int getenv_flag(const char *name) { const char *v = getenv(name); return v && *v && *v != '0'; }
