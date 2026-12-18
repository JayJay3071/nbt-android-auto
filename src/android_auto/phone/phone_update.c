/* Update from the phone over USB: iDrive's Advanced page -> "Install update from phone" starts nbt_phone, which switches
 * the phone to the NBT Updater app (android/) and runs nbt_phone_usb --update; this side asks the app for the files of
 * the release it downloaded (a release of this repository: its NBT-AndroidAuto-Python-<version>.zip, which the app
 * checks against the release's SHA256SUMS.txt):
 *   phone -> NBT  "NBTUPD1 <release>\n"            (once, when the app opened the accessory)
 *   NBT -> phone  "GET <name>\n"                    phone answers: 4-byte big-endian length + the bytes (0: not there)
 *   NBT -> phone  "MSG <text>\n"                    progress for the app's screen
 *   NBT -> phone  "END OK <version>|ERR <text>\n"   the result
 * The install is the PC installer's (installer/nbt_aa_installer.py install), into the slot that is not running, so the
 * running version stays as it is and remains the fallback:
 *   1. every file arrives first, as <target>.new (the loader and the manifest into NbtAndroidAutoRT/plugin.new/), its
 *      SHA-256 checked against manifest.json while it arrives and once more read back from flash. A failure here
 *      removes them and changes nothing at all;
 *   2. the slot's "unproven" mark, "proven" removed; the files renamed into place, the ones this package does not have
 *      removed, the version file written; the mark removed, the slot file names the slot;
 *   3. the loader and the manifest swapped in with two renames when they differ; the files for the package folder;
 *   4. the running slot's mark removed: the reboot that follows is no crash.
 * Only targets in the new slot, directly in Plugins/NbtAndroidAuto and directly in the package folder are accepted.
 * There is no signature: who can plug a phone in and pick the item on iDrive can also log in over SSH with the
 * well-known root password and install anything; the app only takes the zip from GitHub over HTTPS and checks it.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#include "phone_update.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef RT_DIR /* overridable for the test on the PC (test_phone_update.py) */
#define RT_DIR "/var/opt/hmi/data/rw/NbtAndroidAutoRT"
#define PLUGIN_DIR "/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto"
#define STATUS_FILE "/fs/ram3/nbt-phone.log"
#define SLOT_INFO "/fs/ram3/nbt-aa-slot-info"
#define SLOT_LINK "/fs/ram3/nbt-aa-slot"
#endif
#define SLOT_FILE RT_DIR "/slot"
#define SLOT_MARK "unproven"
#define SLOT_PROVEN "proven"
#define CHUNK 16384
#define MAX_MANIFEST 65536
#define MAX_FILES 64
#define MAX_FILE_SIZE (32UL << 20)

enum { KIND_SLOT, KIND_PLUGIN, KIND_RT };
struct entry {
    char source[96], target[280], staged[300], sha256[65];
    unsigned mode;
    unsigned long size;
    int kind;
};

struct link {
    nbt_update_io io;
    void* context;
    int connected;
    unsigned char buffer[CHUNK];
    unsigned have, at;
};

static struct entry entries[MAX_FILES];
static int entry_count;
static char version[64] = "?", layout[16] = "";
static char slot_dir[160];

