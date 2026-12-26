/* problem_report.c: see problem_report.h and docs/PROBLEM_REPORTS.md. */
#include "problem_report.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define report_mkdir(p) _mkdir(p)
#else
#include <dirent.h>
#include <sys/stat.h>
#define report_mkdir(p) mkdir(p, 0755)
#endif

#include "common_rtl.h"
#include "crc32.h"

/* ---- what is kept while playing ---------------------------------------- */

enum { kClipFrames = 90, kClipStep = 2 };
typedef struct ClipFrame { uint16_t *px; int w, h; } ClipFrame;   /* RGB565 */

typedef struct Segment {
    uint8_t *state;
    size_t size, cap;
    int frames;
    uint16_t pads[SNES_REPORT_SEGMENT][SNES_REPORT_SEATS];
} Segment;

static struct {
    int on;
    ClipFrame clip[kClipFrames];
    int head, count, limit, w, h;
    unsigned tick;
    Segment seg[2];              /* [0] older, [1] running */
    int segments;
    uint64_t generation;
    int no_states;               /* this machine cannot be saved right now */
} s;

static void clip_free(void) {
    for (int i = 0; i < kClipFrames; i++) free(s.clip[i].px);
    memset(s.clip, 0, sizeof s.clip);
    s.head = s.count = s.w = s.h = 0;
}

void snes_report_enable(int on) {
    on = on != 0;
    if (on == s.on) return;
    clip_free();
    for (int i = 0; i < 2; i++) free(s.seg[i].state);
    memset(&s, 0, sizeof s);
    s.on = on;
}
int snes_report_enabled(void) { return s.on; }

static int segment_begin(Segment *g) {
    g->frames = 0;
    g->size = g->state ? RtlSaveSnapshotFileBytes(g->state, g->cap) : 0;
    if (!g->size) {              /* first time, or the state grew */
        const size_t need = RtlSaveSnapshotFileBytes(NULL, 0);
        if (!need) return 0;
        if (need > g->cap) {
            uint8_t *p = realloc(g->state, need);
            if (!p) return 0;
            g->state = p;
            g->cap = need;
        }
        g->size = RtlSaveSnapshotFileBytes(g->state, g->cap);
    }
    return g->size != 0;
}

void snes_report_note_input(const uint16_t pads[SNES_REPORT_SEATS]) {
    if (!s.on) return;
    /* A load, rewind or reset breaks the chain of buttons: start again. */
    const uint64_t generation = RtlStateGeneration();
    if (generation != s.generation) {
        s.generation = generation;
        s.segments = 0;
        s.no_states = 0;
    }
    if (s.no_states > 0) { s.no_states--; return; }
    if (!s.segments || s.seg[s.segments - 1].frames == SNES_REPORT_SEGMENT) {
        if (s.segments == 2) {
            const Segment old = s.seg[0];
            s.seg[0] = s.seg[1];
            s.seg[1] = old;
        } else {
            s.segments++;
        }
        if (!segment_begin(&s.seg[s.segments - 1])) {
            s.segments = 0;
            s.no_states = 60;    /* ask again in a second, not every frame */
            return;
        }
    }
    Segment *g = &s.seg[s.segments - 1];
    uint16_t *to = g->pads[g->frames++];
    /* Opposite directions cancel, as RtlRunFrame does to live input: a
     * replayed script is taken as it is. */
    for (int seat = 0; seat < SNES_REPORT_SEATS; seat++) {
        to[seat] = pads[seat] & 0xFFF;
        if ((to[seat] & 0x30) == 0x30) to[seat] ^= 0x30;
        if ((to[seat] & 0xC0) == 0xC0) to[seat] ^= 0xC0;
    }
}
void snes_report_break(void) { s.segments = 0; }

void snes_report_note_frame(const uint32_t *px, int w, int h) {
    if (!s.on || !px || w <= 0 || h <= 0) return;
    if (s.tick++ % kClipStep) return;
    if (w != s.w || h != s.h) {
        clip_free();
        s.w = w; s.h = h;
        const size_t fits = SNES_REPORT_CLIP_BYTES / ((size_t)w * h * 2);
        s.limit = fits < 1 ? 1 : fits > kClipFrames ? kClipFrames : (int)fits;
    }
    ClipFrame *f = &s.clip[s.head];
    const size_t n = (size_t)w * h;
    if (!f->px && !(f->px = malloc(n * 2))) return;
    f->w = w; f->h = h;
    for (size_t i = 0; i < n; i++) {
        const uint32_t c = px[i];
        f->px[i] = (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F));
    }
    s.head = (s.head + 1) % s.limit;
    if (s.count < s.limit) s.count++;
}

