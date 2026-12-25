#include "foolish.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

/* ---- Source Cache & Shared Diagnostics & Allocators ---- */

typedef struct {
    char *file;
    char *src;
} SourceEntry;

typedef struct {
    char *file;
    int line;
    int col;
    char *msg;
} WarnEntry;

static SourceEntry *g_sources = NULL;
static size_t g_source_count = 0;
static size_t g_source_cap = 0;

static WarnEntry *g_warns = NULL;
static size_t g_warn_count_dedup = 0;
static size_t g_warn_cap = 0;

static bool g_warn_enabled = true;
static bool g_warn_deny = false;
static int g_warn_emitted = 0;
static bool g_diag_error = false;

void fl_source_register(const char *file, const char *src) {
    if (!file || !src) return;
    for (size_t i = 0; i < g_source_count; i++) {
        if (strcmp(g_sources[i].file, file) == 0) {
            free(g_sources[i].src);
            g_sources[i].src = fl_strdup_n(src, strlen(src));
            return;
        }
    }
    if (g_source_count >= g_source_cap) {
        g_source_cap = g_source_cap == 0 ? 8 : g_source_cap * 2;
        g_sources = (SourceEntry *)fl_realloc(g_sources, g_source_cap * sizeof(SourceEntry));
    }
    g_sources[g_source_count].file = fl_strdup_n(file, strlen(file));
    g_sources[g_source_count].src = fl_strdup_n(src, strlen(src));
    g_source_count++;
}

static const char *fl_source_lookup(const char *file) {
    if (!file) return NULL;
    for (size_t i = 0; i < g_source_count; i++) {
        if (strcmp(g_sources[i].file, file) == 0) return g_sources[i].src;
    }
    return NULL;
}

void fl_source_cache_clear(void) {
    for (size_t i = 0; i < g_source_count; i++) {
        free(g_sources[i].file);
        free(g_sources[i].src);
    }
    free(g_sources);
    g_sources = NULL;
    g_source_count = 0;
    g_source_cap = 0;

    for (size_t i = 0; i < g_warn_count_dedup; i++) {
        free(g_warns[i].file);
        free(g_warns[i].msg);
    }
    free(g_warns);
    g_warns = NULL;
    g_warn_count_dedup = 0;
    g_warn_cap = 0;
}

void fl_diag_set_warnings(bool enabled, bool deny) {
    g_warn_enabled = enabled;
    g_warn_deny = deny;
}

void fl_diag_reset_counts(void) {
    g_warn_emitted = 0;
    g_diag_error = false;
    for (size_t i = 0; i < g_warn_count_dedup; i++) {
        free(g_warns[i].file);
        free(g_warns[i].msg);
    }
    g_warn_count_dedup = 0;
}

int fl_diag_warn_count(void) {
    return g_warn_emitted;
}

bool fl_diag_had_error(void) {
    return g_diag_error;
}

static void print_source_snippet(const char *file, int line, int col, size_t span) {
    if (!file || line <= 0) return;
    const char *src = fl_source_lookup(file);
    if (!src) return;

    int cur_line = 1;
    const char *p = src;
    while (*p && cur_line < line) {
        if (*p == '\r') {
            p++;
            if (*p == '\n') p++;
            cur_line++;
        } else if (*p == '\n') {
            p++;
            cur_line++;
        } else {
            p++;
        }
    }
    if (cur_line != line) return;

    const char *line_start = p;
    const char *line_end = p;
    while (*line_end && *line_end != '\n' && *line_end != '\r') line_end++;
    size_t line_len = (size_t)(line_end - line_start);

    char num_buf[32];
    snprintf(num_buf, sizeof(num_buf), "%d", line);
    size_t num_w = strlen(num_buf);
    if (num_w < 3) num_w = 3;

    fprintf(stderr, " %*d | ", (int)num_w, line);
    fwrite(line_start, 1, line_len, stderr);
    fputc('\n', stderr);

    fprintf(stderr, " %*s | ", (int)num_w, "");
    size_t target_idx = (col > 0) ? (size_t)(col - 1) : 0;
    for (size_t i = 0; i < target_idx; i++) {
        char ch = (i < line_len) ? line_start[i] : ' ';
        fputc(ch == '\t' ? '\t' : ' ', stderr);
    }
    fputc('^', stderr);
    if (span > 1) {
        for (size_t i = 1; i < span; i++) fputc('~', stderr);
    }
    fputc('\n', stderr);
}

static void fl_diag_vprint(const char *kind, const char *file, int line, int col,
                           size_t span, const char *fmt, va_list ap) {
    const char *fname = file ? file : "<input>";
    fprintf(stderr, "%s [%s:%d:%d]: ", kind, fname, line, col);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    print_source_snippet(file, line, col, span);
}

void fl_error(const char *file, int line, int col, const char *fmt, ...) {
    g_diag_error = true;
    va_list ap;
    va_start(ap, fmt);
    fl_diag_vprint("Error", file, line, col, 1, fmt, ap);
    va_end(ap);
}

void fl_error_span(const char *file, int line, int col, size_t span, const char *fmt, ...) {
    g_diag_error = true;
    va_list ap;
    va_start(ap, fmt);
    fl_diag_vprint("Error", file, line, col, span, fmt, ap);
    va_end(ap);
}

static bool warn_already_emitted(const char *file, int line, int col, const char *msg) {
    const char *f = file ? file : "<input>";
    for (size_t i = 0; i < g_warn_count_dedup; i++) {
        if (g_warns[i].line == line && g_warns[i].col == col &&
            strcmp(g_warns[i].file, f) == 0 && strcmp(g_warns[i].msg, msg) == 0) {
            return true;
        }
    }
    if (g_warn_count_dedup >= g_warn_cap) {
        g_warn_cap = g_warn_cap == 0 ? 16 : g_warn_cap * 2;
        g_warns = (WarnEntry *)fl_realloc(g_warns, g_warn_cap * sizeof(WarnEntry));
    }
    g_warns[g_warn_count_dedup].file = fl_strdup_n(f, strlen(f));
    g_warns[g_warn_count_dedup].line = line;
    g_warns[g_warn_count_dedup].col = col;
    g_warns[g_warn_count_dedup].msg = fl_strdup_n(msg, strlen(msg));
    g_warn_count_dedup++;
    return false;
}

static void fl_warn_vprint(const char *file, int line, int col, size_t span, const char *fmt, va_list ap) {
    if (!g_warn_enabled) return;
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (n < 0) return;
    char *msg = (char *)fl_malloc((size_t)n + 1);
    vsnprintf(msg, (size_t)n + 1, fmt, ap);
    if (warn_already_emitted(file, line, col, msg)) {
        free(msg);
        return;
    }
    g_warn_emitted++;
    if (g_warn_deny) g_diag_error = true;
    fprintf(stderr, "%s [%s:%d:%d]: %s\n", g_warn_deny ? "Error" : "Warning",
            file ? file : "<input>", line, col, msg);
    print_source_snippet(file, line, col, span);
    free(msg);
}

void fl_warn(const char *file, int line, int col, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fl_warn_vprint(file, line, col, 1, fmt, ap);
    va_end(ap);
}

void fl_warn_span(const char *file, int line, int col, size_t span, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fl_warn_vprint(file, line, col, span, fmt, ap);
    va_end(ap);
}

void *fl_malloc(size_t size) {
    void *p = malloc(size == 0 ? 1 : size);
    if (!p) {
        fprintf(stderr, "Error: out of memory\n");
        exit(1);
    }
    return p;
}

void *fl_calloc(size_t count, size_t size) {
    void *p = calloc(count == 0 ? 1 : count, size == 0 ? 1 : size);
    if (!p) {
        fprintf(stderr, "Error: out of memory\n");
        exit(1);
    }
    return p;
}

void *fl_realloc(void *ptr, size_t size) {
    void *p = realloc(ptr, size == 0 ? 1 : size);
    if (!p) {
        fprintf(stderr, "Error: out of memory\n");
        exit(1);
    }
    return p;
}

char *fl_strdup_n(const char *s, size_t n) {
    char *copy = (char *)fl_malloc(n + 1);
    if (n > 0) memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

/* ---- File Helpers ---- */

static char *read_file_raw(const char *path, const char *err_file, int err_line, int err_col) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fl_error(err_file ? err_file : path, err_line, err_col,
                 "Cannot open file '%s'", path);
        return NULL;
    }

    size_t cap = 4096;
    size_t len = 0;
    char *buf = (char *)fl_malloc(cap);

    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            buf = (char *)fl_realloc(buf, cap);
        }
        size_t n = fread(buf + len, 1, 4096, fp);
        len += n;
        if (n < 4096) {
            if (ferror(fp)) {
                fclose(fp);
                free(buf);
                fl_error(err_file ? err_file : path, err_line, err_col,
                         "Failed while reading file '%s'", path);
                return NULL;
            }
            break;
        }
    }

    fclose(fp);
    buf[len] = '\0';
    return buf;
}