/* ---- SHA-256 (FIPS 180-4) ---- */
typedef struct { uint32_t h[8]; uint64_t bytes; unsigned char block[64]; unsigned used; } sha256_t;
static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(sha256_t* s, const unsigned char* p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; ++i)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (i = 16; i < 64; ++i)
        w[i] = w[i - 16] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
               (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10));
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; ++i) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + sha_k[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha_init(sha256_t* s)
{
    static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, h0, sizeof(h0));
    s->bytes = 0;
    s->used = 0;
}
static void sha_update(sha256_t* s, const unsigned char* p, size_t n)
{
    s->bytes += n;
    while (n) {
        size_t take = 64 - s->used < n ? 64 - s->used : n;
        memcpy(s->block + s->used, p, take);
        s->used += (unsigned)take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha_block(s, s->block);
            s->used = 0;
        }
    }
}
/* the digest as 64 lower-case hex characters */
static void sha_hex(sha256_t* s, char* out)
{
    const uint64_t bits = s->bytes * 8;
    unsigned char pad = 0x80, len[8], d[32];
    int i;
    sha_update(s, &pad, 1);
    pad = 0;
    while (s->used != 56)
        sha_update(s, &pad, 1);
    for (i = 0; i < 8; ++i)
        len[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha_update(s, len, 8);
    for (i = 0; i < 32; ++i)
        d[i] = (unsigned char)(s->h[i / 4] >> (24 - 8 * (i % 4)));
    for (i = 0; i < 32; ++i)
        sprintf(out + 2 * i, "%02x", d[i]);
}

/* ---- the link to the app ---- */
static void say(struct link* l, const char* format, ...)
{
    char text[200], line[220];
    va_list a;
    FILE* f;
    unsigned n;
    va_start(a, format);
    vsnprintf(text, sizeof(text), format, a);
    va_end(a);
    printf("UPDATE %s\n", text);
    f = fopen(STATUS_FILE, "a");
    if (f) {
        fprintf(f, "%s\n", text);
        fclose(f);
    }
    if (l && l->connected) {
        n = (unsigned)snprintf(line, sizeof(line), "MSG %s\n", text);
        if (n >= sizeof(line))
            n = sizeof(line) - 1;
        l->io(l->context, 0, (unsigned char*)line, &n);
    }
}

/* one line to the phone; never a multiple of 64 bytes, so it needs no zero-length packet at any USB speed */
static int send_line(struct link* l, const char* format, ...)
{
    char line[256];
    va_list a;
    int n;
    unsigned size;
    va_start(a, format);
    n = vsnprintf(line, sizeof(line) - 2, format, a);
    va_end(a);
    if (n < 0 || n > (int)sizeof(line) - 3)
        return 0;
    if ((n + 1) % 64 == 0)
        line[n++] = ' ';
    line[n++] = '\n';
    size = (unsigned)n;
    return l->io(l->context, 0, (unsigned char*)line, &size) == 1 && size == (unsigned)n;
}

static int fill(struct link* l)
{
    int tries;
    for (tries = 0; tries < 3; ++tries) {
        unsigned n = CHUNK;
        int r = l->io(l->context, 1, l->buffer, &n);
        if (r < 0)
            return 0;
        if (r == 1 && n) {
            l->have = n;
            l->at = 0;
            return 1;
        }
        if (r == 1)
            tries = -1; /* a zero-length packet ends a full transfer: not a failure */
    }
    return 0;
}

static int receive(struct link* l, unsigned char* out, unsigned long n)
{
    while (n) {
        unsigned take;
        if (l->at == l->have && !fill(l))
            return 0;
        take = l->have - l->at < n ? l->have - l->at : (unsigned)n;
        memcpy(out, l->buffer + l->at, take);
        l->at += take;
        out += take;
        n -= take;
    }
    return 1;
}

static int ask(struct link* l, const char* name, unsigned long* size)
{
    unsigned char b[4];
    if (!send_line(l, "GET %s", name) || !receive(l, b, 4))
        return 0;
    *size = ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16) | ((unsigned long)b[2] << 8) | b[3];
    return 1;
}

/* ---- manifest.json (as installer/make_payload.py writes it) ---- */
static const char* skip(const char* p)
{
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')
        ++p;
    return p;
}

static const char* string(const char* p, char* out, size_t size)
{
    size_t n = 0;
    if (*p != '"')
        return 0;
    for (++p; *p && *p != '"'; ++p) {
        char c = *p;
        if (c == '\\') {
            c = *++p;
            if (c != '"' && c != '\\' && c != '/')
                return 0;
        }
        if (n + 1 >= size)
            return 0;
        out[n++] = c;
    }
    if (*p != '"')
        return 0;
    out[n] = 0;
    return p + 1;
}