/* ---- deflate, PNG, zip -------------------------------------------------- */

typedef struct Buf { uint8_t *p; size_t n, cap; int bad; } Buf;
static void put(Buf *b, const void *d, size_t n) {
    if (b->bad || !n) return;
    if (n > b->cap - b->n) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap - b->n < n) cap *= 2;
        uint8_t *p = realloc(b->p, cap);
        if (!p) { b->bad = 1; return; }
        b->p = p; b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void put_str(Buf *b, const char *t) { put(b, t, strlen(t)); }
static void put_le(Buf *b, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) { const uint8_t c = (uint8_t)(v >> (8 * i)); put(b, &c, 1); }
}
static void put_be32(Buf *b, uint32_t v) {
    const uint8_t c[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
    put(b, c, 4);
}

typedef struct Bits { Buf *b; uint32_t v; int n; } Bits;
static void bits(Bits *o, uint32_t v, int n) {
    o->v |= v << o->n; o->n += n;
    while (o->n >= 8) { const uint8_t c = (uint8_t)o->v; put(o->b, &c, 1); o->v >>= 8; o->n -= 8; }
}
static void huff(Bits *o, uint32_t code, int len) {   /* codes go MSB first */
    uint32_t r = 0;
    for (int i = 0; i < len; i++) r |= (code >> i & 1u) << (len - 1 - i);
    bits(o, r, len);
}
static void literal(Bits *o, int v) {
    if (v < 144) huff(o, 0x30 + (uint32_t)v, 8);
    else if (v < 256) huff(o, 0x190 + (uint32_t)v - 144, 9);
    else if (v < 280) huff(o, (uint32_t)v - 256, 7);
    else huff(o, 0xC0 + (uint32_t)v - 280, 8);
}
static const uint16_t kLen[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t kLenBits[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t kDist[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t kDistBits[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static void match(Bits *o, int len, int dist) {
    int i = 28, d = 29;
    while (kLen[i] > len) i--;
    literal(o, 257 + i);
    bits(o, (uint32_t)(len - kLen[i]), kLenBits[i]);
    while (kDist[d] > dist) d--;
    huff(o, (uint32_t)d, 5);
    bits(o, (uint32_t)(dist - kDist[d]), kDistBits[d]);
}

/* Raw deflate, one fixed-Huffman block: pixel art and save states pack well,
 * and no compression library has to be linked into every port. */
static void deflate_raw(Buf *out, const uint8_t *src, size_t n) {
    enum { kHash = 1 << 15, kWin = 32768, kChain = 16 };
#define HASH3(q) ((((q)[0] << 10) ^ ((q)[1] << 5) ^ (q)[2]) & (kHash - 1))
    int32_t *head = malloc(sizeof *head * kHash), *prev = malloc(sizeof *prev * kWin);
    if (!head || !prev) { free(head); free(prev); out->bad = 1; return; }
    for (int i = 0; i < kHash; i++) head[i] = -1;
    Bits o = {out, 0, 0};
    bits(&o, 1, 1); bits(&o, 1, 2);
    for (size_t i = 0; i < n;) {
        int best = 0, dist = 0;
        if (i + 3 <= n) {
            const int most = n - i < 258 ? (int)(n - i) : 258;
            int32_t c = head[HASH3(src + i)];
            for (int k = 0; k < kChain && c >= 0 && i - (size_t)c < kWin; k++) {
                int l = 0;
                while (l < most && src[(size_t)c + l] == src[i + l]) l++;
                if (l > best) { best = l; dist = (int)(i - (size_t)c); if (l == most) break; }
                const int32_t older = prev[c & (kWin - 1)];
                if (older >= c) break;
                c = older;
            }
        }
        const int step = best >= 3 ? best : 1;
        if (best >= 3) match(&o, best, dist); else literal(&o, src[i]);
        for (int k = 0; k < step; k++, i++)
            if (i + 3 <= n) {
                const int h = HASH3(src + i);
                prev[i & (kWin - 1)] = head[h];
                head[h] = (int32_t)i;
            }
    }
#undef HASH3
    literal(&o, 256);
    if (o.n) bits(&o, 0, 8 - o.n);
    free(head); free(prev);
}

static void png_chunk(Buf *out, const char *type, const Buf *d) {
    put_be32(out, (uint32_t)d->n);
    const size_t at = out->n;
    put(out, type, 4);
    put(out, d->p, d->n);
    if (!out->bad) put_be32(out, crc32_compute(out->p + at, out->n - at));
}

/* `row(ud, y, rgb)` fills one row. */
static void png(Buf *out, int w, int h, void (*row)(const void *ud, int y, uint8_t *rgb), const void *ud) {
    const size_t line = (size_t)w * 3;
    uint8_t *cur = malloc(line * 2), *raw = malloc((line + 1) * (size_t)h);
    if (!cur || !raw) { free(cur); free(raw); out->bad = 1; return; }
    uint8_t *up = cur + line;
    memset(up, 0, line);
    uint32_t a = 1, b = 0;
    for (int y = 0; y < h; y++) {
        uint8_t *o = raw + (size_t)y * (line + 1);
        row(ud, y, cur);
        *o = 2;                  /* filter "Up": unchanged rows become zeros */
        for (size_t x = 0; x < line; x++) o[1 + x] = (uint8_t)(cur[x] - up[x]);
        memcpy(up, cur, line);
        for (size_t x = 0; x <= line; x++) { a = (a + o[x]) % 65521u; b = (b + a) % 65521u; }
    }
    static const uint8_t sig[8] = {137, 'P', 'N', 'G', 13, 10, 26, 10};
    static const uint8_t kinds[5] = {8, 2, 0, 0, 0}, zlib[2] = {0x78, 0x01};
    Buf head = {0}, data = {0}, end = {0};
    put_be32(&head, (uint32_t)w); put_be32(&head, (uint32_t)h); put(&head, kinds, 5);
    put(&data, zlib, 2);
    deflate_raw(&data, raw, (line + 1) * (size_t)h);
    put_be32(&data, b << 16 | a);
    out->bad |= head.bad | data.bad;
    put(out, sig, 8);
    png_chunk(out, "IHDR", &head);
    png_chunk(out, "IDAT", &data);
    png_chunk(out, "IEND", &end);
    free(head.p); free(data.p); free(cur); free(raw);
}

struct SnesReport { FILE *f; Buf dir; int entries, bad; uint32_t at; uint16_t time, date; };

static void zip_write(SnesReport *r, const Buf *b) {
    if (b->bad || (b->n && fwrite(b->p, 1, b->n, r->f) != b->n)) r->bad = 1;
    r->at += (uint32_t)b->n;
}
static void zip_add(SnesReport *r, const char *name, const void *data, size_t n, int pack) {
    Buf body = {0}, head = {0};
    const uint32_t crc = crc32_compute(data, n);
    if (pack) deflate_raw(&body, data, n);
    if (!pack || (!body.bad && body.n >= n)) {
        pack = 0;
        body.n = 0;
        put(&body, data, n);
    }
    /* The fields the local header and the directory share. */
    for (int dir = 0; dir < 2; dir++) {
        Buf *o = dir ? &r->dir : &head;
        put_le(o, dir ? 0x02014B50u : 0x04034B50u, 4);
        if (dir) put_le(o, 20, 2);
        put_le(o, 20, 2); put_le(o, 0x0800, 2); put_le(o, pack ? 8 : 0, 2);
        put_le(o, r->time, 2); put_le(o, r->date, 2);
        put_le(o, crc, 4); put_le(o, (uint32_t)body.n, 4); put_le(o, (uint32_t)n, 4);
        put_le(o, (uint32_t)strlen(name), 2); put_le(o, 0, 2);
        if (dir) { put_le(o, 0, 2); put_le(o, 0, 2); put_le(o, 0, 2); put_le(o, 0, 4); put_le(o, r->at, 4); }
        put_str(o, name);
    }
    zip_write(r, &head);
    zip_write(r, &body);
    r->entries++;
    free(head.p); free(body.p);
}
static void zip_end(SnesReport *r) {
    const uint32_t at = r->at, size = (uint32_t)r->dir.n;
    put_le(&r->dir, 0x06054B50u, 4); put_le(&r->dir, 0, 4);
    put_le(&r->dir, (uint32_t)r->entries, 2); put_le(&r->dir, (uint32_t)r->entries, 2);
    put_le(&r->dir, size, 4); put_le(&r->dir, at, 4); put_le(&r->dir, 0, 2);
    zip_write(r, &r->dir);
    free(r->dir.p);
}

/* ---- taking private details out ----------------------------------------- */

static int same_ci(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}
static int word_char(int c) { return isalnum((unsigned char)c) || c == '_'; }

/* Every `find` in `text` (letter case ignored) becomes `with`. */
static char *replace_all(char *text, const char *find, const char *with, int whole_word) {
    const size_t n = strlen(find);
    if (!text || !n) return text;
    Buf o = {0};
    const char *p = text;
    const size_t total = strlen(text);
    for (size_t i = 0; i < total;) {
        if (i + n <= total && same_ci(p + i, find, n) &&
            (!whole_word || ((!i || !word_char(p[i - 1])) && !word_char(p[i + n])))) {
            put_str(&o, with);
            i += n;
        } else {
            put(&o, p + i++, 1);
        }
    }
    put(&o, "", 1);
    free(text);
    if (o.bad) { free(o.p); return NULL; }
    return (char *)o.p;
}

static int slash(int c) { return c == '/' || c == '\\'; }
/* Does `e` (n characters) end a file name? Only endings we know: a folder may
 * be called "john.q smith". */
static int known_ending(const char *e, size_t n) {
    static const char *const ends[] = {"ini", "cfg", "txt", "log", "json", "toml", "xml", "sfc", "smc", "zip", "7z",
        "sav", "srm", "state", "bak", "dat", "bin", "png", "bmp", "exe", "dll", "so", "dylib", "app", "appimage",
        "apk", "glsl", "glslp", "slang", "slangp", "msu", "pcm", "wav", "ogg", "flac", "bps", "ips", "lua",
        "snesmod", "c", "h", "py", "cmd", "sh"};
    for (size_t i = 0; i < sizeof ends / sizeof *ends; i++)
        if (strlen(ends[i]) == n && same_ci(e, ends[i], n)) return 1;
    return 0;
}
/* The length of an absolute path starting at `p`, or 0. `prev`: the
 * character before it. */
static size_t path_length(const char *p, int prev) {
    const int drive = isalpha((unsigned char)p[0]) && p[1] == ':' && slash(p[2]) && !isalnum((unsigned char)prev);
    const int start = !prev || strchr(" \t\r\n\"'=([,", prev);
    const int unc = start && p[0] == '\\' && p[1] == '\\';
    const int root = start && p[0] == '/' && (isalnum((unsigned char)p[1]) || strchr("._", p[1])) && p[1];
    const int home = start && p[0] == '~' && slash(p[1]);
    const int url = !strncmp(p, "file://", 7);
    if (!drive && !unc && !root && !home && !url) return 0;
    size_t n = drive ? 3 : 2;
    if (url) n = p[7] == '/' && isalpha((unsigned char)p[8]) && p[9] == ':' ? 10 : 7;
    int slashes = 1;
    size_t dot = 0;                      /* where a file's extension may start */
    for (; p[n] && !strchr("\"\r\n:<>|*?", p[n]); n++) {
        if (slash(p[n])) { slashes++; dot = 0; }
        else if (p[n] == '.') dot = n + 1;
        else if (!isalnum((unsigned char)p[n])) {
            if (dot && known_ending(p + dot, n - dot)) break;   /* "name.ext": it ends here */
            dot = 0;
        }
    }
    return root && slashes < 2 ? 0 : n;
}

/* The length of an IPv4 address at `p`, or 0: four numbers of up to three
 * digits (so not a system version such as 10.0.26200.1). */
static size_t address_length(const char *p, int prev) {
    if (isalnum((unsigned char)prev) || prev == '.') return 0;
    size_t n = 0;
    for (int part = 0; part < 4; part++) {
        if (part && p[n++] != '.') return 0;
        int digits = 0;
        while (isdigit((unsigned char)p[n])) { n++; digits++; }
        if (digits < 1 || digits > 3) return 0;
    }
    return isalnum((unsigned char)p[n]) || (p[n] == '.' && isdigit((unsigned char)p[n + 1])) ? 0 : n;
}

/* The length of an IPv6 address at `p`, or 0. A time (21:32:46) is not one. */
static size_t address6_length(const char *p, int prev) {
    if (isalnum((unsigned char)prev) || prev == ':') return 0;
    size_t n = 0;
    int colons = 0, pair = 0, digits = 0;
    for (; isxdigit((unsigned char)p[n]) || p[n] == ':'; n++)
        if (p[n] == ':') { colons++; pair |= p[n + 1] == ':'; }
        else digits++;
    return !isalnum((unsigned char)p[n]) && (pair ? digits >= 4 : colons == 7) ? n : 0;
}
/* The length of a mail address at `p`, or 0. */
static size_t mail_length(const char *p, int prev) {
    const char *const more = "._%+-";
    if (isalnum((unsigned char)prev) || (prev && strchr(more, prev))) return 0;
    size_t n = 0;
    while (isalnum((unsigned char)p[n]) || (p[n] && strchr(more, p[n]))) n++;
    if (!n || p[n++] != '@') return 0;
    const size_t host = n;
    int dots = 0;
    for (; isalnum((unsigned char)p[n]) || p[n] == '-' || (p[n] == '.' && isalnum((unsigned char)p[n + 1])); n++)
        dots += p[n] == '.';
    return n > host && dots ? n : 0;
}
/* The host names the sound outputs in its log, and a headset is often called
 * after its owner. The length up to the name at `p`, or 0. */
static size_t device_label(const char *p) {
    if (!strncmp(p, "audio output device=", 20)) return 20;
    if (strncmp(p, "audio output[", 13)) return 0;
    const char *e = strstr(p, "]: ");
    return e && e - p < 20 ? (size_t)(e - p) + 3 : 0;
}

char *snes_report_clean_text(const char *text) {
    Buf o = {0};
    for (const char *p = text; *p;) {
        const int prev = p > text ? p[-1] : 0;
        size_t n = device_label(p);
        if (n) {
            put(&o, p, n);
            put_str(&o, "<device>");
            const char *end = p + n + strcspn(p + n, "\r\n");
            const char *rate = n == 20 ? strstr(p, " rate=") : NULL;
            p = rate && rate < end ? rate : end;
            continue;
        }
        n = address_length(p, prev);
        if (!n) n = address6_length(p, prev);
        if (n) { put_str(&o, "<address>"); p += n; continue; }
        n = mail_length(p, prev);
        if (n) { put_str(&o, "<mail>"); p += n; continue; }
        n = path_length(p, prev);
        if (!n) { put(&o, p++, 1); continue; }
        /* A path becomes its file name; a folder's own name goes too. What
         * follows the last slash may be the rest of a sentence: keep it. */
        size_t leaf = n;
        while (leaf && !slash(p[leaf - 1])) leaf--;
        size_t word = leaf;
        /* In quotes, all of it is the name. */
        while (word < n && (!isspace((unsigned char)p[word]) || (prev == '"' && p[n] == '"'))) word++;
        put_str(&o, "<folder>");
        if (memchr(p + leaf, '.', word - leaf)) { put_str(&o, "/"); word = leaf; }
        put(&o, p + word, n - word);
        p += n;
    }
    put(&o, "", 1);
    if (o.bad) { free(o.p); return NULL; }
    char *t = (char *)o.p;
    /* USERNAME, USER: the player's account name, replaced by <user> in a problem report. */
    const char *users[2] = {getenv("USERNAME"), getenv("USER")};
    for (int i = 0; i < 2; i++)
        if (users[i] && strlen(users[i]) >= 3) t = replace_all(t, users[i], "<user>", 1);
    return t;
}

static int contains_ci(const char *t, const char *find) {
    const size_t n = strlen(find);
    for (; strlen(t) >= n; t++) if (same_ci(t, find, n)) return 1;
    return 0;
}
/* A number, a list of numbers, or a plain switch says nothing about anyone. */
static int plain_value(const char *v) {
    static const char *const words[] = {"", "on", "off", "true", "false", "yes", "no", "auto", "none"};
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (strlen(v) == strlen(words[i]) && same_ci(v, words[i], strlen(v))) return 1;
    const char *p = v;
    int digits = 0;
    for (; *p && strchr("0123456789+-., xX", *p); p++) digits += isdigit((unsigned char)*p) != 0;
    return !*p && digits <= 9;
}
static int private_setting(const char *key, const char *v) {
    static const char *const keys[] = {"name", "user", "token", "pass", "secret", "guid", "mail",
        "account", "login", "path", "rom", "folder", "directory", "file", "host", "server",
        "address", "url", "room", "code", "serial", "apikey", "api_key"};
    if (plain_value(v)) return 0;
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) if (contains_ci(key, keys[i])) return 1;
    return *v == '/' || *v == '\\' || *v == '~' || strstr(v, ":\\") || strstr(v, ":/") ||
           strstr(v, "..") || strchr(v, '@');
}

char *snes_report_clean_settings(const char *ini) {
    Buf o = {0};
    while (*ini) {
        const char *end = strchr(ini, '\n');
        size_t n = end ? (size_t)(end - ini) : strlen(ini);
        const char *next = ini + n + (end ? 1 : 0);
        while (n && isspace((unsigned char)*ini)) { ini++; n--; }
        while (n && isspace((unsigned char)ini[n - 1])) n--;
        char line[1024];
        if (n && n < sizeof line && *ini != '#' && *ini != ';') {
            memcpy(line, ini, n);
            line[n] = 0;
            char *eq = strchr(line, '=');
            if (*line == '[') {
                /* [Controller.<id>]: the id is the player's own. */
                char *dot = strchr(line, '.');
                if (dot) strcpy(dot, sizeof line - (size_t)(dot - line) > 10 ? ".removed]" : "]");
                put_str(&o, line); put_str(&o, "\n");
            } else if (eq) {
                char *v = eq + 1, *k = eq;
                while (*v == ' ' || *v == '\t') v++;
                while (k > line && (k[-1] == ' ' || k[-1] == '\t')) k--;
                *k = 0;
                if (private_setting(line, v)) { put_str(&o, "# "); v = "(left out)"; }
                put_str(&o, line); put_str(&o, " = "); put_str(&o, v); put_str(&o, "\n");
            }
        }
        ini = next;
    }
    put(&o, "", 1);
    if (o.bad) { free(o.p); return NULL; }
    char *t = snes_report_clean_text((char *)o.p);
    free(o.p);
    return t;
}

/* ---- the report ---------------------------------------------------------- */

static int entry_name_ok(const char *n) {
    if (!n || !*n || strlen(n) > 80 || strstr(n, "..")) return 0;
    for (; *n; n++) if (!isalnum((unsigned char)*n) && !strchr("._-", *n)) return 0;
    return 1;
}
int snes_report_add_file(SnesReport *r, const char *name, const void *data, size_t size) {
    if (!r || !entry_name_ok(name) || (!data && size) || size > 16u << 20) return 0;
    char leaf[96];
    snprintf(leaf, sizeof leaf, "game/%s", name);
    zip_add(r, leaf, data, size, 1);
    return !r->bad;
}
int snes_report_add_text(SnesReport *r, const char *name, const char *text) {
    char *t = text ? snes_report_clean_text(text) : NULL;
    const int ok = t && snes_report_add_file(r, name, t, strlen(t));
    free(t);
    return ok;
}

static void row_xrgb(const void *ud, int y, uint8_t *o) {
    const SnesReportRequest *q = ud;
    const uint32_t *p = q->picture + (size_t)y * q->picture_w;
    for (int x = 0; x < q->picture_w; x++, o += 3) {
        o[0] = (uint8_t)(p[x] >> 16); o[1] = (uint8_t)(p[x] >> 8); o[2] = (uint8_t)p[x];
    }
}
static void row_565(const void *ud, int y, uint8_t *o) {
    const ClipFrame *f = ud;
    const uint16_t *p = f->px + (size_t)y * f->w;
    for (int x = 0; x < f->w; x++, o += 3) {
        const unsigned r = p[x] >> 11, g = p[x] >> 5 & 63, b = p[x] & 31;
        o[0] = (uint8_t)(r << 3 | r >> 2); o[1] = (uint8_t)(g << 2 | g >> 4); o[2] = (uint8_t)(b << 3 | b >> 2);
    }
}
static void add_png(SnesReport *r, const char *name, int w, int h,
                    void (*row)(const void *, int, uint8_t *), const void *ud) {
    Buf b = {0};
    png(&b, w, h, row, ud);
    if (b.bad) r->bad = 1;
    else zip_add(r, name, b.p, b.n, 0);
    free(b.p);
}

static void add_inputs(SnesReport *r) {
    static const char *const names[12] = {"B", "Y", "SELECT", "START", "UP", "DOWN",
                                          "LEFT", "RIGHT", "A", "X", "L", "R"};
    Buf b = {0};
    uint16_t last[SNES_REPORT_SEATS] = {0};
    char t[48];
    put_str(&b, "# every button since before.sav: --load-state before.sav --input-script inputs.txt\n");
    unsigned frame = 0;
    for (int g = 0; g < s.segments; g++)
        for (int i = 0; i < s.seg[g].frames; i++) {
            frame++;
            for (int seat = 0; seat < SNES_REPORT_SEATS; seat++) {
                const uint16_t w = s.seg[g].pads[i][seat] & 0xFFF;
                if (w == last[seat]) continue;
                last[seat] = w;
                snprintf(t, sizeof t, "%u %d:", frame, seat + 1);
                put_str(&b, t);
                if (!w) put_str(&b, "-");
                for (int k = 0, first = 1; k < 12; k++)
                    if (w >> k & 1) { if (!first) put_str(&b, "+"); put_str(&b, names[k]); first = 0; }
                put_str(&b, "\n");
            }
        }
    if (b.bad) r->bad = 1; else zip_add(r, "inputs.txt", b.p, b.n, 1);
    free(b.p);
}

static void put_json(Buf *b, const char *key, const char *v) {
    char t[8];
    put_str(b, "  \""); put_str(b, key); put_str(b, "\": \"");
    for (; *v; v++) {
        const unsigned char c = (unsigned char)*v;
        if (c == '"' || c == '\\') { put(b, "\\", 1); put(b, v, 1); }
        else if (c < 32) { snprintf(t, sizeof t, "\\u%04x", c); put_str(b, t); }
        else put(b, v, 1);
    }
    put_str(b, "\",\n");
}

static char *read_text(const char *path) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return NULL;
    char *t = malloc((1u << 18) + 1);
    if (t) t[fread(t, 1, 1u << 18, f)] = 0;
    fclose(f);
    return t;
}

/* Our own names only: report-<game>-YYYYMMDD-HHMMSS.zip, by date. */
static int report_name(const char *n) {
    const size_t len = strlen(n);
    if (len < 7 + 16 + 4 || len > 120 || strncmp(n, "report-", 7) || strcmp(n + len - 4, ".zip")) return 0;
    const char *d = n + len - 20;    /* -YYYYMMDD-HHMMSS.zip */
    for (int i = 0; i < 16; i++)
        if (i == 0 || i == 9 ? d[i] != '-' : !isdigit((unsigned char)d[i])) return 0;
    return 1;
}
static int newest_first(const void *a, const void *b) {
    const char *x = a, *y = b;
    return strcmp(y + strlen(y) - 20, x + strlen(x) - 20);
}
static void prune(const char *dir) {
    enum { kMost = 256 };
    char (*n)[128] = malloc(kMost * sizeof *n);
    int count = 0;
    char path[1400];
    if (!n) return;
#ifdef _WIN32
    struct _finddata_t e;
    snprintf(path, sizeof path, "%s/report-*.zip", dir);
    intptr_t h = _findfirst(path, &e);
    if (h != -1) {
        do if (count < kMost && !(e.attrib & _A_SUBDIR) && report_name(e.name))
            snprintf(n[count++], sizeof *n, "%s", e.name);
        while (!_findnext(h, &e));
        _findclose(h);
    }
#else
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));)
        if (count < kMost && report_name(e->d_name)) snprintf(n[count++], sizeof *n, "%s", e->d_name);
    if (d) closedir(d);
#endif
    qsort(n, (size_t)count, sizeof *n, newest_first);
    for (int i = SNES_REPORT_KEEP; i < count; i++) {
        snprintf(path, sizeof path, "%s/%s", dir, n[i]);
        remove(path);
    }
    free(n);
}