static bool write_file_raw(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        fl_error(path, 0, 0, "Cannot create file");
        return false;
    }
    bool ok = (fwrite(data, 1, len, fp) == len);
    if (fclose(fp) != 0) ok = false;
    if (!ok) {
        fl_error(path, 0, 0, "Failed while writing file");
        remove(path);
        return false;
    }
    return true;
}

/* ---- Path Normalization & Module Loader ---- */

static bool is_sep(char c) {
    return c == '/' || c == '\\';
}

static bool is_abs_path(const char *p) {
    if (!p || !p[0]) return false;
    if (is_sep(p[0])) return true;
#ifdef _WIN32
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && is_sep(p[2])) return true;
#endif
    return false;
}

static char *dirname_of(const char *path) {
    size_t len = strlen(path);
    size_t i = len;
    while (i > 0 && !is_sep(path[i - 1])) i--;
    if (i == 0) return fl_strdup_n(".", 1);
    if (i == 1 && is_sep(path[0])) return fl_strdup_n("/", 1);
#ifdef _WIN32
    if (i == 3 && isalpha((unsigned char)path[0]) && path[1] == ':') return fl_strdup_n(path, 3);
#endif
    return fl_strdup_n(path, i - 1);
}

static char *normalize_join(const char *base_dir, const char *rel_path) {
    char *joined = NULL;
    if (is_abs_path(rel_path) || !base_dir || strcmp(base_dir, ".") == 0) {
        joined = fl_strdup_n(rel_path, strlen(rel_path));
    } else {
        size_t bl = strlen(base_dir), rl = strlen(rel_path);
        bool need_slash = (bl > 0 && !is_sep(base_dir[bl - 1]));
        joined = (char *)fl_malloc(bl + (need_slash ? 1 : 0) + rl + 1);
        memcpy(joined, base_dir, bl);
        size_t pos = bl;
        if (need_slash) joined[pos++] = '/';
        memcpy(joined + pos, rel_path, rl + 1);
    }

    bool abs = is_sep(joined[0]);
    char drive[4] = {0};
    const char *start = joined;
#ifdef _WIN32
    if (isalpha((unsigned char)joined[0]) && joined[1] == ':') {
        drive[0] = joined[0];
        drive[1] = ':';
        start = joined + 2;
        abs = is_sep(*start);
    }
#endif

    char **segs = NULL;
    size_t count = 0, cap = 0;
    const char *p = start;

    while (*p) {
        while (*p && is_sep(*p)) p++;
        if (!*p) break;
        const char *seg = p;
        while (*p && !is_sep(*p)) p++;
        size_t slen = (size_t)(p - seg);
        if (slen == 1 && seg[0] == '.') continue;
        if (slen == 2 && seg[0] == '.' && seg[1] == '.') {
            if (count > 0 && strcmp(segs[count - 1], "..") != 0) {
                free(segs[--count]);
            } else if (!abs) {
                if (count >= cap) {
                    cap = cap == 0 ? 8 : cap * 2;
                    segs = (char **)fl_realloc(segs, cap * sizeof(char *));
                }
                segs[count++] = fl_strdup_n("..", 2);
            }
            continue;
        }
        if (count >= cap) {
            cap = cap == 0 ? 8 : cap * 2;
            segs = (char **)fl_realloc(segs, cap * sizeof(char *));
        }
        segs[count++] = fl_strdup_n(seg, slen);
    }
    free(joined);

    size_t total = strlen(drive) + (abs ? 1 : 0) + 1;
    for (size_t i = 0; i < count; i++) {
        total += strlen(segs[i]) + (i + 1 < count ? 1 : 0);
    }
    char *out = (char *)fl_malloc(total + 1);
    size_t pos = 0;
    if (drive[0]) { strcpy(out, drive); pos = strlen(drive); }
    if (abs) out[pos++] = '/';
    for (size_t i = 0; i < count; i++) {
        if (i > 0) out[pos++] = '/';
        size_t l = strlen(segs[i]);
        memcpy(out + pos, segs[i], l);
        pos += l;
        free(segs[i]);
    }
    free(segs);
    if (pos == 0) { out[pos++] = '.'; }
    out[pos] = '\0';
    return out;
}

typedef struct {
    char **items;
    size_t count;
    size_t cap;
} StrList;

static void sl_push(StrList *sl, char *s) {
    if (sl->count >= sl->cap) {
        sl->cap = sl->cap == 0 ? 8 : sl->cap * 2;
        sl->items = (char **)fl_realloc(sl->items, sl->cap * sizeof(char *));
    }
    sl->items[sl->count++] = s;
}

static bool sl_contains(const StrList *sl, const char *s) {
    for (size_t i = 0; i < sl->count; i++) {
        if (strcmp(sl->items[i], s) == 0) return true;
    }
    return false;
}

static void sl_free(StrList *sl) {
    for (size_t i = 0; i < sl->count; i++) free(sl->items[i]);
    free(sl->items);
    sl->items = NULL;
    sl->count = 0;
    sl->cap = 0;
}

typedef struct {
    StrList owned_files; /* kept alive so AST node 'file' pointers remain valid */
    StrList loaded;
    StrList loading;
} ModuleLoader;

static void ml_free(ModuleLoader *ml) {
    sl_free(&ml->owned_files);
    sl_free(&ml->loaded);
    sl_free(&ml->loading);
}

static void merge_program_decls(Program *dst, Program *src, bool include_top) {
    for (size_t i = 0; i < src->alias_count; i++) {
        if (dst->alias_count >= dst->alias_cap) {
            dst->alias_cap = dst->alias_cap == 0 ? 8 : dst->alias_cap * 2;
            dst->aliases = (TypeAliasDecl *)fl_realloc(dst->aliases, dst->alias_cap * sizeof(TypeAliasDecl));
        }
        dst->aliases[dst->alias_count++] = src->aliases[i];
    }
    src->alias_count = 0;

    for (size_t i = 0; i < src->const_count; i++) {
        if (dst->const_count >= dst->const_cap) {
            dst->const_cap = dst->const_cap == 0 ? 8 : dst->const_cap * 2;
            dst->consts = (ConstDecl *)fl_realloc(dst->consts, dst->const_cap * sizeof(ConstDecl));
        }
        dst->consts[dst->const_count++] = src->consts[i];
    }
    src->const_count = 0;

    for (size_t i = 0; i < src->global_count; i++) {
        if (dst->global_count >= dst->global_cap) {
            dst->global_cap = dst->global_cap == 0 ? 8 : dst->global_cap * 2;
            dst->globals = (GlobalDecl *)fl_realloc(dst->globals, dst->global_cap * sizeof(GlobalDecl));
        }
        dst->globals[dst->global_count++] = src->globals[i];
    }
    src->global_count = 0;

    for (size_t i = 0; i < src->extern_count; i++) {
        if (dst->extern_count >= dst->extern_cap) {
            dst->extern_cap = dst->extern_cap == 0 ? 4 : dst->extern_cap * 2;
            dst->externs = (ExternDecl *)fl_realloc(dst->externs, dst->extern_cap * sizeof(ExternDecl));
        }
        dst->externs[dst->extern_count++] = src->externs[i];
    }
    src->extern_count = 0;

    for (size_t i = 0; i < src->enum_count; i++) {
        if (dst->enum_count >= dst->enum_cap) {
            dst->enum_cap = dst->enum_cap == 0 ? 4 : dst->enum_cap * 2;
            dst->enums = (EnumDecl *)fl_realloc(dst->enums, dst->enum_cap * sizeof(EnumDecl));
        }
        dst->enums[dst->enum_count++] = src->enums[i];
    }
    src->enum_count = 0;

    for (size_t i = 0; i < src->struct_count; i++) {
        if (dst->struct_count >= dst->struct_cap) {
            dst->struct_cap = dst->struct_cap == 0 ? 4 : dst->struct_cap * 2;
            dst->structs = (StructDecl *)fl_realloc(dst->structs, dst->struct_cap * sizeof(StructDecl));
        }
        dst->structs[dst->struct_count++] = src->structs[i];
    }
    src->struct_count = 0;

    for (size_t i = 0; i < src->iface_count; i++) {
        if (dst->iface_count >= dst->iface_cap) {
            dst->iface_cap = dst->iface_cap == 0 ? 4 : dst->iface_cap * 2;
            dst->ifaces = fl_realloc(dst->ifaces, dst->iface_cap * sizeof(*dst->ifaces));
        }
        dst->ifaces[dst->iface_count++] = src->ifaces[i];
    }
    src->iface_count = 0;

    for (size_t i = 0; i < src->func_count; i++) {
        if (dst->func_count >= dst->func_cap) {
            dst->func_cap = dst->func_cap == 0 ? 8 : dst->func_cap * 2;
            dst->funcs = (FuncDecl *)fl_realloc(dst->funcs, dst->func_cap * sizeof(FuncDecl));
        }
        dst->funcs[dst->func_count++] = src->funcs[i];
    }
    src->func_count = 0;

    for (size_t i = 0; i < src->static_assert_count; i++) {
        if (dst->static_assert_count >= dst->static_assert_cap) {
            dst->static_assert_cap = dst->static_assert_cap == 0 ? 4 : dst->static_assert_cap * 2;
            dst->static_asserts = (StaticAssertDecl *)fl_realloc(dst->static_asserts, dst->static_assert_cap * sizeof(StaticAssertDecl));
        }
        dst->static_asserts[dst->static_assert_count++] = src->static_asserts[i];
    }
    src->static_assert_count = 0;

    for (size_t i = 0; i < src->init_stmts.count; i++) {
        if (dst->init_stmts.count >= dst->init_stmts.cap) {
            dst->init_stmts.cap = dst->init_stmts.cap == 0 ? 8 : dst->init_stmts.cap * 2;
            dst->init_stmts.items = (Stmt **)fl_realloc(dst->init_stmts.items, dst->init_stmts.cap * sizeof(Stmt *));
        }
        dst->init_stmts.items[dst->init_stmts.count++] = src->init_stmts.items[i];
    }
    src->init_stmts.count = 0;

    if (include_top) {
        dst->top_stmts = src->top_stmts;
        src->top_stmts.items = NULL;
        src->top_stmts.count = 0;
        src->top_stmts.cap = 0;
    }
}