/* the string value of a top-level key that comes before "files" (version, layout); 1 when absent */
static int top_string(const char* m, const char* files, const char* key, char* out, size_t size)
{
    const char* p = strstr(m, key);
    if (!p || p > files)
        return 1;
    p = skip(p + strlen(key));
    return *p == ':' && string(skip(p + 1), out, size) != 0;
}

static int safe_name(const char* s)
{
    const char* p;
    if (!*s || strstr(s, ".."))
        return 0;
    for (p = s; *p; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' ||
              *p == '_' || *p == '-' || *p == '/'))
            return 0;
    return 1;
}

/* the leaf after dir/, when t is directly in dir */
static const char* leaf_in(const char* t, const char* dir)
{
    size_t n = strlen(dir);
    return !strncmp(t, dir, n) && t[n] == '/' && t[n + 1] && !strchr(t + n + 1, '/') ? t + n + 1 : 0;
}

/* {slot}/<name> into the new slot, Plugins/NbtAndroidAuto/<name>, NbtAndroidAutoRT/<name> (not its own control files) */
static int place(struct entry* e)
{
    const char* leaf;
    const int slot = !strncmp(e->target, "{slot}/", 7);
    if (!safe_name(e->source) || !safe_name(e->target + (slot ? 7 : 0)) || strlen(e->target) > 120)
        return 0;
    if (slot && !strchr(e->target + 7, '/')) {
        char name[96];
        snprintf(name, sizeof(name), "%s", e->target + 7);
        if (!strcmp(name, SLOT_MARK) || !strcmp(name, SLOT_PROVEN) || !strcmp(name, "version"))
            return 0;
        snprintf(e->target, sizeof(e->target), "%s/%s", slot_dir, name);
        snprintf(e->staged, sizeof(e->staged), "%s.new", e->target);
        e->kind = KIND_SLOT;
        return 1;
    }
    if ((leaf = leaf_in(e->target, PLUGIN_DIR))) {
        snprintf(e->staged, sizeof(e->staged), RT_DIR "/plugin.new/%s", leaf);
        e->kind = KIND_PLUGIN;
        return 1;
    }
    if ((leaf = leaf_in(e->target, RT_DIR)) && strcmp(leaf, "slot") && strncmp(leaf, "slot-", 5) &&
        strncmp(leaf, "plugin.", 7) && strcmp(leaf, "disabled")) {
        snprintf(e->staged, sizeof(e->staged), "%s.new", e->target);
        e->kind = KIND_RT;
        return 1;
    }
    return 0;
}

static int parse_manifest(const char* m)
{
    const char *p, *files = strstr(m, "\"files\"");
    if (!files || !top_string(m, files, "\"version\"", version, sizeof(version)) ||
        !top_string(m, files, "\"layout\"", layout, sizeof(layout)))
        return 0;
    p = skip(files + 7);
    if (*p != ':')
        return 0;
    p = skip(p + 1);
    if (*p != '[')
        return 0;
    p = skip(p + 1);
    entry_count = 0;
    while (*p == '{') {
        struct entry* e;
        int fields = 0;
        if (entry_count == MAX_FILES)
            return 0;
        e = &entries[entry_count];
        memset(e, 0, sizeof(*e));
        p = skip(p + 1);
        while (*p == '"') {
            char key[32], value[192];
            p = string(p, key, sizeof(key));
            if (!p)
                return 0;
            p = skip(p);
            if (*p != ':')
                return 0;
            p = skip(p + 1);
            if (*p == '"') {
                p = string(p, value, sizeof(value));
                if (!p)
                    return 0;
            } else {
                size_t n = 0;
                while (*p >= '0' && *p <= '9' && n < 15)
                    value[n++] = *p++;
                if (!n)
                    return 0;
                value[n] = 0;
            }
            if (!strcmp(key, "source") && strlen(value) < sizeof(e->source))
                strcpy(e->source, value), fields |= 1;
            else if (!strcmp(key, "target") && strlen(value) < sizeof(e->target))
                strcpy(e->target, value), fields |= 2;
            else if (!strcmp(key, "mode") && strlen(value) == 3 && strspn(value, "01234567") == 3)
                e->mode = (unsigned)strtoul(value, 0, 8), fields |= 4;
            else if (!strcmp(key, "size"))
                e->size = strtoul(value, 0, 10), fields |= 8;
            else if (!strcmp(key, "sha256") && strlen(value) == 64 && strspn(value, "0123456789abcdef") == 64)
                strcpy(e->sha256, value), fields |= 16;
            p = skip(p);
            if (*p == ',')
                p = skip(p + 1);
        }
        if (*p != '}' || fields != 31 || e->size > MAX_FILE_SIZE || !place(e))
            return 0;
        ++entry_count;
        p = skip(p + 1);
        if (*p == ',')
            p = skip(p + 1);
    }
    return *p == ']' && entry_count > 0;
}

