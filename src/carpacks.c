/*
 * VODKA-CarPacks: car packs (cars\<pack>\patches.txt) for a stock VODKA,
 * as a mod in its mods\ folder. No change to vodka.exe.
 *
 * The manifest format and the matching are VIda LARP 1.3's LARP_RPF_PATCH
 * (Zelbrad, GPL-3.0, github.com/Zelbrad/VIda-R34), the same as VIctory's /
 * Vertex's built-in loader. This file is GPL-3.0-or-later.
 *
 * How it works:
 *  - VODKA loads this DLL before it maps the game. A worker thread waits for
 *    the game image (larp-image-*.dll) and for its imports to be bound.
 *  - It calls VODKA's DStorageGetFactory through the game's own import slot,
 *    makes one queue of its own to find the queue method table that every
 *    queue shares, and replaces its EnqueueRequest slot with ours. Then it
 *    closes that queue.
 *  - Our EnqueueRequest: a file read whose (offset, size) and archive name a
 *    manifest lists is rewritten into a read from memory (the replacement
 *    file's bytes, uncompressed) and passed on. Everything else is passed on
 *    as it came. The archives on disk are never touched.
 *
 * Matching, as VIda: a read at that offset producing that many bytes (a plain
 * read's source size, a compressed read's destination size) of a file whose
 * name ends with the manifest's archive suffix.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CARPACKS_VERSION "1.0.0"

/* ---- VODKA's DirectStorage emulation (crates/larp-hle/src/modules/dstorage.rs) ---- */

#define OPT_ZLIB 1ull
#define OPT_BCPACK (0xfull << 1)
#define OPT_MEMORY_SOURCE (1ull << 22)

/* A read request as the title builds it, 0x48 bytes. */
typedef struct Request {
    uint64_t options;
    void *destination;
    uint64_t page_offset;
    uint32_t destination_size;
    uint32_t pad0;
    const void *source; /* VODKA's file object, or with OPT_MEMORY_SOURCE an address */
    uint64_t offset;
    uint32_t source_size;
    uint32_t intermediate_size;
    uint64_t tag;
    const char *name;
} Request;

typedef struct QueueDesc {
    uint64_t source_type;
    uint16_t capacity;
    int8_t priority;
    const char *name;
    uint64_t unknown;
} QueueDesc;

typedef long(__stdcall *GetFactoryFn)(const GUID *, void **);
typedef long(__stdcall *CreateQueueFn)(void *, const QueueDesc *, const GUID *, void **);
typedef void(__stdcall *EnqueueFn)(void *, const Request *);
typedef void(__stdcall *QueueFn)(void *);

static const GUID FACTORY_IID = {0x62959d11, 0xd45f, 0x4884, {0xa0, 0xa3, 0xf7, 0x86, 0x2e, 0xa2, 0x43, 0xae}};

#define FACTORY_SLOT_CREATE_QUEUE 10 /* 0x50 */
#define QUEUE_SLOT_RELEASE 2         /* 0x10 */
#define QUEUE_SLOT_ENQUEUE 3         /* 0x18 */
#define QUEUE_SLOT_CLOSE 8           /* 0x40 */

/* VODKA's file objects: Instance<File> { Object { vtable, &str }, refs, File }.
 * File's field order is the compiler's, so the handle's place is found once,
 * by looking for a handle to the archive a manifest names. */
#define FILE_SCAN_FROM 0x18
#define FILE_SCAN_TO 0xa0

/* ---- log ---- */

static HMODULE g_self;
static CRITICAL_SECTION g_log_lock;
static wchar_t g_log_path[MAX_PATH];