static bool load_module(ModuleLoader *ml, const char *path, Program *root,
                        bool is_root, const char *err_file, int err_line, int err_col) {
    char *norm = normalize_join(".", path);

    if (sl_contains(&ml->loading, norm)) {
        /* v2.3: allow circular imports — declarations across modules resolve in multi-pass codegen */
        free(norm);
        return true;
    }
    if (sl_contains(&ml->loaded, norm)) {
        free(norm);
        return true;
    }

    char *owned_name = fl_strdup_n(norm, strlen(norm));
    sl_push(&ml->owned_files, owned_name);

    char *src = read_file_raw(norm, err_file, err_line, err_col);
    if (!src) {
        free(norm);
        return false;
    }
    fl_source_register(owned_name, src);

    sl_push(&ml->loading, fl_strdup_n(norm, strlen(norm)));

    TokenList tokens = {0};
    if (!fl_lex(owned_name, src, &tokens)) {
        free(src);
        free(norm);
        return false;
    }

    Program *mod = fl_parse(owned_name, &tokens);
    fl_tokens_free(&tokens);
    free(src);
    if (!mod) {
        free(norm);
        return false;
    }

    char *dir = dirname_of(norm);
    for (size_t i = 0; i < mod->import_count; i++) {
        char *sub_path = normalize_join(dir, mod->imports[i].path);
        bool ok = load_module(ml, sub_path, root, false,
                              mod->imports[i].file, mod->imports[i].line, mod->imports[i].col);
        free(sub_path);
        if (!ok) {
            free(dir);
            fl_program_free(mod);
            free(norm);
            return false;
        }
    }
    free(dir);

    merge_program_decls(root, mod, is_root);
    fl_program_free(mod);

    if (ml->loading.count > 0) {
        free(ml->loading.items[--ml->loading.count]);
    }
    sl_push(&ml->loaded, norm);
    return true;
}

/* ---- Shell Quoting (pure ISO C99) ---- */

static char *quote_arg(const char *arg) {
    size_t len = strlen(arg);
#ifdef _WIN32
    size_t cap = len * 2 + 3;
    char *out = (char *)fl_malloc(cap);
    size_t j = 0;
    out[j++] = '"';
    for (size_t i = 0; i < len; i++) {
        if (arg[i] == '"') out[j++] = '\\';
        out[j++] = arg[i];
    }
    out[j++] = '"';
    out[j] = '\0';
    return out;
#else
    size_t cap = len * 4 + 3;
    char *out = (char *)fl_malloc(cap);
    size_t j = 0;
    out[j++] = '\'';
    for (size_t i = 0; i < len; i++) {
        if (arg[i] == '\'') {
            out[j++] = '\'';
            out[j++] = '\\';
            out[j++] = '\'';
            out[j++] = '\'';
        } else {
            out[j++] = arg[i];
        }
    }
    out[j++] = '\'';
    out[j] = '\0';
    return out;
#endif
}

/* ---- Temp Directory & File Creation (pure ISO C99) ---- */

static bool try_dir_writable(const char *dir, const char *suffix, char **out_path) {
    if (!dir || dir[0] == '\0') return false;
    size_t dlen = strlen(dir);
    bool need_sep = (dir[dlen - 1] != '/' && dir[dlen - 1] != '\\');
#ifdef _WIN32
    const char sep = '\\';
#else
    const char sep = '/';
#endif
    static unsigned int counter = 0;
    unsigned long ts = (unsigned long)time(NULL);
    unsigned long ck = (unsigned long)clock();

    for (unsigned int attempt = 0; attempt < 64; attempt++) {
        char name[96];
        snprintf(name, sizeof(name), "foolish_%lx_%lx_%u%s",
                 ts, ck, ++counter + attempt, suffix);
        size_t total = dlen + (need_sep ? 1 : 0) + strlen(name) + 1;
        char *path = (char *)fl_malloc(total);
        snprintf(path, total, "%s%s%s", dir, need_sep ? (char[]){sep, '\0'} : "", name);

        FILE *check_fp = fopen(path, "rb");
        if (check_fp) {
            fclose(check_fp);
            free(path);
            continue;
        }
        FILE *create_fp = fopen(path, "wb");
        if (!create_fp) {
            free(path);
            return false;
        }
        fclose(create_fp);
        *out_path = path;
        return true;
    }
    return false;
}

static char *make_temp_file(const char *suffix) {
    char *path = NULL;
#ifdef _WIN32
    if (try_dir_writable(getenv("TEMP"), suffix, &path)) return path;
    if (try_dir_writable(getenv("TMP"), suffix, &path)) return path;
#else
    if (try_dir_writable(getenv("TMPDIR"), suffix, &path)) return path;
    if (try_dir_writable("/tmp", suffix, &path)) return path;
#endif
    if (try_dir_writable(".", suffix, &path)) return path;
    fprintf(stderr, "Error: cannot create temporary file\n");
    return NULL;
}

/* ---- C Compiler Discovery ---- */

static const char *find_c_compiler(void) {
#ifdef _WIN32
    if (system("where gcc >nul 2>&1") == 0) return "gcc";
    if (system("where clang >nul 2>&1") == 0) return "clang";
#else
    if (system("command -v gcc >/dev/null 2>&1") == 0) return "gcc";
    if (system("command -v clang >/dev/null 2>&1") == 0) return "clang";
#endif
    return NULL;
}

static FlTargetKind classify_target(const char *target) {
    if (!target || !target[0]) return FL_TARGET_HOST;
    if (strcmp(target, "uefi-x64") == 0) return FL_TARGET_UEFI_X64;
    if (strcmp(target, "elf-x64") == 0) return FL_TARGET_ELF_X64;
    return FL_TARGET_CUSTOM;
}

#ifdef _WIN32
static int fl_system_cmd(const char *cmd) {
    size_t n = strlen(cmd);
    char *wrapped = (char *)fl_malloc(n + 3);
    wrapped[0] = '"';
    memcpy(wrapped + 1, cmd, n);
    wrapped[n + 1] = '"';
    wrapped[n + 2] = '\0';
    int rc = system(wrapped);
    free(wrapped);
    return rc;
}
#else
static int fl_system_cmd(const char *cmd) {
    return system(cmd);
}
#endif

static bool cc_probe_contains(const char *cc, const char *flag, const char *needle1, const char *needle2) {
    char *tmp = make_temp_file(".probe");
    if (!tmp) return false;
    char *qcc = quote_arg(cc);
    char *qtmp = quote_arg(tmp);
    size_t cl = strlen(qcc) + strlen(flag) + strlen(qtmp) + 32;
    char *cmd = (char *)fl_malloc(cl);
#ifdef _WIN32
    snprintf(cmd, cl, "%s %s > %s 2>&1", qcc, flag, qtmp);
#else
    snprintf(cmd, cl, "%s %s > %s 2>/dev/null", qcc, flag, qtmp);
#endif
    int rc = fl_system_cmd(cmd);
    free(cmd);
    free(qcc);
    free(qtmp);
    bool matched = false;
    if (rc == 0) {
        FILE *fp = fopen(tmp, "rb");
        if (fp) {
            char buf[512];
            size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
            fclose(fp);
            buf[n] = '\0';
            if ((needle1 && strstr(buf, needle1) != NULL) ||
                (needle2 && strstr(buf, needle2) != NULL)) {
                matched = true;
            }
        }
    }
    remove(tmp);
    free(tmp);
    return matched;
}

static bool is_clang_cc(const char *cc) {
    if (!cc || !cc[0]) return false;
    if (strstr(cc, "clang") != NULL) return true;
    return cc_probe_contains(cc, "--version", "clang", "Clang");
}

static bool is_mingw_cc(const char *cc) {
    if (!cc || !cc[0]) return false;
    if (strstr(cc, "mingw") != NULL || strstr(cc, "MINGW") != NULL) return true;
    return cc_probe_contains(cc, "-dumpmachine", "mingw", "MINGW");
}