static int file_sha256(const char* path, char* out)
{
    sha256_t s;
    unsigned char b[CHUNK];
    ssize_t n;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    sha_init(&s);
    while ((n = read(fd, b, sizeof(b))) > 0)
        sha_update(&s, b, (size_t)n);
    close(fd);
    sha_hex(&s, out);
    return n == 0;
}

/* the staged copy from the phone, checked against the manifest while it arrives and once more read back from flash */
static int fetch(struct link* l, const struct entry* e)
{
    char got[65];
    unsigned long size, left;
    sha256_t s;
    int fd, ok = 1;
    if (!ask(l, e->source, &size) || size != e->size)
        return 0;
    fd = open(e->staged, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return 0;
    sha_init(&s);
    for (left = size; left && ok;) {
        unsigned take;
        if (l->at == l->have && !fill(l)) {
            ok = 0;
            break;
        }
        take = l->have - l->at < left ? l->have - l->at : (unsigned)left;
        sha_update(&s, l->buffer + l->at, take);
        ok = write(fd, l->buffer + l->at, take) == (ssize_t)take;
        l->at += take;
        left -= take;
    }
    sha_hex(&s, got);
    if (fsync(fd) || close(fd))
        ok = 0;
    if (ok && strcmp(got, e->sha256))
        ok = 0;
    if (ok && (!file_sha256(e->staged, got) || strcmp(got, e->sha256)))
        ok = 0;
    return ok;
}

static void remove_dir(const char* dir)
{
    DIR* d = opendir(dir);
    struct dirent* x;
    char path[700];
    if (!d)
        return;
    while ((x = readdir(d)))
        if (strcmp(x->d_name, ".") && strcmp(x->d_name, "..")) {
            snprintf(path, sizeof(path), "%s/%s", dir, x->d_name);
            unlink(path);
        }
    closedir(d);
    rmdir(dir);
}

static void remove_staged(void)
{
    int i;
    for (i = 0; i < entry_count; ++i)
        if (entries[i].kind != KIND_PLUGIN)
            unlink(entries[i].staged);
    remove_dir(RT_DIR "/plugin.new");
}

static int write_text(const char* path, const char* text)
{
    char tmp[320];
    FILE* f;
    int ok;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!(f = fopen(tmp, "w")))
        return 0;
    ok = fputs(text, f) >= 0;
    ok = fclose(f) == 0 && ok;
    chmod(tmp, 0644);
    return ok && rename(tmp, path) == 0;
}

/* the slot this boot runs ("running=a" from the loader), 0 when none */
static char running_slot(void)
{
    char line[64];
    char slot = 0;
    FILE* f = fopen(SLOT_INFO, "r");
    if (!f)
        return 0;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, "running=", 8) && (line[8] == 'a' || line[8] == 'b'))
            slot = line[8];
    fclose(f);
    return slot;
}