void snes_report_make_dir(const char *dir) { (void)report_mkdir(dir); }

int snes_report_write(const SnesReportRequest *q, char *out, size_t cap) {
    if (!q || !q->dir || !out || !cap) return 0;
    *out = 0;
    const char *game = q->game && *q->game ? q->game : "SNES game";
    const char *version = q->version && *q->version ? q->version : "dev";
    const char *system = q->system ? q->system : "unknown";
    const char *note = q->note ? q->note : "";
    char slug[40], stamp[24], when[32], path[1200], part[1210];
    size_t n = 0;
    for (const char *c = game; *c && n + 1 < sizeof slug; c++)
        if (isalnum((unsigned char)*c)) slug[n++] = *c;
    slug[n] = 0;
    const time_t now = time(NULL);
    const struct tm *tm = localtime(&now);
    if (!tm) return 0;
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", tm);
    if (snprintf(path, sizeof path, "%s/report-%s-%s.zip", q->dir, n ? slug : "game", stamp) >= (int)sizeof path)
        return 0;
    snprintf(part, sizeof part, "%s.part", path);

    const size_t need = RtlSaveSnapshotFileBytes(NULL, 0);
    uint8_t *state = need ? malloc(need) : NULL;
    const size_t state_size = state ? RtlSaveSnapshotFileBytes(state, need) : 0;

    snes_report_make_dir(q->dir);
    SnesReport r = {0};
    r.f = fopen(part, "wb");
    if (!r.f) { free(state); return 0; }
    r.time = (uint16_t)(tm->tm_hour << 11 | tm->tm_min << 5 | tm->tm_sec / 2);
    r.date = (uint16_t)((tm->tm_year - 80) << 9 | (tm->tm_mon + 1) << 5 | tm->tm_mday);

    int before = 0;
    for (int g = 0; g < s.segments; g++) before += s.seg[g].frames;

    Buf t = {0}, j = {0};
    char num[320];
    put_str(&t, "Problem report\n\nWhat is wrong: ");
    put_str(&t, *note ? note : "(no note)");
    snprintf(num, sizeof num, "\n\nGame: %.80s\nVersion: %.80s\nSystem: %.80s\nTime: %s\nFrame: %u\n",
             game, version, system, when, q->frame);
    put_str(&t, num);
    put_str(&t, "\nTo see it: python tools/open_report.py <this zip> --game <the game's program>\n"
                "(the snesrecomp toolkit, docs/PROBLEM_REPORTS.md). It holds game memory but no\n"
                "ROM: send it to the author, do not post it in public.\n");
    zip_add(&r, "report.txt", t.p, t.n, 1);

    put_str(&j, "{\n");
    put_json(&j, "game", game); put_json(&j, "version", version);
    put_json(&j, "system", system); put_json(&j, "time", when); put_json(&j, "note", note);
    snprintf(num, sizeof num, "  \"frame\": %u,\n  \"wram_crc32\": \"%08x\",\n  \"state\": %s,\n"
             "  \"before_frames\": %d,\n  \"clip_frames\": %d,\n  \"clip_step\": %d,\n  \"format\": 1\n}\n",
             q->frame, crc32_compute(g_ram, 0x20000), state_size ? "true" : "false", before, s.count, kClipStep);
    put_str(&j, num);
    zip_add(&r, "report.json", j.p, j.n, 1);
    if (t.bad || j.bad) r.bad = 1;
    free(t.p); free(j.p);

    if (q->picture && q->picture_w > 0 && q->picture_h > 0)
        add_png(&r, "picture.png", q->picture_w, q->picture_h, row_xrgb, q);
    else if (s.count) {
        const ClipFrame *f = &s.clip[(s.head - 1 + s.limit) % s.limit];
        add_png(&r, "picture.png", f->w, f->h, row_565, f);
    }
    if (state_size) zip_add(&r, "state.sav", state, state_size, 1);
    free(state);
    if (before) {
        zip_add(&r, "before.sav", s.seg[0].state, s.seg[0].size, 1);
        add_inputs(&r);
    }
    for (int i = 0; i < s.count && !r.bad; i++) {
        const ClipFrame *f = &s.clip[(s.head - s.count + i + s.limit) % s.limit];
        char leaf[32];
        snprintf(leaf, sizeof leaf, "clip/f%03d.png", i);
        add_png(&r, leaf, f->w, f->h, row_565, f);
    }
    char *ini = read_text(q->settings_path), *clean = ini ? snes_report_clean_settings(ini) : NULL;
    if (clean) zip_add(&r, "settings.txt", clean, strlen(clean), 1);
    free(ini); free(clean);
    clean = q->log_text ? snes_report_clean_text(q->log_text) : NULL;
    if (clean) zip_add(&r, "log.txt", clean, strlen(clean), 1);
    free(clean);
    if (q->extra) q->extra(&r);
    zip_end(&r);
    if (fclose(r.f)) r.bad = 1;
    if (r.bad) { remove(part); return 0; }
    remove(path);
    if (rename(part, path)) { remove(part); return 0; }
    prune(q->dir);
    snprintf(out, cap, "%s", path);
    return 1;
}