static char *default_output_name(const char *input, bool emit_c, bool freestanding,
                                 bool compile_only, FlTargetKind target_kind, bool has_ld_script) {
    size_t len = strlen(input);
    const char *ext = ".fooli";
    size_t elen = strlen(ext);
    size_t stem_len = len;

    if (len > elen && strcmp(input + len - elen, ext) == 0) {
        stem_len = len - elen;
    } else {
        const char *dot = NULL;
        for (size_t i = len; i > 0; i--) {
            char c = input[i - 1];
            if (c == '/' || c == '\\') break;
            if (c == '.') { dot = input + i - 1; break; }
        }
        if (dot && dot != input) stem_len = (size_t)(dot - input);
    }

    const char *bin_ext;
    if (emit_c) {
        bin_ext = ".c";
    } else if (compile_only) {
        bin_ext = ".o";
    } else if (target_kind == FL_TARGET_UEFI_X64) {
        bin_ext = ".efi";
    } else if (has_ld_script && (freestanding || target_kind == FL_TARGET_ELF_X64)) {
        bin_ext = ".elf";
    } else if (freestanding) {
        bin_ext = ".o";
    } else {
#ifdef _WIN32
        bin_ext = ".exe";
#else
        bin_ext = "";
#endif
    }
    char *out = (char *)fl_malloc(stem_len + strlen(bin_ext) + 5);
    memcpy(out, input, stem_len);
    strcpy(out + stem_len, bin_ext);
    if (strcmp(out, input) == 0) {
        strcat(out, emit_c ? ".c" : (compile_only || (freestanding && !has_ld_script && target_kind != FL_TARGET_UEFI_X64) ? ".o" : ".out"));
    }
    return out;
}

static bool has_path_sep(const char *p) {
    for (; *p; p++) {
        if (*p == '/' || *p == '\\') return true;
    }
    return false;
}

static int normalize_exit_code(int rc) {
    if (rc == 0) return 0;
    if (rc < 0) return 1;
#ifdef _WIN32
    return rc;
#else
    if ((rc & 0x7f) == 0) return (rc >> 8) & 0xff;
    return 128 + (rc & 0x7f);
#endif
}

/* ---- foolish.toml Config Parser (pure ISO C99) ---- */

typedef struct {
    char *name;
    char *entry;
    char *output;
    char *target;
    char *cc;
    char *linker_script;
    bool freestanding;
    bool has_freestanding;
    char **libs;
    size_t lib_count;
    size_t lib_cap;
    char **cflags;
    size_t cflag_count;
    size_t cflag_cap;
    char **ldflags;
    size_t ldflag_count;
    size_t ldflag_cap;
} FoolishConfig;

static void cfg_free(FoolishConfig *cfg) {
    free(cfg->name);
    free(cfg->entry);
    free(cfg->output);
    free(cfg->target);
    free(cfg->cc);
    free(cfg->linker_script);
    for (size_t i = 0; i < cfg->lib_count; i++) free(cfg->libs[i]);
    free(cfg->libs);
    for (size_t i = 0; i < cfg->cflag_count; i++) free(cfg->cflags[i]);
    free(cfg->cflags);
    for (size_t i = 0; i < cfg->ldflag_count; i++) free(cfg->ldflags[i]);
    free(cfg->ldflags);
    memset(cfg, 0, sizeof(*cfg));
}

static void cfg_push_str(char ***arr, size_t *count, size_t *cap, char *val) {
    if (*count >= *cap) {
        *cap = *cap == 0 ? 4 : *cap * 2;
        *arr = (char **)fl_realloc(*arr, *cap * sizeof(char *));
    }
    (*arr)[(*count)++] = val;
}

static void cfg_add_lib(FoolishConfig *cfg, const char *lib_raw) {
    if (!lib_raw || !lib_raw[0]) return;
    char *flag = NULL;
    if (strncmp(lib_raw, "-l", 2) == 0 && lib_raw[2] != '\0') {
        flag = fl_strdup_n(lib_raw, strlen(lib_raw));
    } else {
        size_t l = strlen(lib_raw);
        flag = (char *)fl_malloc(l + 3);
        flag[0] = '-';
        flag[1] = 'l';
        memcpy(flag + 2, lib_raw, l + 1);
    }
    cfg_push_str(&cfg->libs, &cfg->lib_count, &cfg->lib_cap, flag);
}

static void toml_skip_ws_inline(const char **pp) {
    while (**pp == ' ' || **pp == '\t' || **pp == '\r') (*pp)++;
}

static void toml_skip_ws_and_comments(const char **pp, int *line) {
    for (;;) {
        char c = **pp;
        if (c == ' ' || c == '\t' || c == '\r') { (*pp)++; continue; }
        if (c == '\n') { (*pp)++; (*line)++; continue; }
        if (c == '#') {
            while (**pp && **pp != '\n') (*pp)++;
            continue;
        }
        break;
    }
}

static char *toml_parse_string(const char *path, const char **pp, int *line) {
    char q = **pp;
    if (q != '"' && q != '\'') {
        fl_error(path, *line, 1, "Expected quoted string in foolish.toml");
        return NULL;
    }
    (*pp)++;
    size_t cap = 32, len = 0;
    char *buf = (char *)fl_malloc(cap);
    buf[0] = '\0';
    while (**pp && **pp != q) {
        char c = **pp;
        if (c == '\n' || c == '\r') {
            free(buf);
            fl_error(path, *line, 1, "Unterminated string in foolish.toml");
            return NULL;
        }
        if (q == '"' && c == '\\') {
            (*pp)++;
            char e = **pp;
            if (!e) { free(buf); fl_error(path, *line, 1, "Unterminated escape in foolish.toml"); return NULL; }
            switch (e) {
            case 'n':  c = '\n'; break;
            case 't':  c = '\t'; break;
            case 'r':  c = '\r'; break;
            case '\\': c = '\\'; break;
            case '"':  c = '"';  break;
            default:
                free(buf);
                fl_error(path, *line, 1, "Unknown escape '\\%c' in foolish.toml", e);
                return NULL;
            }
        }
        if (len + 2 > cap) { cap *= 2; buf = (char *)fl_realloc(buf, cap); }
        buf[len++] = c;
        buf[len] = '\0';
        (*pp)++;
    }
    if (**pp != q) {
        free(buf);
        fl_error(path, *line, 1, "Unterminated string in foolish.toml");
        return NULL;
    }
    (*pp)++;
    return buf;
}