/* Plugins/NbtAndroidAuto already holds exactly these files with this content */
static int plugin_same(void)
{
    DIR* d = opendir(PLUGIN_DIR);
    struct dirent* x;
    int i, names = 0, wanted = 0;
    char got[65];
    if (!d)
        return 0;
    while ((x = readdir(d)))
        if (strcmp(x->d_name, ".") && strcmp(x->d_name, ".."))
            ++names;
    closedir(d);
    for (i = 0; i < entry_count; ++i) {
        if (entries[i].kind != KIND_PLUGIN)
            continue;
        ++wanted;
        if (!file_sha256(entries[i].target, got) || strcmp(got, entries[i].sha256))
            return 0;
    }
    return names == wanted;
}

/* the files of the slot this package does not have (boot.sh would still start a program it finds) */
static void remove_stale(void)
{
    DIR* d = opendir(slot_dir);
    struct dirent* x;
    char path[512];
    if (!d)
        return;
    while ((x = readdir(d))) {
        int i, keep = !strcmp(x->d_name, ".") || !strcmp(x->d_name, "..") || !strcmp(x->d_name, SLOT_MARK) ||
                      !strcmp(x->d_name, "version");
        for (i = 0; i < entry_count && !keep; ++i)
            keep = entries[i].kind == KIND_SLOT && !strcmp(strrchr(entries[i].target, '/') + 1, x->d_name);
        if (keep)
            continue;
        snprintf(path, sizeof(path), "%s/%s", slot_dir, x->d_name);
        printf("UPDATE remove %s (not in this package)\n", x->d_name);
        if (unlink(path))
            remove_dir(path);
    }
    closedir(d);
}

static int rename_kind(int kind)
{
    int i, ok = 1;
    for (i = 0; i < entry_count; ++i)
        if (entries[i].kind == kind && (chmod(entries[i].staged, entries[i].mode) || rename(entries[i].staged, entries[i].target))) {
            printf("UPDATE rename %s failed errno=%d\n", entries[i].target, errno);
            ok = 0;
        }
    return ok;
}