static void say(const char *fmt, ...) {
    char line[1024];
    SYSTEMTIME t;
    va_list args;
    int n;
    FILE *f;
    GetLocalTime(&t);
    n = _snprintf_s(line, sizeof line, _TRUNCATE, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    if (n < 0) n = 0;
    va_start(args, fmt);
    _vsnprintf_s(line + n, sizeof line - n, _TRUNCATE, fmt, args);
    va_end(args);
    EnterCriticalSection(&g_log_lock);
    if (_wfopen_s(&f, g_log_path, L"a") == 0 && f) {
        fputs(line, f);
        fputs("\n", f);
        fclose(f);
    }
    LeaveCriticalSection(&g_log_lock);
}

/* ---- manifests ---- */

typedef struct Entry {
    uint64_t offset;
    uint32_t size;
    char suffix[128];       /* lower case, backslashes */
    wchar_t path[MAX_PATH]; /* the replacement */
    void *volatile bytes;   /* loaded on first use, kept */
    volatile LONG failed;
} Entry;

static Entry *g_entries;
static size_t g_count, g_cap;

static void lower_slashes(char *s) {
    for (; *s; s++) {
        if (*s == '/') *s = '\\';
        else if (*s >= 'A' && *s <= 'Z') *s = (char)(*s - 'A' + 'a');
    }
}

static char *trim(char *s) {
    char *e;
    while (*s == ' ' || *s == '\r' || *s == '\n') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static int add_line(char *line, const wchar_t *dir) {
    char *parts[4];
    char *ctx = NULL, *p, *rest = line;
    int i;
    Entry e;
    wchar_t wfile[MAX_PATH];
    line = trim(line);
    if (!*line || *line == '#') return 0;
    rest = line;
    for (i = 0; i < 4; i++) {
        p = strchr(rest, '\t');
        if (i < 3) {
            if (!p) return 0;
            *p = 0;
        }
        parts[i] = trim(rest);
        rest = p ? p + 1 : rest + strlen(rest);
    }
    (void)ctx;
    memset(&e, 0, sizeof e);
    if (!*parts[0] || strlen(parts[0]) >= sizeof e.suffix) return 0;
    strcpy_s(e.suffix, sizeof e.suffix, parts[0]);
    lower_slashes(e.suffix);
    p = parts[1];
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    e.offset = _strtoui64(p, &rest, 16);
    if (rest == p || *rest) return 0;
    e.size = (uint32_t)strtoul(parts[2], &rest, 10);
    if (rest == parts[2] || *rest || !e.size) return 0;
    if (!MultiByteToWideChar(CP_UTF8, 0, parts[3], -1, wfile, MAX_PATH)) return 0;
    if ((wfile[0] && wfile[1] == L':') || (wfile[0] == L'\\' && wfile[1] == L'\\'))
        wcscpy_s(e.path, MAX_PATH, wfile);
    else if (swprintf_s(e.path, MAX_PATH, L"%s\\%s", dir, wfile) < 0)
        return 0;
    if (g_count == g_cap) {
        size_t cap = g_cap ? g_cap * 2 : 256;
        Entry *grown = (Entry *)realloc(g_entries, cap * sizeof(Entry));
        if (!grown) return 0;
        g_entries = grown;
        g_cap = cap;
    }
    g_entries[g_count++] = e;
    return 1;
}

static int by_offset(const void *a, const void *b) {
    const Entry *x = (const Entry *)a, *y = (const Entry *)b;
    if (x->offset != y->offset) return x->offset < y->offset ? -1 : 1;
    return x->size < y->size ? -1 : x->size > y->size;
}

static void load_manifests(void) {
    wchar_t exe[MAX_PATH], cars[MAX_PATH], pattern[MAX_PATH], dir[MAX_PATH], manifest[MAX_PATH];
    wchar_t *slash;
    WIN32_FIND_DATAW fd;
    HANDLE find;
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    slash = wcsrchr(exe, L'\\');
    if (slash) *slash = 0;
    swprintf_s(cars, MAX_PATH, L"%s\\cars", exe);
    swprintf_s(pattern, MAX_PATH, L"%s\\*", cars);
    find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) {
        say("no cars folder beside the exe (%ls); nothing to do", cars);
        return;
    }
    do {
        FILE *f;
        char line[2048];
        size_t before = g_count;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == L'.' || fd.cFileName[0] == L'_' || fd.cFileName[0] == L'-') continue;
        swprintf_s(dir, MAX_PATH, L"%s\\%s", cars, fd.cFileName);
        swprintf_s(manifest, MAX_PATH, L"%s\\patches.txt", dir);
        if (_wfopen_s(&f, manifest, L"rb") != 0 || !f) continue;
        while (fgets(line, sizeof line, f)) add_line(line, dir);
        fclose(f);
        say("pack %ls: %u reads replaced", fd.cFileName, (unsigned)(g_count - before));
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    if (g_count) qsort(g_entries, g_count, sizeof(Entry), by_offset);
}

/* First entry with this offset, or NULL. */
static Entry *find_offset(uint64_t offset) {
    size_t lo = 0, hi = g_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_entries[mid].offset < offset) lo = mid + 1;
        else hi = mid;
    }
    return lo < g_count && g_entries[lo].offset == offset ? &g_entries[lo] : NULL;
}