static bool load_foolish_toml(const char *path, FoolishConfig *cfg, bool *out_exists) {
    memset(cfg, 0, sizeof(*cfg));
    FILE *check = fopen(path, "rb");
    if (!check) {
        if (out_exists) *out_exists = false;
        return false;
    }
    fclose(check);
    if (out_exists) *out_exists = true;

    char *src = read_file_raw(path, path, 0, 0);
    if (!src) return false;
    fl_source_register(path, src);

    const char *p = src;
    int line = 1;
    while (*p) {
        toml_skip_ws_and_comments(&p, &line);
        if (!*p) break;

        /* Optional [section] header */
        if (*p == '[') {
            p++;
            while (*p && *p != ']' && *p != '\n' && *p != '\r') p++;
            if (*p != ']') {
                fl_error(path, line, 1, "Unterminated section header in foolish.toml");
                goto fail;
            }
            p++;
            toml_skip_ws_inline(&p);
            if (*p == '#') while (*p && *p != '\n') p++;
            if (*p && *p != '\n') {
                fl_error(path, line, 1, "Unexpected trailing characters after section header");
                goto fail;
            }
            continue;
        }

        /* Key */
        const char *kstart = p;
        while (*p && (isalnum((unsigned char)*p) || *p == '_' || *p == '-')) p++;
        size_t klen = (size_t)(p - kstart);
        if (klen == 0) {
            fl_error(path, line, 1, "Expected key in foolish.toml");
            goto fail;
        }
        char *key = fl_strdup_n(kstart, klen);
        toml_skip_ws_inline(&p);
        if (*p != '=') {
            free(key);
            fl_error(path, line, 1, "Expected '=' after key in foolish.toml");
            goto fail;
        }
        p++;
        toml_skip_ws_inline(&p);

        if (strcmp(key, "name") == 0 || strcmp(key, "entry") == 0 || strcmp(key, "output") == 0 ||
            strcmp(key, "target") == 0 || strcmp(key, "cc") == 0 || strcmp(key, "linker_script") == 0) {
            char *val = toml_parse_string(path, &p, &line);
            if (!val) { free(key); goto fail; }
            if (strcmp(key, "name") == 0) { free(cfg->name); cfg->name = val; }
            else if (strcmp(key, "entry") == 0) { free(cfg->entry); cfg->entry = val; }
            else if (strcmp(key, "output") == 0) { free(cfg->output); cfg->output = val; }
            else if (strcmp(key, "target") == 0) { free(cfg->target); cfg->target = val; }
            else if (strcmp(key, "cc") == 0) { free(cfg->cc); cfg->cc = val; }
            else { free(cfg->linker_script); cfg->linker_script = val; }
        } else if (strcmp(key, "freestanding") == 0) {
            if (strncmp(p, "true", 4) == 0 && !isalnum((unsigned char)p[4]) && p[4] != '_') {
                cfg->freestanding = true; cfg->has_freestanding = true; p += 4;
            } else if (strncmp(p, "false", 5) == 0 && !isalnum((unsigned char)p[5]) && p[5] != '_') {
                cfg->freestanding = false; cfg->has_freestanding = true; p += 5;
            } else {
                free(key);
                fl_error(path, line, 1, "Field 'freestanding' must be true or false");
                goto fail;
            }
        } else if (strcmp(key, "libs") == 0 || strcmp(key, "cflags") == 0 || strcmp(key, "ldflags") == 0) {
            if (*p != '[') {
                fl_error(path, line, 1, "Field '%s' must be a string array like [\"...\"]", key);
                free(key);
                goto fail;
            }
            p++;
            for (;;) {
                toml_skip_ws_and_comments(&p, &line);
                if (*p == ']') { p++; break; }
                char *item = toml_parse_string(path, &p, &line);
                if (!item) { free(key); goto fail; }
                if (strcmp(key, "libs") == 0) {
                    cfg_add_lib(cfg, item);
                    free(item);
                } else if (strcmp(key, "cflags") == 0) {
                    cfg_push_str(&cfg->cflags, &cfg->cflag_count, &cfg->cflag_cap, item);
                } else {
                    cfg_push_str(&cfg->ldflags, &cfg->ldflag_count, &cfg->ldflag_cap, item);
                }
                toml_skip_ws_and_comments(&p, &line);
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; break; }
                fl_error(path, line, 1, "Expected ',' or ']' in '%s' array", key);
                free(key);
                goto fail;
            }
        } else {
            /* Skip unknown key value cleanly (string, array, or scalar until newline/comment) */
            if (*p == '"' || *p == '\'') {
                char *ignored = toml_parse_string(path, &p, &line);
                if (!ignored) { free(key); goto fail; }
                free(ignored);
            } else if (*p == '[') {
                int depth = 1; p++;
                while (*p && depth > 0) {
                    if (*p == '"' || *p == '\'') {
                        char *ignored = toml_parse_string(path, &p, &line);
                        if (!ignored) { free(key); goto fail; }
                        free(ignored);
                        continue;
                    }
                    if (*p == '\n') line++;
                    else if (*p == '[') depth++;
                    else if (*p == ']') depth--;
                    p++;
                }
            } else {
                while (*p && *p != '\n' && *p != '\r' && *p != '#') p++;
            }
        }
        free(key);
        toml_skip_ws_inline(&p);
        if (*p == '#') while (*p && *p != '\n') p++;
        if (*p && *p != '\n') {
            fl_error(path, line, 1, "Unexpected trailing characters on line in foolish.toml");
            goto fail;
        }
    }

    free(src);
    if (!cfg->entry || !cfg->entry[0]) {
        fl_error(path, 0, 0, "Missing required field 'entry' in foolish.toml");
        cfg_free(cfg);
        return false;
    }
    return true;

fail:
    free(src);
    cfg_free(cfg);
    return false;
}

static void cmd_append(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t sl = strlen(s);
    if (*len + sl + 2 > *cap) {
        size_t nc = *cap ? *cap : 128;
        while (nc < *len + sl + 2) nc *= 2;
        *buf = (char *)fl_realloc(*buf, nc);
        *cap = nc;
    }
    if (*len > 0) (*buf)[(*len)++] = ' ';
    memcpy(*buf + *len, s, sl);
    *len += sl;
    (*buf)[*len] = '\0';
}

static void cmd_append_quoted(char **buf, size_t *len, size_t *cap, const char *arg) {
    char *q = quote_arg(arg);
    cmd_append(buf, len, cap, q);
    free(q);
}

typedef struct {
    bool emit_c;
    bool check_only;
    bool test_mode;
    bool freestanding;
    bool compile_only;
    bool no_warnings;
    bool deny_warnings;
    const char *cc_override;
    const char *target;
    const char *linker_script;
    const char **link_libs;
    size_t link_count;
    const char **cflags;
    size_t cflag_count;
    const char **ldflags;
    size_t ldflag_count;
    size_t *out_test_count;
} BuildOpts;