int nbt_update_run(nbt_update_io io, void* context)
{
    static struct link l;
    static unsigned char manifest[MAX_MANIFEST + 1];
    char release[64] = "", running, target, text[80];
    int i, plugins = 0, ok;
    unsigned long size;
    time_t deadline = time(0) + 180;
    memset(&l, 0, sizeof(l));
    l.io = io;
    l.context = context;

    /* the app speaks first: the phone may still be asking whether NBT Updater may open the accessory */
    say(0, "Open NBT Updater on the phone (tap OK if Android asks)");
    while (!l.connected) {
        unsigned n = CHUNK;
        int r = io(context, 1, l.buffer, &n);
        if (r < 0 || time(0) > deadline) {
            say(0, r < 0 ? "The phone was unplugged" : "NBT Updater did not answer: is it installed on the phone?");
            return 3;
        }
        if (r == 1 && n >= 8 && !memcmp(l.buffer, "NBTUPD1", 7)) {
            unsigned k = 0;
            for (i = 8; i < (int)n && l.buffer[i] != '\n' && k + 1 < sizeof(release); ++i)
                if (l.buffer[i] >= ' ' && l.buffer[i] < 127)
                    release[k++] = (char)l.buffer[i];
            release[k] = 0;
            l.connected = 1;
        }
    }
    say(&l, "Connected to NBT Updater (%s)", *release ? release : "release ?");

    running = running_slot();
    if (!running) {
        say(&l, "No version runs from a slot: install from the PC once");
        send_line(&l, "END ERR no slot running");
        return 4;
    }
    target = running == 'a' ? 'b' : 'a';
    snprintf(slot_dir, sizeof(slot_dir), RT_DIR "/slot-%c", target);
    if (!ask(&l, "manifest.json", &size) || size == 0 || size > MAX_MANIFEST || !receive(&l, manifest, size)) {
        say(&l, "No package on the phone: download one in NBT Updater first");
        send_line(&l, "END ERR no manifest");
        return 4;
    }
    manifest[size] = 0;
    if (!parse_manifest((const char*)manifest) || strcmp(layout, "slots")) {
        say(&l, "The package list is damaged or too old for this version: nothing installed");
        send_line(&l, "END ERR bad manifest");
        return 5;
    }
    for (i = 0; i < entry_count; ++i)
        plugins += entries[i].kind == KIND_PLUGIN;
    say(&l, "Package %s: %d files, into slot %c (%c is in use)", version, entry_count, target - 32, running - 32);

    /* 1. every file staged and checked; nothing installed yet */
    mkdir(slot_dir, 0700);
    remove_dir(RT_DIR "/plugin.new");
    if (plugins && mkdir(RT_DIR "/plugin.new", 0755)) {
        say(&l, "Cannot write to %s: nothing installed", RT_DIR);
        send_line(&l, "END ERR not writable");
        return 6;
    }
    for (i = 0; i < entry_count; ++i) {
        const char* leaf = strrchr(entries[i].target, '/') + 1;
        say(&l, "Copying %d of %d: %s", i + 1, entry_count, leaf);
        if (!fetch(&l, &entries[i])) {
            remove_staged();
            say(&l, "Copy of %s failed: nothing installed, the old version stays", leaf);
            send_line(&l, "END ERR copy of %s failed", entries[i].source);
            return 6;
        }
    }

    /* 2. the slot: marked while it changes, so the loader never starts it half written */
    {
        char mark[200], proven[200], version_file[200];
        snprintf(mark, sizeof(mark), "%s/" SLOT_MARK, slot_dir);
        snprintf(proven, sizeof(proven), "%s/" SLOT_PROVEN, slot_dir);
        snprintf(version_file, sizeof(version_file), "%s/version", slot_dir);
        ok = write_text(mark, "");
        unlink(proven);
        ok = ok && rename_kind(KIND_SLOT);
        remove_stale();
        snprintf(text, sizeof(text), "%s\n", version);
        ok = ok && write_text(version_file, text);
        if (ok) {
            unlink(mark);
            snprintf(text, sizeof(text), "%c\n", target);
            ok = write_text(SLOT_FILE, text);
        }
    }
    if (!ok) {
        remove_staged();
        say(&l, "Slot %c could not be written: it stays off, the old version runs. Install from the PC", target - 32);
        send_line(&l, "END ERR slot not written");
        return 7;
    }
    /* 3. the loader and the manifest (unchanged after the first install with slots), then the package folder's files */
    if (plugins && plugin_same())
        remove_dir(RT_DIR "/plugin.new");
    else if (plugins) {
        remove_dir(RT_DIR "/plugin.old");
        for (i = 0; i < entry_count; ++i)
            if (entries[i].kind == KIND_PLUGIN)
                chmod(entries[i].staged, entries[i].mode);
        if ((access(PLUGIN_DIR, F_OK) == 0 && rename(PLUGIN_DIR, RT_DIR "/plugin.old")) ||
            rename(RT_DIR "/plugin.new", PLUGIN_DIR)) {
            printf("UPDATE plugin folder swap failed errno=%d\n", errno);
            ok = 0;
        }
        remove_dir(RT_DIR "/plugin.old");
    }
    ok = rename_kind(KIND_RT) && ok;
    /* 4. the running slot: the reboot after this install is no crash (as the PC installer and nbt_reset do) */
    unlink(SLOT_LINK "/" SLOT_MARK);
    sync();
    if (!ok) {
        say(&l, "Installed %s into slot %c, but the plugin files could not be swapped: install from the PC", version,
            target - 32);
        send_line(&l, "END ERR plugin folder");
        return 7;
    }
    say(&l, "Installed %s into slot %c. Unplug the phone, then Reboot (Advanced)", version, target - 32);
    send_line(&l, "END OK %s", version);
    return 0;
}