static int ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && memcmp(s + a - b, suffix, b) == 0;
}

/* ---- which archive a file object reads ---- */

static volatile LONG g_handle_at = -1; /* offset of the handle in VODKA's file object */
static SRWLOCK g_names_lock = SRWLOCK_INIT;
typedef struct Name {
    const void *object;
    HANDLE handle;
    char name[MAX_PATH * 3];
} Name;
static Name g_names[256];
static size_t g_name_count;

static int handle_name(HANDLE h, char *out, size_t cap) {
    wchar_t wide[MAX_PATH * 2];
    DWORD n;
    if (!h || ((uintptr_t)h & 3) || (uintptr_t)h > 0x10000000) return 0;
    if (GetFileType(h) != FILE_TYPE_DISK) return 0;
    n = GetFinalPathNameByHandleW(h, wide, MAX_PATH * 2, FILE_NAME_NORMALIZED);
    if (!n || n >= MAX_PATH * 2) return 0;
    if (!WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL)) return 0;
    lower_slashes(out);
    return 1;
}

static HANDLE handle_at(const void *object, LONG at) {
    HANDLE h = NULL;
    __try {
        h = *(HANDLE const *)((const char *)object + at);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        h = NULL;
    }
    return h;
}

/* The file object's archive name (lower case) if it ends with `suffix`. */
static const char *archive_of(const void *object, const char *suffix) {
    LONG at = g_handle_at;
    HANDLE h;
    size_t i;
    char name[MAX_PATH * 3];
    if (at < 0) {
        /* Not known yet: find the handle that names an archive a manifest lists. */
        LONG o;
        for (o = FILE_SCAN_FROM; o < FILE_SCAN_TO; o += 8) {
            h = handle_at(object, o);
            if (handle_name(h, name, sizeof name) && ends_with(name, suffix)) {
                InterlockedCompareExchange(&g_handle_at, o, -1);
                say("file objects: handle found at +0x%lx (%s)", o, name);
                break;
            }
        }
        at = g_handle_at;
        if (at < 0) return NULL;
    }
    h = handle_at(object, at);
    AcquireSRWLockShared(&g_names_lock);
    for (i = 0; i < g_name_count; i++) {
        if (g_names[i].object == object && g_names[i].handle == h) {
            const char *n = g_names[i].name;
            ReleaseSRWLockShared(&g_names_lock);
            return ends_with(n, suffix) ? n : NULL;
        }
    }
    ReleaseSRWLockShared(&g_names_lock);
    if (!handle_name(h, name, sizeof name)) return NULL;
    AcquireSRWLockExclusive(&g_names_lock);
    i = g_name_count < 256 ? g_name_count++ : (size_t)(((uintptr_t)object >> 4) & 255);
    g_names[i].object = object;
    g_names[i].handle = h;
    strcpy_s(g_names[i].name, sizeof g_names[i].name, name);
    ReleaseSRWLockExclusive(&g_names_lock);
    return ends_with(g_names[i].name, suffix) ? g_names[i].name : NULL;
}

/* ---- replacement bytes ---- */

static void *bytes_of(Entry *e) {
    void *bytes = e->bytes;
    HANDLE f;
    LARGE_INTEGER len;
    DWORD got = 0;
    if (bytes) return bytes;
    if (e->failed) return NULL;
    f = CreateFileW(e->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        if (!InterlockedExchange(&e->failed, 1)) say("cannot open %ls; the archive's bytes are read", e->path);
        return NULL;
    }
    if (!GetFileSizeEx(f, &len) || len.QuadPart != e->size) {
        CloseHandle(f);
        if (!InterlockedExchange(&e->failed, 1))
            say("%ls is %lld bytes, the manifest says %u; the archive's bytes are read", e->path, len.QuadPart, e->size);
        return NULL;
    }
    bytes = VirtualAlloc(NULL, e->size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!bytes || !ReadFile(f, bytes, e->size, &got, NULL) || got != e->size) {
        CloseHandle(f);
        if (bytes) VirtualFree(bytes, 0, MEM_RELEASE);
        if (!InterlockedExchange(&e->failed, 1)) say("cannot read %ls; the archive's bytes are read", e->path);
        return NULL;
    }
    CloseHandle(f);
    if (InterlockedCompareExchangePointer(&e->bytes, bytes, NULL) != NULL) {
        VirtualFree(bytes, 0, MEM_RELEASE);
        bytes = e->bytes;
    }
    return bytes;
}