static bool compile_to_output(const char *input_path, const char *output_path, const BuildOpts *opts) {
    FlTargetKind target_kind = classify_target(opts->target);
    bool freestanding = opts->freestanding || target_kind == FL_TARGET_UEFI_X64 || target_kind == FL_TARGET_ELF_X64;

    fl_diag_reset_counts();
    fl_diag_set_warnings(!opts->no_warnings, opts->deny_warnings);

    ModuleLoader ml = {0};
    Program *root = (Program *)fl_calloc(1, sizeof(Program));

    if (!load_module(&ml, input_path, root, true, input_path, 0, 0)) {
        fl_program_free(root);
        ml_free(&ml);
        fl_source_cache_clear();
        return false;
    }

    bool need_math = false;
    bool need_threads = false;
    char *c_code = fl_codegen_ex(input_path, root, freestanding, target_kind,
                                 opts->test_mode, &need_math, &need_threads, opts->out_test_count);
    fl_program_free(root);
    ml_free(&ml);
    fl_source_cache_clear();
    if (!c_code || fl_diag_had_error()) {
        free(c_code);
        return false;
    }

    if (opts->check_only) {
        free(c_code);
        return true;
    }

    if (opts->emit_c) {
        bool ok = write_file_raw(output_path, c_code, strlen(c_code));
        free(c_code);
        return ok;
    }

    const char *cc = (opts->cc_override && opts->cc_override[0]) ? opts->cc_override : find_c_compiler();
    if (!cc) {
        fprintf(stderr, "Error: neither 'gcc' nor 'clang' was found in PATH\n");
        free(c_code);
        return false;
    }

    char *tmp_c = make_temp_file(".c");
    if (!tmp_c) {
        free(c_code);
        return false;
    }

    if (!write_file_raw(tmp_c, c_code, strlen(c_code))) {
        remove(tmp_c);
        free(tmp_c);
        free(c_code);
        return false;
    }
    free(c_code);

    bool clang_cc = is_clang_cc(cc);
    bool do_compile_only = opts->compile_only ||
        (freestanding && !opts->linker_script && target_kind != FL_TARGET_UEFI_X64);
    bool has_ld_script = (opts->linker_script && opts->linker_script[0]);

    if (!do_compile_only && target_kind == FL_TARGET_UEFI_X64 && !clang_cc && !is_mingw_cc(cc)) {
        fprintf(stderr,
                "Error: linking PE32+ UEFI executable (.efi) requires '--cc clang' (with lld) "
                "or a MinGW toolchain (e.g. x86_64-w64-mingw32-gcc); '%s' is not a MinGW/Clang compiler. "
                "Use '-c' or '--emit-c' to compile without linking.\n", cc);
        remove(tmp_c);
        free(tmp_c);
        return false;
    }

    bool gcc_elf_baremetal = !clang_cc && freestanding && target_kind != FL_TARGET_UEFI_X64 &&
                             (target_kind == FL_TARGET_ELF_X64 || (!do_compile_only && has_ld_script));

#ifdef _WIN32
    bool has_ld_lld = (system("where ld.lld >nul 2>&1") == 0);
#else
    bool has_ld_lld = (system("command -v ld.lld >/dev/null 2>&1") == 0);
#endif
    bool split_elf_lld = !do_compile_only && freestanding && has_ld_script &&
                         target_kind == FL_TARGET_ELF_X64 && clang_cc && has_ld_lld;

    bool has_lm = false;
    bool has_pthread = false;
    for (size_t i = 0; i < opts->link_count; i++) {
        if (strcmp(opts->link_libs[i], "-lm") == 0) has_lm = true;
        if (strcmp(opts->link_libs[i], "-pthread") == 0 || strcmp(opts->link_libs[i], "-lpthread") == 0) has_pthread = true;
    }
#ifdef _WIN32
    (void)has_lm;
    (void)has_pthread;
    bool auto_lm = false;
    bool auto_pthread = false;
#else
    bool auto_lm = !freestanding && !do_compile_only && need_math && !has_lm;
    bool auto_pthread = !freestanding && need_threads && !has_pthread;
#endif

    char *tmp_o = NULL;
    const char *cc_out = output_path;
    if (split_elf_lld) {
        tmp_o = make_temp_file(".o");
        if (!tmp_o) { remove(tmp_c); free(tmp_c); return false; }
        cc_out = tmp_o;
    }

    char *cmd = NULL;
    size_t clen = 0, ccap = 0;
    cmd_append_quoted(&cmd, &clen, &ccap, cc);
    cmd_append(&cmd, &clen, &ccap, "-std=c99 -O2");

    if (target_kind == FL_TARGET_UEFI_X64) {
        if (clang_cc) cmd_append(&cmd, &clen, &ccap, "--target=x86_64-unknown-windows");
        cmd_append(&cmd, &clen, &ccap, "-mno-red-zone -fno-stack-protector -fshort-wchar");
    } else if (target_kind == FL_TARGET_ELF_X64) {
        if (clang_cc) cmd_append(&cmd, &clen, &ccap, "--target=x86_64-unknown-none-elf");
        else cmd_append(&cmd, &clen, &ccap, "-fno-pie");
        cmd_append(&cmd, &clen, &ccap, "-mno-red-zone -fno-stack-protector");
    } else if (target_kind == FL_TARGET_CUSTOM && opts->target && opts->target[0]) {
        size_t tl = strlen(opts->target) + 10;
        char *tf = (char *)fl_malloc(tl);
        snprintf(tf, tl, "--target=%s", opts->target);
        cmd_append_quoted(&cmd, &clen, &ccap, tf);
        free(tf);
    }

    if (gcc_elf_baremetal && target_kind != FL_TARGET_ELF_X64) {
        cmd_append(&cmd, &clen, &ccap, "-fno-pie");
    }

    if (freestanding) cmd_append(&cmd, &clen, &ccap, "-ffreestanding");
    if (do_compile_only || split_elf_lld) cmd_append(&cmd, &clen, &ccap, "-c");

    for (size_t i = 0; i < opts->cflag_count; i++) {
        cmd_append_quoted(&cmd, &clen, &ccap, opts->cflags[i]);
    }
    if (!freestanding && auto_pthread) cmd_append(&cmd, &clen, &ccap, "-pthread");

    cmd_append_quoted(&cmd, &clen, &ccap, tmp_c);
    cmd_append(&cmd, &clen, &ccap, "-o");
    cmd_append_quoted(&cmd, &clen, &ccap, cc_out);

    if (!do_compile_only && !split_elf_lld) {
        if (freestanding) {
            if (target_kind == FL_TARGET_UEFI_X64) {
                if (clang_cc) {
                    cmd_append(&cmd, &clen, &ccap, "-nostdlib -fuse-ld=lld -Wl,-subsystem:efi_application -Wl,-entry:efi_main");
                } else {
                    cmd_append(&cmd, &clen, &ccap, "-nostdlib -Wl,-subsystem,efi_application -Wl,-e,efi_main");
                }
            }
            if (gcc_elf_baremetal) {
                cmd_append(&cmd, &clen, &ccap, "-no-pie -static -Wl,--build-id=none");
            }
            if (has_ld_script) {
                cmd_append(&cmd, &clen, &ccap, "-T");
                cmd_append_quoted(&cmd, &clen, &ccap, opts->linker_script);
                cmd_append(&cmd, &clen, &ccap, "-nostdlib");
            }
        } else {
            if (auto_lm) cmd_append(&cmd, &clen, &ccap, "-lm");
            for (size_t i = 0; i < opts->link_count; i++) {
                cmd_append_quoted(&cmd, &clen, &ccap, opts->link_libs[i]);
            }
        }
        for (size_t i = 0; i < opts->ldflag_count; i++) {
            cmd_append_quoted(&cmd, &clen, &ccap, opts->ldflags[i]);
        }
    }

    int rc = fl_system_cmd(cmd);
    free(cmd);
    remove(tmp_c);
    free(tmp_c);

    if (rc != 0) {
        if (tmp_o) { remove(tmp_o); free(tmp_o); }
        fprintf(stderr, "Error: native compilation with '%s' failed\n", cc);
        return false;
    }

    if (split_elf_lld) {
        char *lcmd = NULL;
        size_t llen = 0, lcap = 0;
        cmd_append(&lcmd, &llen, &lcap, "ld.lld -T");
        cmd_append_quoted(&lcmd, &llen, &lcap, opts->linker_script);
        cmd_append_quoted(&lcmd, &llen, &lcap, tmp_o);
        cmd_append(&lcmd, &llen, &lcap, "-o");
        cmd_append_quoted(&lcmd, &llen, &lcap, output_path);
        for (size_t i = 0; i < opts->ldflag_count; i++) {
            if (strncmp(opts->ldflags[i], "-fuse-ld=", 9) == 0 ||
                strcmp(opts->ldflags[i], "-nostdlib") == 0) continue;
            if (strncmp(opts->ldflags[i], "-Wl,", 4) == 0) {
                cmd_append_quoted(&lcmd, &llen, &lcap, opts->ldflags[i] + 4);
            } else {
                cmd_append_quoted(&lcmd, &llen, &lcap, opts->ldflags[i]);
            }
        }
        rc = fl_system_cmd(lcmd);
        free(lcmd);
        remove(tmp_o);
        free(tmp_o);
        if (rc != 0) {
            fprintf(stderr, "Error: linking with 'ld.lld' failed\n");
            return false;
        }
    }
    return true;
}

static void print_usage(void) {
    fprintf(stderr,
        "Foolish compiler v" FOOLISH_VERSION "\n"
        "Usage:\n"
        "  foolish --version | -V\n"
        "  foolish build [file.fooli] [-o out] [--emit-c] [--freestanding] [-c]\n"
        "                [--cc <compiler>] [--target <uefi-x64|elf-x64|triple>]\n"
        "                [--linker-script <file.ld>] [--cflag <f>...] [--ldflag <f>...] [-l<lib>...]\n"
        "                [--deny-warnings] [--no-warnings]\n"
        "  foolish check [file.fooli] [--freestanding] [--target <uefi-x64|elf-x64|triple>]\n"
        "                [--deny-warnings] [--no-warnings]\n"
        "  foolish run [--deny-warnings] [--no-warnings] [file.fooli | --] [args...]\n"
        "  foolish test [file.fooli | dir] [--deny-warnings] [--no-warnings]\n");
}

static bool path_exists(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return stat(path, &st) == 0;
#endif
}