/* ---- the hook ---- */

static EnqueueFn g_enqueue;
static volatile LONG g_replaced;

static void __stdcall enqueue_hook(void *queue, const Request *r) {
    if (r && r->source && (r->options & ~(OPT_ZLIB | OPT_BCPACK)) == 0) {
        uint32_t size = (r->options & (OPT_ZLIB | OPT_BCPACK)) ? r->destination_size : r->source_size;
        Entry *e = size && size <= r->destination_size ? find_offset(r->offset) : NULL;
        for (; e && e < g_entries + g_count && e->offset == r->offset; e++) {
            const char *archive;
            void *bytes;
            Request m;
            LONG n;
            if (e->size != size) continue;
            archive = archive_of(r->source, e->suffix);
            if (!archive) continue;
            bytes = bytes_of(e);
            if (!bytes) break;
            m = *r;
            m.options = OPT_MEMORY_SOURCE;
            m.source = bytes;
            m.offset = 0;
            m.source_size = size;
            m.intermediate_size = 0;
            n = InterlockedIncrement(&g_replaced);
            if (n <= 40 || (n & 255) == 0)
                say("read %ld replaced: %s at 0x%llx, %u bytes <- %ls", n, e->suffix, r->offset, size, e->path);
            g_enqueue(queue, &m);
            return;
        }
    }
    g_enqueue(queue, r);
}

/* ---- finding VODKA's queue method table ---- */

static HMODULE find_game_image(void) {
    HMODULE mods[1024];
    DWORD needed = 0, i;
    char name[MAX_PATH];
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) return NULL;
    for (i = 0; i < needed / sizeof(HMODULE) && i < 1024; i++) {
        if (GetModuleBaseNameA(GetCurrentProcess(), mods[i], name, sizeof name) && _strnicmp(name, "larp-image-", 11) == 0)
            return mods[i];
    }
    return NULL;
}

/* The game's import slot for DStorageGetFactory. VODKA points the image's
 * import directory at the descriptors' terminator and binds the slots
 * itself, so the descriptors are walked back from there. */