static bool path_is_dir(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static bool is_test_fooli_name(const char *name) {
    const char *suf = "_test.fooli";
    size_t nl = strlen(name), sl = strlen(suf);
    return nl > sl && strcmp(name + nl - sl, suf) == 0;
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static void collect_test_files(const char *dir, StrList *out, int depth) {
    if (depth > 32) return;
#ifdef _WIN32
    size_t dl = strlen(dir);
    char *pat = (char *)fl_malloc(dl + 3);
    snprintf(pat, dl + 3, "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0 ||
            strcmp(fd.cFileName, ".git") == 0) continue;
        char *full = normalize_join(dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            collect_test_files(full, out, depth + 1);
            free(full);
        } else if (is_test_fooli_name(fd.cFileName)) {
            if (!sl_contains(out, full)) sl_push(out, full);
            else free(full);
        } else {
            free(full);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 ||
            strcmp(e->d_name, ".git") == 0) continue;
        char *full = normalize_join(dir, e->d_name);
        if (path_is_dir(full)) {
            collect_test_files(full, out, depth + 1);
            free(full);
        } else if (is_test_fooli_name(e->d_name)) {
            if (!sl_contains(out, full)) sl_push(out, full);
            else free(full);
        } else {
            free(full);
        }
    }
    closedir(d);
#endif
}

static int run_single_test_file(const char *path, const FoolishConfig *cfg_opt,
                                bool no_warnings, bool deny_warnings) {
#ifdef _WIN32
    const char *bin_suffix = ".exe";
#else
    const char *bin_suffix = "";
#endif
    char *tmp_bin = make_temp_file(bin_suffix);
    if (!tmp_bin) return 1;

    BuildOpts topts = {0};
    topts.test_mode = true;
    topts.no_warnings = no_warnings;
    topts.deny_warnings = deny_warnings;
    if (cfg_opt) {
        topts.cc_override = cfg_opt->cc;
        topts.link_libs = (const char **)cfg_opt->libs;
        topts.link_count = cfg_opt->lib_count;
        topts.cflags = (const char **)cfg_opt->cflags;
        topts.cflag_count = cfg_opt->cflag_count;
        topts.ldflags = (const char **)cfg_opt->ldflags;
        topts.ldflag_count = cfg_opt->ldflag_count;
    }

    size_t test_count = 0;
    topts.out_test_count = &test_count;
    if (!compile_to_output(path, tmp_bin, &topts)) {
        remove(tmp_bin);
        free(tmp_bin);
        return 1;
    }

    char *run_path = NULL;
    if (!has_path_sep(tmp_bin)) {
        run_path = (char *)fl_malloc(strlen(tmp_bin) + 3);
        snprintf(run_path, strlen(tmp_bin) + 3, "./%s", tmp_bin);
    } else {
        run_path = fl_strdup_n(tmp_bin, strlen(tmp_bin));
    }
    char *q_bin = quote_arg(run_path);
    free(run_path);
    fflush(stdout);
    int rc = fl_system_cmd(q_bin);
    free(q_bin);
    remove(tmp_bin);
    free(tmp_bin);
    return normalize_exit_code(rc);
}

static void ptr_list_push(const char ***arr, size_t *count, size_t *cap, const char *val) {
    if (*count >= *cap) {
        *cap = *cap == 0 ? 4 : *cap * 2;
        *arr = (const char **)fl_realloc(*arr, *cap * sizeof(const char *));
    }
    (*arr)[(*count)++] = val;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    const char *cmd = argv[1];

    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("Foolish %s\n", FOOLISH_VERSION);
        return 0;
    }

    if (strcmp(cmd, "build") == 0) {
        const char *input = NULL;
        const char *output = NULL;
        const char *cc_override = NULL;
        const char *target = NULL;
        const char *linker_script = NULL;
        bool emit_c = false;
        bool freestanding = false;
        bool compile_only = false;
        bool no_warnings = false;
        bool deny_warnings = false;
        const char **link_libs = NULL;
        size_t link_count = 0, link_cap = 0;
        const char **cflags = NULL;
        size_t cflag_count = 0, cflag_cap = 0;
        const char **ldflags = NULL;
        size_t ldflag_count = 0, ldflag_cap = 0;
        FoolishConfig cfg = {0};

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing output path after '-o'\n"); goto build_arg_err; }
                output = argv[++i];
            } else if (strcmp(argv[i], "--emit-c") == 0) {
                emit_c = true;
            } else if (strcmp(argv[i], "--freestanding") == 0) {
                freestanding = true;
            } else if (strcmp(argv[i], "-c") == 0) {
                compile_only = true;
            } else if (strcmp(argv[i], "--no-warnings") == 0) {
                no_warnings = true;
                deny_warnings = false;
            } else if (strcmp(argv[i], "--deny-warnings") == 0) {
                deny_warnings = true;
                no_warnings = false;
            } else if (strcmp(argv[i], "--cc") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing compiler after '--cc'\n"); goto build_arg_err; }
                cc_override = argv[++i];
            } else if (strcmp(argv[i], "--target") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing target after '--target'\n"); goto build_arg_err; }
                target = argv[++i];
            } else if (strcmp(argv[i], "--linker-script") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing path after '--linker-script'\n"); goto build_arg_err; }
                linker_script = argv[++i];
            } else if (strcmp(argv[i], "--cflag") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing flag after '--cflag'\n"); goto build_arg_err; }
                ptr_list_push(&cflags, &cflag_count, &cflag_cap, argv[++i]);
            } else if (strcmp(argv[i], "--ldflag") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing flag after '--ldflag'\n"); goto build_arg_err; }
                ptr_list_push(&ldflags, &ldflag_count, &ldflag_cap, argv[++i]);
            } else if (strncmp(argv[i], "-l", 2) == 0 && argv[i][2] != '\0') {
                ptr_list_push(&link_libs, &link_count, &link_cap, argv[i]);
            } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
                fprintf(stderr, "Error: unknown option '%s'\n", argv[i]);
                print_usage();
                goto build_arg_err;
            } else if (!input) {
                input = argv[i];
            } else {
                fprintf(stderr, "Error: unexpected extra argument '%s'\n", argv[i]);
                print_usage();
                goto build_arg_err;
            }
        }

        const char **final_libs = NULL;
        size_t final_lib_count = 0;
        const char **final_cflags = NULL;
        size_t final_cflag_count = 0;
        const char **final_ldflags = NULL;
        size_t final_ldflag_count = 0;
        char *owned_out = NULL;

        if (!input) {
            bool exists = false;
            if (!load_foolish_toml("foolish.toml", &cfg, &exists)) {
                fl_source_cache_clear();
                if (!exists) {
                    fprintf(stderr, "Error: missing input file and 'foolish.toml' not found in current directory\n");
                    print_usage();
                }
                goto build_arg_err;
            }
            fl_source_cache_clear();
            input = cfg.entry;
            if (!freestanding && cfg.has_freestanding) freestanding = cfg.freestanding;
            if (!cc_override && cfg.cc) cc_override = cfg.cc;
            if (!target && cfg.target) target = cfg.target;
            if (!linker_script && cfg.linker_script) linker_script = cfg.linker_script;

            FlTargetKind tk = classify_target(target);
            bool eff_fs = freestanding || tk == FL_TARGET_UEFI_X64 || tk == FL_TARGET_ELF_X64;

            if (!output) {
                if (cfg.output && cfg.output[0]) {
                    if (emit_c) {
                        owned_out = (char *)fl_malloc(strlen(cfg.output) + 3);
                        sprintf(owned_out, "%s.c", cfg.output);
                        output = owned_out;
                    } else if ((compile_only || (eff_fs && !linker_script && tk != FL_TARGET_UEFI_X64)) &&
                               !has_path_sep(cfg.output) && !strchr(cfg.output, '.')) {
                        owned_out = default_output_name(cfg.output, false, eff_fs, compile_only, tk, linker_script != NULL);
                        output = owned_out;
                    } else {
                        output = cfg.output;
                    }
                } else if (cfg.name && cfg.name[0]) {
                    owned_out = default_output_name(cfg.name, emit_c, eff_fs, compile_only, tk, linker_script != NULL);
                    output = owned_out;
                }
            }
            final_lib_count = cfg.lib_count + link_count;
            if (final_lib_count > 0) {
                final_libs = (const char **)fl_malloc(final_lib_count * sizeof(const char *));
                for (size_t i = 0; i < cfg.lib_count; i++) final_libs[i] = cfg.libs[i];
                for (size_t i = 0; i < link_count; i++) final_libs[cfg.lib_count + i] = link_libs[i];
            }
            final_cflag_count = cfg.cflag_count + cflag_count;
            if (final_cflag_count > 0) {
                final_cflags = (const char **)fl_malloc(final_cflag_count * sizeof(const char *));
                for (size_t i = 0; i < cfg.cflag_count; i++) final_cflags[i] = cfg.cflags[i];
                for (size_t i = 0; i < cflag_count; i++) final_cflags[cfg.cflag_count + i] = cflags[i];
            }
            final_ldflag_count = cfg.ldflag_count + ldflag_count;
            if (final_ldflag_count > 0) {
                final_ldflags = (const char **)fl_malloc(final_ldflag_count * sizeof(const char *));
                for (size_t i = 0; i < cfg.ldflag_count; i++) final_ldflags[i] = cfg.ldflags[i];
                for (size_t i = 0; i < ldflag_count; i++) final_ldflags[cfg.ldflag_count + i] = ldflags[i];
            }
        } else {
            final_libs = link_libs; final_lib_count = link_count;
            final_cflags = cflags; final_cflag_count = cflag_count;
            final_ldflags = ldflags; final_ldflag_count = ldflag_count;
        }

        FlTargetKind tk = classify_target(target);
        bool eff_fs = freestanding || tk == FL_TARGET_UEFI_X64 || tk == FL_TARGET_ELF_X64;
        if (!output) {
            owned_out = default_output_name(input, emit_c, eff_fs, compile_only, tk, linker_script != NULL);
            output = owned_out;
        }

        BuildOpts bopts = {0};
        bopts.emit_c = emit_c;
        bopts.freestanding = eff_fs;
        bopts.compile_only = compile_only;
        bopts.no_warnings = no_warnings;
        bopts.deny_warnings = deny_warnings;
        bopts.cc_override = cc_override;
        bopts.target = target;
        bopts.linker_script = linker_script;
        bopts.link_libs = final_libs;
        bopts.link_count = final_lib_count;
        bopts.cflags = final_cflags;
        bopts.cflag_count = final_cflag_count;
        bopts.ldflags = final_ldflags;
        bopts.ldflag_count = final_ldflag_count;

        bool ok = compile_to_output(input, output, &bopts);
        if (final_libs != link_libs) free(final_libs);
        if (final_cflags != cflags) free(final_cflags);
        if (final_ldflags != ldflags) free(final_ldflags);
        free(owned_out);
        free(link_libs);
        free(cflags);
        free(ldflags);
        cfg_free(&cfg);
        return ok ? 0 : 1;

    build_arg_err:
        free(link_libs);
        free(cflags);
        free(ldflags);
        cfg_free(&cfg);
        return 1;
    }

    if (strcmp(cmd, "check") == 0) {
        const char *input = NULL;
        const char *target = NULL;
        bool freestanding = false;
        bool no_warnings = false;
        bool deny_warnings = false;
        FoolishConfig cfg = {0};

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--freestanding") == 0) {
                freestanding = true;
            } else if (strcmp(argv[i], "--no-warnings") == 0) {
                no_warnings = true;
                deny_warnings = false;
            } else if (strcmp(argv[i], "--deny-warnings") == 0) {
                deny_warnings = true;
                no_warnings = false;
            } else if (strcmp(argv[i], "--target") == 0) {
                if (i + 1 >= argc) { fprintf(stderr, "Error: missing target after '--target'\n"); cfg_free(&cfg); return 1; }
                target = argv[++i];
            } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
                fprintf(stderr, "Error: unknown option '%s'\n", argv[i]);
                print_usage();
                cfg_free(&cfg);
                return 1;
            } else if (!input) {
                input = argv[i];
            } else {
                fprintf(stderr, "Error: unexpected extra argument '%s'\n", argv[i]);
                print_usage();
                cfg_free(&cfg);
                return 1;
            }
        }

        if (!input) {
            bool exists = false;
            if (!load_foolish_toml("foolish.toml", &cfg, &exists)) {
                fl_source_cache_clear();
                if (!exists) {
                    fprintf(stderr, "Error: missing input file and 'foolish.toml' not found in current directory\n");
                    print_usage();
                }
                return 1;
            }
            input = cfg.entry;
            if (!freestanding && cfg.has_freestanding) freestanding = cfg.freestanding;
            if (!target && cfg.target) target = cfg.target;
        }

        FlTargetKind tk = classify_target(target);
        bool eff_fs = freestanding || tk == FL_TARGET_UEFI_X64 || tk == FL_TARGET_ELF_X64;

        BuildOpts copts = {0};
        copts.check_only = true;
        copts.freestanding = eff_fs;
        copts.target = target;
        copts.no_warnings = no_warnings;
        copts.deny_warnings = deny_warnings;

        bool ok = compile_to_output(input, NULL, &copts);
        cfg_free(&cfg);
        return ok ? 0 : 1;
    }

    if (strcmp(cmd, "test") == 0) {
        const char *target_path = NULL;
        bool no_warnings = false;
        bool deny_warnings = false;

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--no-warnings") == 0) {
                no_warnings = true;
                deny_warnings = false;
            } else if (strcmp(argv[i], "--deny-warnings") == 0) {
                deny_warnings = true;
                no_warnings = false;
            } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
                fprintf(stderr, "Error: unknown option '%s'\n", argv[i]);
                print_usage();
                return 1;
            } else if (!target_path) {
                target_path = argv[i];
            } else {
                fprintf(stderr, "Error: unexpected extra argument '%s'\n", argv[i]);
                print_usage();
                return 1;
            }
        }

        if (target_path) {
            if (!path_exists(target_path)) {
                fprintf(stderr, "Error: path '%s' not found\n", target_path);
                return 1;
            }
            if (!path_is_dir(target_path)) {
                return run_single_test_file(target_path, NULL, no_warnings, deny_warnings);
            }
            StrList files = {0};
            collect_test_files(target_path, &files, 0);
            if (files.count == 0) {
                fprintf(stderr, "Error: no '*_test.fooli' files found in '%s'\n", target_path);
                sl_free(&files);
                return 1;
            }
            qsort(files.items, files.count, sizeof(char *), cmp_str_ptr);
            int files_passed = 0, files_failed = 0;
            for (size_t i = 0; i < files.count; i++) {
                printf("Running %s\n", files.items[i]);
                int rc = run_single_test_file(files.items[i], NULL, no_warnings, deny_warnings);
                if (rc == 0) files_passed++;
                else files_failed++;
            }
            printf("Summary: %d file(s) passed, %d file(s) failed\n", files_passed, files_failed);
            sl_free(&files);
            return files_failed > 0 ? 1 : 0;
        }

        /* No path specified: check foolish.toml first, else scan '.' and 'tests/' */
        FoolishConfig cfg = {0};
        bool exists = false;
        if (load_foolish_toml("foolish.toml", &cfg, &exists)) {
            fl_source_cache_clear();
            if (cfg.freestanding || classify_target(cfg.target) == FL_TARGET_UEFI_X64 ||
                classify_target(cfg.target) == FL_TARGET_ELF_X64) {
                fprintf(stderr, "Error: cannot 'test' a freestanding project\n");
                cfg_free(&cfg);
                return 1;
            }
            int rc = run_single_test_file(cfg.entry, &cfg, no_warnings, deny_warnings);
            cfg_free(&cfg);
            return rc;
        }
        fl_source_cache_clear();
        if (exists) {
            return 1; /* foolish.toml existed but failed to parse */
        }

        StrList files = {0};
        collect_test_files(".", &files, 0);
        if (path_is_dir("tests")) collect_test_files("tests", &files, 0);
        if (files.count == 0) {
            fprintf(stderr, "Error: no 'foolish.toml' or '*_test.fooli' files found in '.' or 'tests/'\n");
            sl_free(&files);
            return 1;
        }
        qsort(files.items, files.count, sizeof(char *), cmp_str_ptr);
        int files_passed = 0, files_failed = 0;
        for (size_t i = 0; i < files.count; i++) {
            printf("Running %s\n", files.items[i]);
            int rc = run_single_test_file(files.items[i], NULL, no_warnings, deny_warnings);
            if (rc == 0) files_passed++;
            else files_failed++;
        }
        printf("Summary: %d file(s) passed, %d file(s) failed\n", files_passed, files_failed);
        sl_free(&files);
        return files_failed > 0 ? 1 : 0;
    }

    if (strcmp(cmd, "run") == 0) {
        FoolishConfig cfg = {0};
        const char *input = NULL;
        int args_start = 3;
        bool no_warnings = false;
        bool deny_warnings = false;
        const char **link_libs = NULL;
        size_t link_count = 0;

        int arg_i = 2;
        while (arg_i < argc) {
            if (strcmp(argv[arg_i], "--no-warnings") == 0) {
                no_warnings = true;
                deny_warnings = false;
                arg_i++;
            } else if (strcmp(argv[arg_i], "--deny-warnings") == 0) {
                deny_warnings = true;
                no_warnings = false;
                arg_i++;
            } else {
                break;
            }
        }

        if (arg_i >= argc || strcmp(argv[arg_i], "--") == 0) {
            bool exists = false;
            if (!load_foolish_toml("foolish.toml", &cfg, &exists)) {
                fl_source_cache_clear();
                if (!exists) {
                    fprintf(stderr, "Error: 'run' expects an input file (or 'foolish.toml' in current directory)\n");
                    print_usage();
                }
                return 1;
            }
            if (cfg.freestanding || classify_target(cfg.target) == FL_TARGET_UEFI_X64 || classify_target(cfg.target) == FL_TARGET_ELF_X64) {
                fprintf(stderr, "Error: cannot 'run' a freestanding project (use 'foolish build')\n");
                fl_source_cache_clear();
                cfg_free(&cfg);
                return 1;
            }
            input = cfg.entry;
            args_start = (arg_i >= argc) ? argc : arg_i + 1;
            if (cfg.lib_count > 0) {
                link_libs = (const char **)fl_malloc(cfg.lib_count * sizeof(const char *));
                for (size_t i = 0; i < cfg.lib_count; i++) link_libs[i] = cfg.libs[i];
                link_count = cfg.lib_count;
            }
        } else {
            input = argv[arg_i];
            args_start = arg_i + 1;
        }
#ifdef _WIN32
        const char *bin_suffix = ".exe";
#else
        const char *bin_suffix = "";
#endif
        char *tmp_bin = make_temp_file(bin_suffix);
        if (!tmp_bin) { free(link_libs); cfg_free(&cfg); return 1; }

        BuildOpts ropts = {0};
        ropts.no_warnings = no_warnings;
        ropts.deny_warnings = deny_warnings;
        ropts.cc_override = cfg.cc;
        ropts.link_libs = link_libs;
        ropts.link_count = link_count;
        ropts.cflags = (const char **)cfg.cflags;
        ropts.cflag_count = cfg.cflag_count;
        ropts.ldflags = (const char **)cfg.ldflags;
        ropts.ldflag_count = cfg.ldflag_count;

        if (!compile_to_output(input, tmp_bin, &ropts)) {
            free(link_libs);
            cfg_free(&cfg);
            remove(tmp_bin);
            free(tmp_bin);
            return 1;
        }
        free(link_libs);
        cfg_free(&cfg);

        char *run_path = NULL;
        if (!has_path_sep(tmp_bin)) {
            run_path = (char *)fl_malloc(strlen(tmp_bin) + 3);
            snprintf(run_path, strlen(tmp_bin) + 3, "./%s", tmp_bin);
        } else {
            run_path = fl_strdup_n(tmp_bin, strlen(tmp_bin));
        }

        char *q_bin = quote_arg(run_path);
        free(run_path);

        size_t cmd_len = strlen(q_bin) + 1;
        char **q_args = NULL;
        int extra = argc - args_start;
        if (extra > 0) {
            q_args = (char **)fl_calloc((size_t)extra, sizeof(char *));
            for (int i = 0; i < extra; i++) {
                q_args[i] = quote_arg(argv[args_start + i]);
                cmd_len += 1 + strlen(q_args[i]);
            }
        }

        char *run_cmd = (char *)fl_malloc(cmd_len);
        strcpy(run_cmd, q_bin);
        free(q_bin);
        for (int i = 0; i < extra; i++) {
            strcat(run_cmd, " ");
            strcat(run_cmd, q_args[i]);
            free(q_args[i]);
        }
        free(q_args);

        int rc = fl_system_cmd(run_cmd);
        free(run_cmd);
        remove(tmp_bin);
        free(tmp_bin);

        return normalize_exit_code(rc);
    }

    fprintf(stderr, "Error: unknown command '%s'\n", cmd);
    print_usage();
    return 1;
}