static void **factory_slot(HMODULE image) {
    uint8_t *base = (uint8_t *)image;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    DWORD size = nt->OptionalHeader.SizeOfImage;
    DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    IMAGE_IMPORT_DESCRIPTOR *d;
    int k;
    if (!rva || rva >= size) return NULL;
    d = (IMAGE_IMPORT_DESCRIPTOR *)(base + rva);
    for (k = 0; k < 512; k++) {
        IMAGE_THUNK_DATA64 *names;
        DWORD i;
        const char *dll;
        size_t len;
        d--;
        if ((uint8_t *)d < base + 0x1000) break;
        if (!d->Name || d->Name >= size - 64 || !d->FirstThunk || d->FirstThunk >= size ||
            d->OriginalFirstThunk >= size)
            break;
        /* Past the first descriptor: stop where the name is not a DLL's. */
        dll = (const char *)(base + d->Name);
        len = strnlen(dll, 64);
        if (len < 5 || len == 64 || _stricmp(dll + len - 4, ".dll") != 0) break;
        names = (IMAGE_THUNK_DATA64 *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        for (i = 0; i < 4096 && (uint8_t *)&names[i + 1] <= base + size && names[i].u1.AddressOfData; i++) {
            IMAGE_IMPORT_BY_NAME *by;
            if (names[i].u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
            if (names[i].u1.AddressOfData >= size - 64) break;
            by = (IMAGE_IMPORT_BY_NAME *)(base + names[i].u1.AddressOfData);
            if (strcmp((const char *)by->Name, "DStorageGetFactory") == 0)
                return (void **)(base + d->FirstThunk) + i;
        }
    }
    return NULL;
}

/* Committed, executable memory that is not the game image's. */
static int is_code_outside(const uint8_t *at, const uint8_t *lo, const uint8_t *hi) {
    MEMORY_BASIC_INFORMATION mbi;
    const DWORD exec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((uintptr_t)at < 0x10000 || (at >= lo && at < hi)) return 0;
    if (!VirtualQuery(at, &mbi, sizeof mbi)) return 0;
    return mbi.State == MEM_COMMIT && (mbi.Protect & exec) != 0;
}

static int patch_slot(void **slot, void *value) {
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) return 0;
    InterlockedExchangePointer(slot, value);
    VirtualProtect(slot, sizeof(void *), old, &old);
    return 1;
}

static DWORD WINAPI install(void);

static DWORD WINAPI worker(LPVOID unused) {
    (void)unused;
    load_manifests();
    if (!g_count) return 0;
    __try {
        return install();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        say("a bad read (0x%08lx) while looking for VODKA's DirectStorage; car packs are off", GetExceptionCode());
        return 1;
    }
}

static DWORD WINAPI install(void) {
    HMODULE image = NULL;
    void **slot = NULL;
    uint8_t *lo, *hi;
    IMAGE_NT_HEADERS64 *nt;
    GetFactoryFn get_factory;
    void *factory = NULL, *queue = NULL;
    void ***table;
    QueueDesc desc;
    int i;
    for (i = 0; i < 6000 && !image; i++) {
        image = find_game_image();
        if (!image) Sleep(10);
    }
    if (!image) {
        say("the game image (larp-image-*.dll) never appeared; is this VODKA?");
        return 1;
    }
    slot = factory_slot(image);
    if (!slot) {
        say("the game's DStorageGetFactory import was not found; car packs are off");
        return 1;
    }
    nt = (IMAGE_NT_HEADERS64 *)((uint8_t *)image + ((IMAGE_DOS_HEADER *)image)->e_lfanew);
    lo = (uint8_t *)image;
    hi = lo + nt->OptionalHeader.SizeOfImage;
    /* Until VODKA binds it, the slot holds the name's RVA (a small number). */
    get_factory = NULL;
    for (i = 0; i < 12000 && !get_factory; i++) {
        uint8_t *at = (uint8_t *)*(void *volatile *)slot;
        if (is_code_outside(at, lo, hi)) get_factory = (GetFactoryFn)at;
        else Sleep(5);
    }
    if (!get_factory) {
        say("the game's imports were never bound; car packs are off");
        return 1;
    }
    if (get_factory(&FACTORY_IID, &factory) < 0 || !factory) {
        say("DStorageGetFactory failed; car packs are off");
        return 1;
    }
    memset(&desc, 0, sizeof desc);
    desc.capacity = 16;
    desc.name = "carpacks probe";
    desc.unknown = 1;
    if (((CreateQueueFn)(*(void ***)factory)[FACTORY_SLOT_CREATE_QUEUE])(factory, &desc, &FACTORY_IID, &queue) < 0 || !queue) {
        say("making a queue failed; car packs are off");
        return 1;
    }
    table = *(void ****)queue;
    g_enqueue = (EnqueueFn)table[QUEUE_SLOT_ENQUEUE];
    if (!patch_slot((void **)&table[QUEUE_SLOT_ENQUEUE], (void *)enqueue_hook)) {
        say("the queue method table could not be written; car packs are off");
        g_enqueue = NULL;
    } else {
        say("hooked VODKA's EnqueueRequest (table %p); car packs are on, %u reads listed", (void *)table, (unsigned)g_count);
    }
    ((QueueFn)table[QUEUE_SLOT_CLOSE])(queue);
    ((QueueFn)table[QUEUE_SLOT_RELEASE])(queue);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        wchar_t *slash;
        HANDLE t;
        g_self = self;
        DisableThreadLibraryCalls(self);
        InitializeCriticalSection(&g_log_lock);
        GetModuleFileNameW(self, g_log_path, MAX_PATH);
        slash = wcsrchr(g_log_path, L'.');
        if (slash) wcscpy_s(slash, MAX_PATH - (slash - g_log_path), L".log");
        DeleteFileW(g_log_path);
        say("VODKA-CarPacks " CARPACKS_VERSION);
        t = CreateThread(NULL, 0, worker, NULL, 0, NULL);
        if (t) CloseHandle(t);
    }
    return TRUE;
}
