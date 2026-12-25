#include "foolish.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Dynamic String Buffer ---- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_reserve(StrBuf *sb, size_t extra) {
    if (sb->len + extra + 1 > sb->cap) {
        size_t new_cap = sb->cap == 0 ? 256 : sb->cap;
        while (new_cap < sb->len + extra + 1) new_cap *= 2;
        sb->data = (char *)fl_realloc(sb->data, new_cap);
        sb->cap = new_cap;
    }
}

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    sb_reserve(sb, n);
    if (n > 0) {
        memcpy(sb->data + sb->len, s, n);
        sb->len += n;
    }
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

static void sb_append_char(StrBuf *sb, char c) {
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

static void sb_printf(StrBuf *sb, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        fprintf(stderr, "Internal error: formatting failed\n");
        exit(1);
    }
    sb_reserve(sb, (size_t)n);
    vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    sb->len += (size_t)n;
}

static void sb_free(StrBuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static void sb_append_cstr_body(StrBuf *sb, const char *s, size_t len, bool escape_percent) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '\\': sb_append(sb, "\\\\"); break;
        case '"':  sb_append(sb, "\\\""); break;
        case '\n': sb_append(sb, "\\n");  break;
        case '\r': sb_append(sb, "\\r");  break;
        case '\t': sb_append(sb, "\\t");  break;
        case '%':
            if (escape_percent) sb_append(sb, "%%");
            else sb_append_char(sb, '%');
            break;
        default:
            if (c < 0x20 || c == 0x7F) sb_printf(sb, "\\%03o", (unsigned int)c);
            else sb_append_char(sb, (char)c);
            break;
        }
    }
}

/* ---- Compile-Time Constant Value ---- */

typedef struct {
    Type *type;
    bool is_u64;
    uint64_t uval;
    int64_t ival;
    double fval;
    bool bval;
    char *sval;
} ConstVal;

/* ---- Registered Runtime Type Entries ---- */

enum {
    LIST_OP_NEW     = 1u << 0,
    LIST_OP_OF      = 1u << 1,
    LIST_OP_PUSH    = 1u << 2,
    LIST_OP_POP     = 1u << 3,
    LIST_OP_AT      = 1u << 4,
    LIST_OP_SORT    = 1u << 5,
    LIST_OP_REVERSE = 1u << 6,
    LIST_OP_SLICE   = 1u << 7,
    LIST_OP_CLEAR   = 1u << 8,
    LIST_OP_SORT_BY = 1u << 9
};

enum {
    MAP_OP_NEW   = 1u << 0,
    MAP_OP_SET   = 1u << 1,
    MAP_OP_GET   = 1u << 2,
    MAP_OP_HAS   = 1u << 3,
    MAP_OP_DEL   = 1u << 4,
    MAP_OP_KEYS  = 1u << 5,
    MAP_OP_CLEAR = 1u << 6
};

typedef struct {
    Type *type;
    char *key;
    unsigned int ops;
} ListReg;

typedef struct {
    Type *type;
    char *key;
    bool need_at;
    bool emitted;
} FixedArrReg;

typedef struct {
    Type *type;
    char *key;
    unsigned int ops;
} MapReg;

typedef struct {
    Type *type;
    char *key;
    bool need_chk;
} FnTypeReg;

typedef struct {
    Type *type;
    char *key;
    bool emitted;
} TupleReg;

typedef struct {
    bool has_flag;
    unsigned int flag_id;
    char *code;
} DeferEntry;

typedef struct {
    char *c_name;
    Type *type;
} HoistVar;

typedef struct {
    StrBuf hoist;
    DeferEntry *defers;
    size_t defer_count;
    size_t defer_cap;
    HoistVar *hvars;
    size_t hvar_count;
    size_t hvar_cap;
    unsigned int frame_id;
    int entry_zone_depth;
} TryDeferCtx;

typedef struct {
    char *name;
    char *c_name;
    Type *type;
    bool is_ref;   /* true for 'self' inside a raw struct method */
    bool is_param; /* true for function/method parameters and internal temps */
    bool used;
    const char *file;
    int line;
    int col;
    int zone_depth; /* compile-time zone depth relative to function entry */
} VarSym;

typedef struct {
    VarSym *vars;
    size_t count;
    size_t cap;
    DeferEntry *defers;
    size_t defer_count;
    size_t defer_cap;
    bool is_zone;
    bool is_zone_expr;
    unsigned int zone_id;
    Type *zone_ret_type; /* inferred from first 'keep' in zone expression */
    int zone_entry_try_depth;
} Scope;

typedef struct {
    char *name;
    int try_depth;
    int try_id;
    int defer_count;
    int zone_depth;
    int line;
    int col;
} LabelSym;

typedef struct {
    int tmpl_idx;
    Type **args;
    size_t arg_count;
    int concrete_idx;
    const char *inst_file;
    int inst_line;
    int inst_col;
} GenInst;

typedef struct {
    uint16_t *units;
    size_t unit_count;
} U16Lit;

typedef struct {
    const char *file;
    const Program *prog;
    bool freestanding;
    bool test_mode;
    FlTargetKind target_kind;
    bool prog_has_try;
    bool need_abi_macros;
    StrBuf static_assert_buf;
    unsigned int sa_id;
    U16Lit *u16_lits;
    size_t u16_lit_count;
    size_t u16_lit_cap;

    /* Concrete structs/unions & functions (non-generic + monomorphized + lambdas) */
    StructDecl *structs;
    size_t struct_count;
    size_t struct_cap;
    bool *struct_need_new;
    bool *struct_need_cons;
    bool *struct_emitted;
    bool *struct_methods_done;

    FuncDecl *funcs;
    size_t func_count;
    size_t func_cap;
    bool *func_body_done;

    /* Generic templates (borrowed pointers into prog) */
    const StructDecl **gen_structs;
    size_t gen_struct_count;
    const FuncDecl **gen_funcs;
    size_t gen_func_count;

    GenInst *gen_struct_insts;
    size_t gen_struct_inst_count;
    size_t gen_struct_inst_cap;
    GenInst *gen_func_insts;
    size_t gen_func_inst_count;
    size_t gen_func_inst_cap;

    /* Compiled lambda definitions & capture-check stack */
    StrBuf lambda_defs;
    unsigned int lambda_id;
    const Scope *outer_scopes[16];
    size_t outer_scope_counts[16];
    int outer_scope_depth;

    ConstVal *const_vals;
    ConstVal *global_inits;
    bool *global_has_init;

    Scope *scopes;
    size_t scope_count;
    size_t scope_cap;

    TryDeferCtx *td_stack[64];
    int td_depth;

    LabelSym *labels;
    size_t label_count;
    size_t label_cap;

    ListReg *lists;
    size_t list_count;
    size_t list_cap;

    FixedArrReg *farrs;
    size_t farr_count;
    size_t farr_cap;

    MapReg *maps;
    size_t map_count;
    size_t map_cap;

    FnTypeReg *fntypes;
    size_t fntype_count;
    size_t fntype_cap;

    TupleReg *tuples;
    size_t tuple_count;
    size_t tuple_cap;

    bool *alias_resolving;
    bool *alias_resolved;

    bool *enum_need_name;

    Type *current_ret;
    const StructDecl *current_struct;
    bool in_func;
    bool func_has_try;
    bool has_any_try;

    int try_depth;
    int try_id_stack[64];
    int next_try_id;

    int loop_depth;
    int loop_try_stack[64];
    size_t loop_scope_stack[64];

    int zone_depth;
    unsigned int zone_id_stack[64]; /* zone_id_stack[1..zone_depth] */
    StrBuf *pre_stmts;
    bool stmt_tm_active;
    unsigned int stmt_tm_id;

    StructDecl mem_stats_decl;
    FieldDecl mem_stats_fields[8];

    int active_defer_count;
    int indent;
    unsigned int tmp_id;
    unsigned int var_id;
    unsigned int defer_id;
    bool had_error;

    /* FTM telemetry & utilities */
    bool need_mem_stats;
    bool need_mem_collect;
    bool need_mem_auto_gc;
    bool need_clear;

    /* v0.8 JSON & Threads */
    bool need_json;
    bool need_threads;

    /* Conditional runtime helper flags */
    bool need_throw;
    bool need_ask_int;
    bool need_ask_float;
    bool need_ask_bool;
    bool need_ask_str;
    bool need_str_concat;
    bool need_fmt;
    bool need_to_hex;
    bool need_to_bin;
    bool need_parse_int;
    bool need_parse_float;
    bool need_to_int;
    bool need_to_float;
    bool need_idiv;
    bool need_imod;
    bool need_read_file;
    bool need_write_file;
    bool need_file_exists;
    bool need_read_bytes;
    bool need_write_bytes;
    bool need_list_dir;
    bool need_mkdir;
    bool need_remove_file;
    bool need_cwd;
    bool need_ord;
    bool need_chr;
    bool need_rand;
    bool need_sleep;
    bool need_exec;
    bool need_args;
    bool need_env;
    bool need_time_ms;
    bool need_time_us;
    bool need_time_ns;
    bool need_math;
    bool need_char_at;
    bool need_str_hash;
    bool need_utf16_len;
    bool need_utf16_at;
    bool need_from_utf8_bytes;
    bool need_peek_f32;
    bool need_poke_f32;
    bool need_peek_f64;
    bool need_poke_f64;
    bool need_rotl64;
    bool need_rotr64;

    /* Memory & pointer helpers */
    bool need_chk_ptr;
    bool need_mem_alloc;
    bool need_mem_free;
    bool need_mem_copy;
    bool need_mem_set;
    bool need_mem_write_file;
    bool need_mem_read_file;
    bool need_ptr_add;
    bool need_peek8;
    bool need_poke8;
    bool need_peek16;
    bool need_poke16;
    bool need_peek32;
    bool need_poke32;
    bool need_peek64;
    bool need_poke64;

    /* String stdlib */
    bool need_split;
    bool need_join;
    bool need_trim;
    bool need_contains;
    bool need_starts_with;
    bool need_ends_with;
    bool need_replace;
    bool need_index_of;
    bool need_substr;
    bool need_upper;
    bool need_lower;
    bool need_append_file;

    /* Math helpers */
    bool need_abs_int;
    bool need_min_int;
    bool need_min_float;
    bool need_max_int;
    bool need_max_float;

    /* v0.9 bare-metal & bit intrinsics */
    bool need_clz64;
    bool need_ctz64;
    bool need_popcnt64;
    bool need_bswap16;
    bool need_bswap32;
    bool need_bswap64;
    bool need_u16_len;

    /* v2.2 try/catch/finally tracking */
    const StmtList *finally_stack[64];
    int finally_depth;
    int loop_finally_stack[64];
    bool in_finally;
} CodeGen;

/* ---- Built-in Table ---- */

static bool is_builtin_name(const char *name) {
    static const char *const builtins[] = {
        "push", "pop", "len", "sort", "sort_by", "reverse", "slice",
        "has", "del", "keys",
        "read_file", "write_file", "append_file", "file_exists",
        "read_bytes", "write_bytes",
        "list_dir", "mkdir", "remove_file", "cwd",
        "ord", "chr",
        "rand", "sleep", "exec",
        "to_str", "to_int", "to_float", "to_hex", "to_bin",
        "split", "join", "trim", "upper", "lower", "contains",
        "starts_with", "ends_with", "replace", "index_of", "substr",
        "abs", "min", "max", "sqrt", "pow",
        "sin", "cos", "tan", "atan2", "floor", "ceil", "round", "fabs", "fmod", "exp", "log",
        "asin", "acos", "sinh", "cosh", "tanh", "log2", "log10", "cbrt", "hypot", "is_nan", "is_inf",
        "args", "env", "time_ms", "time_us", "time_ns", "char_at", "str_hash",
        "utf16_len", "utf16_at", "from_utf8_bytes", "type_name", "type_id",
        "mem_alloc", "mem_free", "mem_copy", "mem_set", "mem_write_file", "mem_read_file", "ptr_add",
        "mem_stats", "mem_collect_cycles", "mem_set_auto_collect", "clear",
        "peek8", "poke8", "peek16", "poke16", "peek32", "poke32", "peek64", "poke64",
        "peek_f32", "poke_f32", "peek_f64", "poke_f64", "rotl64", "rotr64",
        "sizeof", "addr_of",
        "json_parse", "json_stringify", "json_kind", "json_get", "json_at",
        "json_has", "json_len", "json_as_str", "json_as_int", "json_as_float",
        "json_as_bool", "json_null", "json_bool", "json_int", "json_float",
        "json_str", "json_array", "json_object", "json_push", "json_set",
        "thread_spawn", "thread_join", "mutex_new", "mutex_lock", "mutex_unlock",
        "volatile_load", "volatile_store", "compiler_barrier",
        "clz64", "ctz64", "popcnt64", "bswap16", "bswap32", "bswap64", "u16_len"
    };
    size_t n = sizeof(builtins) / sizeof(builtins[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(name, builtins[i]) == 0) return true;
    }
    return false;
}

static bool is_builtin_type_name(bool freestanding, const char *name) {
    if (freestanding) return false;
    return strcmp(name, "MemStats") == 0 || strcmp(name, "Json") == 0 ||
           strcmp(name, "Thread") == 0 || strcmp(name, "Mutex") == 0;
}

static bool fs_disallow(CodeGen *cg, const char *file, int line, int col, const char *what) {
    if (!cg->freestanding) return false;
    fl_error(file, line, col, "%s not available in freestanding mode", what);
    cg->had_error = true;
    return true;
}

/* ---- Type Classification & Numeric Rules ---- */

static bool g_hosted_str = false;

static bool is_managed_obj_kind(TypeKind k) {
    return k == TY_LIST || k == TY_MAP || k == TY_STRUCT ||
           k == TY_JSON || k == TY_THREAD || k == TY_MUTEX;
}

static bool is_managed_type(const CodeGen *cg, const Type *t) {
    if (!t || cg->freestanding) return false;
    return t->kind == TY_STR || t->kind == TY_IFACE || is_managed_obj_kind(t->kind);
}

static bool type_needs_arc(const CodeGen *cg, const Type *t) {
    if (!t || cg->freestanding) return false;
    if (is_managed_type(cg, t)) return true;
    if (t->kind == TY_FIXED_ARR) return type_needs_arc(cg, t->elem);
    if (t->kind == TY_TUPLE) {
        for (size_t i = 0; i < t->param_count; i++) {
            if (type_needs_arc(cg, t->params[i])) return true;
        }
    }
    return false;
}

static bool type_can_cycle(const CodeGen *cg, const Type *t) {
    if (!t || cg->freestanding) return false;
    if (t->kind == TY_STRUCT || t->kind == TY_IFACE || t->kind == TY_JSON) return true;
    if (t->kind == TY_LIST || t->kind == TY_MAP) return type_can_cycle(cg, t->elem);
    if (t->kind == TY_FIXED_ARR) return type_can_cycle(cg, t->elem);
    if (t->kind == TY_TUPLE) {
        for (size_t i = 0; i < t->param_count; i++) {
            if (type_can_cycle(cg, t->params[i])) return true;
        }
    }
    return false;
}

static bool is_int_kind(TypeKind k) {
    return k == TY_INT || k == TY_I8 || k == TY_I16 || k == TY_I32 ||
           k == TY_U8 || k == TY_U16 || k == TY_U32 || k == TY_U64;
}

static bool is_int_type(const Type *t) {
    return t && is_int_kind(t->kind);
}

static bool is_unsigned_kind(TypeKind k) {
    return k == TY_U8 || k == TY_U16 || k == TY_U32 || k == TY_U64;
}

static bool is_numeric(const Type *t) {
    return t && (is_int_kind(t->kind) || t->kind == TY_FLOAT);
}

static bool is_fixed_size_type(const Type *t) {
    if (!t) return false;
    if (is_numeric(t) || t->kind == TY_BOOL || t->kind == TY_PTR ||
        t->kind == TY_TPTR || t->kind == TY_FN ||
        t->kind == TY_ENUM || t->kind == TY_RAW_STRUCT) return true;
    if (t->kind == TY_FIXED_ARR) return is_fixed_size_type(t->elem);
    if (t->kind == TY_TUPLE) {
        for (size_t i = 0; i < t->param_count; i++) {
            if (!is_fixed_size_type(t->params[i])) return false;
        }
        return true;
    }
    return false;
}

static bool extract_int_lit(const Expr *e, uint64_t *out_val, bool *out_neg) {
    if (!e) return false;
    if (e->kind == EXPR_INT) {
        *out_val = e->as.int_lit.val;
        *out_neg = false;
        return true;
    }
    if (e->kind == EXPR_UNARY && e->as.unary.op == TOK_MINUS &&
        e->as.unary.operand && e->as.unary.operand->kind == EXPR_INT &&
        !e->as.unary.operand->as.int_lit.is_u64) {
        *out_val = e->as.unary.operand->as.int_lit.val;
        *out_neg = true;
        return true;
    }
    return false;
}

static bool int_val_fits_kind(uint64_t val, bool neg, TypeKind tk) {
    switch (tk) {
    case TY_I8:  return (!neg && val <= UINT64_C(127)) || (neg && val <= UINT64_C(128));
    case TY_I16: return (!neg && val <= UINT64_C(32767)) || (neg && val <= UINT64_C(32768));
    case TY_I32: return (!neg && val <= UINT64_C(2147483647)) || (neg && val <= UINT64_C(2147483648));
    case TY_INT: return (!neg && val <= (uint64_t)INT64_MAX) || (neg && val <= (uint64_t)INT64_MAX + 1u);
    case TY_U8:  return !neg && val <= UINT64_C(255);
    case TY_U16: return !neg && val <= UINT64_C(65535);
    case TY_U32: return !neg && val <= UINT64_C(4294967295);
    case TY_U64: return !neg;
    default:     return false;
    }
}

static bool int_widens(TypeKind from, TypeKind to) {
    if (from == to) return true;
    switch (from) {
    case TY_I8:  return to == TY_I16 || to == TY_I32 || to == TY_INT;
    case TY_I16: return to == TY_I32 || to == TY_INT;
    case TY_I32: return to == TY_INT;
    case TY_U8:  return to == TY_U16 || to == TY_U32 || to == TY_U64 || to == TY_I16 || to == TY_I32 || to == TY_INT;
    case TY_U16: return to == TY_U32 || to == TY_U64 || to == TY_I32 || to == TY_INT;
    case TY_U32: return to == TY_U64 || to == TY_INT;
    default:     return false;
    }
}

static StructDecl *const *g_active_structs_ptr = NULL;
static const size_t *g_active_struct_count_ptr = NULL;

static bool is_struct_subtype(const char *child_name, const char *parent_name) {
    if (!child_name || !parent_name || !g_active_structs_ptr || !g_active_struct_count_ptr) return false;
    if (strcmp(child_name, parent_name) == 0) return true;
    const StructDecl *arr = *g_active_structs_ptr;
    size_t n = *g_active_struct_count_ptr;
    const char *cur = child_name;
    for (size_t depth = 0; depth < 64; depth++) {
        const StructDecl *found = NULL;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(arr[i].name, cur) == 0) { found = &arr[i]; break; }
        }
        if (!found || !found->base_name) return false;
        if (strcmp(found->base_name, parent_name) == 0) return true;
        cur = found->base_name;
    }
    return false;
}

static bool struct_implements_iface(const char *st_name, const char *iface_name) {
    if (!st_name || !iface_name || !g_active_structs_ptr || !g_active_struct_count_ptr) return false;
    const StructDecl *arr = *g_active_structs_ptr;
    size_t n = *g_active_struct_count_ptr;
    const char *cur = st_name;
    for (size_t depth = 0; depth < 64; depth++) {
        const StructDecl *found = NULL;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(arr[i].name, cur) == 0) { found = &arr[i]; break; }
        }
        if (!found) return false;
        for (size_t k = 0; k < found->iface_count; k++) {
            if (found->ifaces[k] && strcmp(found->ifaces[k], iface_name) == 0) return true;
        }
        if (!found->base_name) return false;
        cur = found->base_name;
    }
    return false;
}

static bool is_assignable_expr(const Type *target, const Type *val_type, const Expr *val_expr) {
    if (!target || !val_type) return false;
    if (target->kind == TY_NONE || val_type->kind == TY_NONE) return false;
    if (fl_type_eq(target, val_type)) return true;
    if (target->kind == TY_STRUCT && val_type->kind == TY_STRUCT &&
        is_struct_subtype(val_type->name, target->name)) return true;
    if (target->kind == TY_IFACE && val_type->kind == TY_STRUCT &&
        struct_implements_iface(val_type->name, target->name)) return true;
    if (target->kind == TY_PTR && val_type->kind == TY_TPTR) return true;
    if ((target->kind == TY_TPTR || target->kind == TY_FN || target->kind == TY_STRUCT ||
         target->kind == TY_IFACE ||
         target->kind == TY_JSON || target->kind == TY_THREAD || target->kind == TY_MUTEX) &&
        val_expr && val_expr->kind == EXPR_NULL) return true;
    if (target->kind == TY_FLOAT && is_int_type(val_type)) return true;
    if (is_int_type(target) && is_int_type(val_type)) {
        uint64_t lv = 0; bool lneg = false;
        if (extract_int_lit(val_expr, &lv, &lneg)) return int_val_fits_kind(lv, lneg, target->kind);
        return int_widens(val_type->kind, target->kind);
    }
    return false;
}

static TypeKind common_int_kind(const Type *lt, const Expr *le, const Type *rt, const Expr *re) {
    if (lt->kind == rt->kind) return lt->kind;
    uint64_t lv = 0; bool lneg = false;
    if (extract_int_lit(le, &lv, &lneg) && int_val_fits_kind(lv, lneg, rt->kind)) return rt->kind;
    if (extract_int_lit(re, &lv, &lneg) && int_val_fits_kind(lv, lneg, lt->kind)) return lt->kind;
    if (int_widens(lt->kind, rt->kind)) return rt->kind;
    if (int_widens(rt->kind, lt->kind)) return lt->kind;
    if (lt->kind == TY_U64 || rt->kind == TY_U64) return TY_U64;
    if (lt->kind == TY_INT || rt->kind == TY_INT) return TY_INT;
    if (lt->kind == TY_U32 || rt->kind == TY_U32) return TY_INT;
    if (lt->kind == TY_I32 || rt->kind == TY_I32) return TY_I32;
    if (lt->kind == TY_U16 || rt->kind == TY_U16) return TY_I32;
    return TY_I16;
}

static const char *c_int_kind_str(TypeKind k) {
    switch (k) {
    case TY_I8:  return "int8_t";
    case TY_I16: return "int16_t";
    case TY_I32: return "int32_t";
    case TY_U8:  return "uint8_t";
    case TY_U16: return "uint16_t";
    case TY_U32: return "uint32_t";
    case TY_U64: return "uint64_t";
    default:     return "int64_t";
    }
}

static uint64_t int_kind_mask(TypeKind k) {
    switch (k) {
    case TY_I8:
    case TY_U8:  return UINT64_C(0xFF);
    case TY_I16:
    case TY_U16: return UINT64_C(0xFFFF);
    case TY_I32:
    case TY_U32: return UINT64_C(0xFFFFFFFF);
    default:     return UINT64_MAX;
    }
}

/* ---- Declaration Lookups ---- */

static int find_alias_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->prog->alias_count; i++) {
        if (strcmp(cg->prog->aliases[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_const_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->prog->const_count; i++) {
        if (strcmp(cg->prog->consts[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_global_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->prog->global_count; i++) {
        if (strcmp(cg->prog->globals[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_extern_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->prog->extern_count; i++) {
        if (strcmp(cg->prog->externs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_enum_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->prog->enum_count; i++) {
        if (strcmp(cg->prog->enums[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_iface_idx(const CodeGen *cg, const char *name) {
    if (!name) return -1;
    for (size_t i = 0; i < cg->prog->iface_count; i++) {
        if (strcmp(cg->prog->ifaces[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_struct_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->struct_count; i++) {
        if (strcmp(cg->structs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_method_idx(const StructDecl *st, const char *name) {
    if (!st || !name) return -1;
    for (size_t i = 0; i < st->method_count; i++) {
        if (strcmp(st->methods[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static bool struct_is_oop(const CodeGen *cg, int idx) {
    if (idx < 0 || (size_t)idx >= cg->struct_count) return false;
    const StructDecl *st = &cg->structs[idx];
    if (st->is_raw) return false;
    if (st->base_name != NULL) return true;
    for (size_t i = 0; i < cg->struct_count; i++) {
        if (!cg->structs[i].is_raw && cg->structs[i].base_name &&
            strcmp(cg->structs[i].base_name, st->name) == 0) return true;
    }
    return false;
}

static int struct_root_idx(const CodeGen *cg, int idx) {
    int cur = idx;
    for (int d = 0; d < 64 && cur >= 0; d++) {
        if (!cg->structs[cur].base_name) return cur;
        int p = find_struct_idx(cg, cg->structs[cur].base_name);
        if (p < 0) return cur;
        cur = p;
    }
    return cur;
}

static int find_gen_struct_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->gen_struct_count; i++) {
        if (strcmp(cg->gen_structs[i]->name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_func_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->func_count; i++) {
        if (strcmp(cg->funcs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_gen_func_idx(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->gen_func_count; i++) {
        if (strcmp(cg->gen_funcs[i]->name, name) == 0) return (int)i;
    }
    return -1;
}

static const EnumDecl *lookup_enum(const CodeGen *cg, const char *name) {
    int i = find_enum_idx(cg, name);
    return i >= 0 ? &cg->prog->enums[i] : NULL;
}

static const StructDecl *lookup_struct(const CodeGen *cg, const char *name) {
    if (!cg->freestanding && strcmp(name, "MemStats") == 0) return &cg->mem_stats_decl;
    int i = find_struct_idx(cg, name);
    return i >= 0 ? &cg->structs[i] : NULL;
}

static const FuncDecl *lookup_func(const CodeGen *cg, const char *name) {
    int i = find_func_idx(cg, name);
    return i >= 0 ? &cg->funcs[i] : NULL;
}

static void emit_func_cname(const CodeGen *cg, const FuncDecl *fn, StrBuf *out) {
    if (fn->attrs.export_name) sb_append(out, fn->attrs.export_name);
    else if (fn->is_internal) sb_printf(out, "_fl_i_%s", fn->name);
    else if (cg->freestanding) sb_append(out, fn->name);
    else sb_printf(out, "_fl_fn_%s", fn->name);
}

static void emit_global_cname(const GlobalDecl *gd, StrBuf *out) {
    if (gd->attrs.export_name) sb_append(out, gd->attrs.export_name);
    else sb_printf(out, "_fl_g_%s", gd->name);
}

static void emit_extern_cname(const ExternDecl *ex, StrBuf *out) {
    if (ex->attrs.export_name) sb_append(out, ex->attrs.export_name);
    else sb_append(out, ex->name);
}

static const FieldDecl *lookup_field(const StructDecl *st, const char *name) {
    for (size_t i = 0; i < st->field_count; i++) {
        if (strcmp(st->fields[i].name, name) == 0) return &st->fields[i];
    }
    return NULL;
}

static const FuncDecl *lookup_method(const StructDecl *st, const char *name) {
    for (size_t i = 0; i < st->method_count; i++) {
        if (strcmp(st->methods[i].name, name) == 0) return &st->methods[i];
    }
    return NULL;
}

static int find_variant_idx(const EnumDecl *en, const char *name) {
    for (size_t i = 0; i < en->variant_count; i++) {
        if (strcmp(en->variants[i].name, name) == 0) return (int)i;
    }
    return -1;
}

/* ---- Type Canonicalization & Registration ---- */

static void build_type_key(const Type *t, StrBuf *sb) {
    switch (t->kind) {
    case TY_INT:    sb_append(sb, "int"); break;
    case TY_I8:     sb_append(sb, "i8"); break;
    case TY_I16:    sb_append(sb, "i16"); break;
    case TY_I32:    sb_append(sb, "i32"); break;
    case TY_U8:     sb_append(sb, "u8"); break;
    case TY_U16:    sb_append(sb, "u16"); break;
    case TY_U32:    sb_append(sb, "u32"); break;
    case TY_U64:    sb_append(sb, "u64"); break;
    case TY_FLOAT:  sb_append(sb, "float"); break;
    case TY_BOOL:   sb_append(sb, "bool"); break;
    case TY_STR:    sb_append(sb, "str"); break;
    case TY_PTR:    sb_append(sb, "ptr"); break;
    case TY_TPTR:
        sb_append(sb, "TP_");
        build_type_key(t->elem, sb);
        break;
    case TY_FN:
        sb_append(sb, "FN_");
        if (t->abi == FL_ABI_MS) sb_append(sb, "AM_");
        else if (t->abi == FL_ABI_SYSV) sb_append(sb, "AS_");
        if (t->param_count == 0) sb_append(sb, "v");
        else for (size_t i = 0; i < t->param_count; i++) {
            if (i > 0) sb_append(sb, "_");
            build_type_key(t->params[i], sb);
        }
        sb_append(sb, "_R_");
        build_type_key(t->elem, sb);
        break;
    case TY_TUPLE:
        sb_append(sb, "Tup_");
        for (size_t i = 0; i < t->param_count; i++) {
            if (i > 0) sb_append(sb, "_");
            build_type_key(t->params[i], sb);
        }
        break;
    case TY_ENUM:   sb_printf(sb, "E_%s", t->name); break;
    case TY_STRUCT: sb_printf(sb, "S_%s", t->name); break;
    case TY_RAW_STRUCT: sb_printf(sb, "R_%s", t->name); break;
    case TY_IFACE: sb_printf(sb, "IF_%s", t->name); break;
    case TY_LIST:
        sb_append(sb, "L_");
        build_type_key(t->elem, sb);
        break;
    case TY_FIXED_ARR:
        sb_append(sb, "FA_");
        build_type_key(t->elem, sb);
        sb_printf(sb, "_%lu", (unsigned long)t->arr_len);
        break;
    case TY_MAP:
        sb_append(sb, "M_");
        build_type_key(t->key, sb);
        sb_append(sb, "_");
        build_type_key(t->elem, sb);
        break;
    case TY_JSON:   sb_append(sb, "json"); break;
    case TY_THREAD: sb_append(sb, "thread"); break;
    case TY_MUTEX:  sb_append(sb, "mutex"); break;
    default:
        sb_append(sb, "void");
        break;
    }
}

static char *type_key(const Type *t) {
    StrBuf sb = {0};
    build_type_key(t, &sb);
    return sb.data;
}

static int find_fixed_arr_idx(const CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->farr_count; i++) {
        if (fl_type_eq(cg->farrs[i].type, t)) return (int)i;
    }
    return -1;
}

static int register_fixed_arr(CodeGen *cg, const Type *t) {
    int existing = find_fixed_arr_idx(cg, t);
    if (existing >= 0) return existing;
    if (cg->farr_count >= cg->farr_cap) {
        cg->farr_cap = cg->farr_cap == 0 ? 8 : cg->farr_cap * 2;
        cg->farrs = (FixedArrReg *)fl_realloc(cg->farrs, cg->farr_cap * sizeof(FixedArrReg));
    }
    int idx = (int)cg->farr_count++;
    cg->farrs[idx].type = fl_type_clone(t);
    cg->farrs[idx].key = type_key(t);
    cg->farrs[idx].need_at = false;
    cg->farrs[idx].emitted = false;
    return idx;
}

static int register_list(CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->list_count; i++) {
        if (fl_type_eq(cg->lists[i].type, t)) return (int)i;
    }
    if (cg->list_count >= cg->list_cap) {
        cg->list_cap = cg->list_cap == 0 ? 8 : cg->list_cap * 2;
        cg->lists = (ListReg *)fl_realloc(cg->lists, cg->list_cap * sizeof(ListReg));
    }
    int idx = (int)cg->list_count++;
    cg->lists[idx].type = fl_type_clone(t);
    cg->lists[idx].key = type_key(t->elem);
    cg->lists[idx].ops = 0;
    return idx;
}

static int register_map(CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->map_count; i++) {
        if (fl_type_eq(cg->maps[i].type, t)) return (int)i;
    }
    if (cg->map_count >= cg->map_cap) {
        cg->map_cap = cg->map_cap == 0 ? 8 : cg->map_cap * 2;
        cg->maps = (MapReg *)fl_realloc(cg->maps, cg->map_cap * sizeof(MapReg));
    }
    int idx = (int)cg->map_count++;
    cg->maps[idx].type = fl_type_clone(t);
    cg->maps[idx].key = type_key(t);
    cg->maps[idx].ops = 0;
    return idx;
}

static int register_fntype(CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->fntype_count; i++) {
        if (fl_type_eq(cg->fntypes[i].type, t)) return (int)i;
    }
    if (cg->fntype_count >= cg->fntype_cap) {
        cg->fntype_cap = cg->fntype_cap == 0 ? 8 : cg->fntype_cap * 2;
        cg->fntypes = (FnTypeReg *)fl_realloc(cg->fntypes, cg->fntype_cap * sizeof(FnTypeReg));
    }
    int idx = (int)cg->fntype_count++;
    cg->fntypes[idx].type = fl_type_clone(t);
    cg->fntypes[idx].key = type_key(t);
    cg->fntypes[idx].need_chk = false;
    return idx;
}

static int register_tuple(CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->tuple_count; i++) {
        if (fl_type_eq(cg->tuples[i].type, t)) return (int)i;
    }
    if (cg->tuple_count >= cg->tuple_cap) {
        cg->tuple_cap = cg->tuple_cap == 0 ? 8 : cg->tuple_cap * 2;
        cg->tuples = (TupleReg *)fl_realloc(cg->tuples, cg->tuple_cap * sizeof(TupleReg));
    }
    int idx = (int)cg->tuple_count++;
    cg->tuples[idx].type = fl_type_clone(t);
    cg->tuples[idx].key = type_key(t);
    cg->tuples[idx].emitted = false;
    return idx;
}

static void mark_list_op(CodeGen *cg, const Type *list_t, unsigned int op) {
    int idx = register_list(cg, list_t);
    cg->lists[idx].ops |= op;
    if (op & (LIST_OP_OF | LIST_OP_SLICE)) cg->lists[idx].ops |= LIST_OP_NEW;
    if (op & (LIST_OP_POP | LIST_OP_AT)) cg->need_throw = true;
    if (op & LIST_OP_SORT_BY) {
        Type **ps = (Type **)fl_calloc(2, sizeof(Type *));
        ps[0] = fl_type_clone(list_t->elem);
        ps[1] = fl_type_clone(list_t->elem);
        Type *ft = fl_type_fn(ps, 2, fl_type_prim(TY_INT));
        int fti = register_fntype(cg, ft);
        cg->fntypes[fti].need_chk = true;
        cg->need_throw = true;
        fl_type_free(ft);
    }
}

static void mark_map_op(CodeGen *cg, const Type *map_t, unsigned int op) {
    int idx = register_map(cg, map_t);
    cg->maps[idx].ops |= op;
    if (op & MAP_OP_GET) cg->need_throw = true;
    if (op & MAP_OP_KEYS) {
        Type *lt = fl_type_list(fl_type_clone(map_t->key));
        mark_list_op(cg, lt, LIST_OP_NEW | LIST_OP_PUSH);
        fl_type_free(lt);
    }
}

static void copy_type_into(Type *dst, const Type *src) {
    free(dst->name);
    fl_type_free(dst->key);
    fl_type_free(dst->elem);
    fl_expr_free(dst->arr_len_expr);
    if (dst->params) {
        for (size_t i = 0; i < dst->param_count; i++) fl_type_free(dst->params[i]);
        free(dst->params);
    }
    if (dst->type_args) {
        for (size_t i = 0; i < dst->type_arg_count; i++) fl_type_free(dst->type_args[i]);
        free(dst->type_args);
    }
    Type *cl = fl_type_clone(src);
    *dst = *cl;
    free(cl);
}

static bool eval_const_expr(CodeGen *cg, const Expr *e, size_t max_const_idx, ConstVal *out);
static int instantiate_struct(CodeGen *cg, int gsi, Type *const *resolved_args,
                              const char *file, int line, int col);
static int instantiate_func(CodeGen *cg, int gfi, Type *const *resolved_args,
                            const char *file, int line, int col);

static bool resolve_type(CodeGen *cg, Type *t, const char *file, int line, int col) {
    if (!t) return true;
    switch (t->kind) {
    case TY_STRUCT:
    case TY_RAW_STRUCT:
    case TY_ENUM: {
        int aidx = find_alias_idx(cg, t->name);
        if (aidx >= 0) {
            if (t->type_arg_count > 0) {
                fl_error(file, line, col, "Type alias '%s' does not take type arguments", t->name);
                cg->had_error = true; return false;
            }
            if (cg->alias_resolving[aidx]) {
                fl_error(file, line, col, "Cyclic type alias involving '%s'", t->name);
                cg->had_error = true;
                return false;
            }
            if (!cg->alias_resolved[aidx]) {
                cg->alias_resolving[aidx] = true;
                TypeAliasDecl *ad = &cg->prog->aliases[aidx];
                bool ok = resolve_type(cg, ad->target, ad->file, ad->line, ad->col);
                cg->alias_resolving[aidx] = false;
                if (!ok) return false;
                cg->alias_resolved[aidx] = true;
            }
            copy_type_into(t, cg->prog->aliases[aidx].target);
            return resolve_type(cg, t, file, line, col);
        }
        if (strcmp(t->name, "Json") == 0) {
            if (fs_disallow(cg, file, line, col, "Type 'Json' is")) return false;
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Type 'Json' does not take type arguments"); cg->had_error = true; return false; }
            t->kind = TY_JSON; free(t->name); t->name = NULL; cg->need_json = true; return true;
        }
        if (strcmp(t->name, "Thread") == 0) {
            if (fs_disallow(cg, file, line, col, "Type 'Thread' is")) return false;
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Type 'Thread' does not take type arguments"); cg->had_error = true; return false; }
            t->kind = TY_THREAD; free(t->name); t->name = NULL; cg->need_threads = true; return true;
        }
        if (strcmp(t->name, "Mutex") == 0) {
            if (fs_disallow(cg, file, line, col, "Type 'Mutex' is")) return false;
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Type 'Mutex' does not take type arguments"); cg->had_error = true; return false; }
            t->kind = TY_MUTEX; free(t->name); t->name = NULL; cg->need_threads = true; return true;
        }
        if (!cg->freestanding && strcmp(t->name, "MemStats") == 0) {
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Type 'MemStats' does not take type arguments"); cg->had_error = true; return false; }
            t->kind = TY_RAW_STRUCT;
            cg->need_mem_stats = true;
            return true;
        }
        int gsi = find_gen_struct_idx(cg, t->name);
        if (gsi >= 0) {
            const StructDecl *tmpl = cg->gen_structs[gsi];
            if (t->type_arg_count != tmpl->type_param_count) {
                fl_error(file, line, col, "Generic type '%s' expects %lu type argument(s), got %lu",
                         tmpl->name, (unsigned long)tmpl->type_param_count, (unsigned long)t->type_arg_count);
                cg->had_error = true; return false;
            }
            for (size_t i = 0; i < t->type_arg_count; i++) {
                if (!resolve_type(cg, t->type_args[i], file, line, col)) return false;
                if (t->type_args[i]->kind == TY_NONE) {
                    fl_error(file, line, col, "Generic type argument cannot be void");
                    cg->had_error = true; return false;
                }
            }
            int sidx = instantiate_struct(cg, gsi, t->type_args, file, line, col);
            if (sidx < 0) return false;
            for (size_t i = 0; i < t->type_arg_count; i++) fl_type_free(t->type_args[i]);
            free(t->type_args); t->type_args = NULL; t->type_arg_count = 0;
            free(t->name);
            t->name = fl_strdup_n(cg->structs[sidx].name, strlen(cg->structs[sidx].name));
            t->kind = cg->structs[sidx].is_raw ? TY_RAW_STRUCT : TY_STRUCT;
            return true;
        }
        if (lookup_enum(cg, t->name)) {
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Enum '%s' does not take type arguments", t->name); cg->had_error = true; return false; }
            t->kind = TY_ENUM; return true;
        }
        if (find_iface_idx(cg, t->name) >= 0) {
            if (fs_disallow(cg, file, line, col, "Interfaces are")) return false;
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Interface '%s' does not take type arguments", t->name); cg->had_error = true; return false; }
            t->kind = TY_IFACE; return true;
        }
        const StructDecl *st = lookup_struct(cg, t->name);
        if (st) {
            if (t->type_arg_count > 0) { fl_error(file, line, col, "Type '%s' does not take type arguments", t->name); cg->had_error = true; return false; }
            if (st->is_raw) {
                t->kind = TY_RAW_STRUCT;
                return true;
            }
            if (fs_disallow(cg, file, line, col, "Heap structs are")) return false;
            t->kind = TY_STRUCT;
            return true;
        }
        fl_error(file, line, col, "Unknown type '%s'", t->name);
        cg->had_error = true;
        return false;
    }
    case TY_TPTR:
        if (!resolve_type(cg, t->elem, file, line, col)) return false;
        if (t->elem->kind == TY_NONE ||
            (!is_fixed_size_type(t->elem) && !(t->elem->kind == TY_STR && !cg->freestanding))) {
            char *es = fl_type_to_str(t->elem);
            fl_error(file, line, col, "Typed pointer target must be a fixed-size or primitive type, got %s", es);
            free(es); cg->had_error = true; return false;
        }
        return true;
    case TY_FN:
        for (size_t i = 0; i < t->param_count; i++) {
            if (!resolve_type(cg, t->params[i], file, line, col)) return false;
            if (t->params[i]->kind == TY_NONE) {
                fl_error(file, line, col, "Function type parameter cannot be void");
                cg->had_error = true; return false;
            }
        }
        if (!resolve_type(cg, t->elem, file, line, col)) return false;
        if (t->abi != FL_ABI_DEFAULT) cg->need_abi_macros = true;
        register_fntype(cg, t);
        return true;
    case TY_TUPLE:
        for (size_t i = 0; i < t->param_count; i++) {
            if (!resolve_type(cg, t->params[i], file, line, col)) return false;
            if (t->params[i]->kind == TY_NONE) {
                fl_error(file, line, col, "Tuple element cannot be void");
                cg->had_error = true; return false;
            }
        }
        register_tuple(cg, t);
        return true;
    case TY_LIST:
        if (fs_disallow(cg, file, line, col, "Lists are")) return false;
        if (!resolve_type(cg, t->elem, file, line, col)) return false;
        register_list(cg, t);
        return true;
    case TY_FIXED_ARR: {
        if (!resolve_type(cg, t->elem, file, line, col)) return false;
        if (!is_fixed_size_type(t->elem) && !(t->elem->kind == TY_STR && !cg->freestanding)) {
            char *es = fl_type_to_str(t->elem);
            fl_error(file, line, col, "Fixed array element type %s is not allowed", es);
            free(es); cg->had_error = true; return false;
        }
        if (t->arr_len_expr) {
            ConstVal lv = {0};
            if (!eval_const_expr(cg, t->arr_len_expr, cg->prog->const_count, &lv)) return false;
            if (!is_int_type(lv.type)) {
                fl_error(t->arr_len_expr->file, t->arr_len_expr->line, t->arr_len_expr->col,
                         "Fixed array length must be an integer constant");
                fl_type_free(lv.type); free(lv.sval); cg->had_error = true; return false;
            }
            bool neg = !is_unsigned_kind(lv.type->kind) && !lv.is_u64 && lv.ival < 0;
            uint64_t val = (lv.is_u64 || is_unsigned_kind(lv.type->kind)) ? lv.uval : (uint64_t)lv.ival;
            fl_type_free(lv.type); free(lv.sval);
            if (neg || val == 0 || val > UINT64_C(67108864)) {
                fl_error(t->arr_len_expr->file, t->arr_len_expr->line, t->arr_len_expr->col,
                         "Fixed array length must be a positive constant (1..67108864)");
                cg->had_error = true; return false;
            }
            t->arr_len = (size_t)val;
            fl_expr_free(t->arr_len_expr);
            t->arr_len_expr = NULL;
        }
        register_fixed_arr(cg, t);
        return true;
    }
    case TY_MAP:
        if (fs_disallow(cg, file, line, col, "Maps are")) return false;
        if (!resolve_type(cg, t->key, file, line, col) ||
            !resolve_type(cg, t->elem, file, line, col)) return false;
        if (t->key->kind != TY_STR && t->key->kind != TY_INT) {
            char *ks = fl_type_to_str(t->key);
            fl_error(file, line, col, "Map key type must be str or int, got %s", ks);
            free(ks); cg->had_error = true; return false;
        }
        register_map(cg, t);
        return true;
    default:
        return true;
    }
}

static char *c_type_str(const Type *t) {
    if (!t) return fl_strdup_n("void", 4);
    switch (t->kind) {
    case TY_NONE:   return fl_strdup_n("void", 4);
    case TY_INT:    return fl_strdup_n("int64_t", 7);
    case TY_I8:     return fl_strdup_n("int8_t", 6);
    case TY_I16:    return fl_strdup_n("int16_t", 7);
    case TY_I32:    return fl_strdup_n("int32_t", 7);
    case TY_U8:     return fl_strdup_n("uint8_t", 7);
    case TY_U16:    return fl_strdup_n("uint16_t", 8);
    case TY_U32:    return fl_strdup_n("uint32_t", 8);
    case TY_U64:    return fl_strdup_n("uint64_t", 8);
    case TY_FLOAT:  return fl_strdup_n("double", 6);
    case TY_BOOL:   return fl_strdup_n("bool", 4);
    case TY_STR:    return g_hosted_str ? fl_strdup_n("FlStr", 5) : fl_strdup_n("const char *", 12);
    case TY_PTR:    return fl_strdup_n("void *", 6);
    case TY_TPTR: {
        char *et = c_type_str(t->elem);
        size_t len = strlen(et) + 3;
        char *r = (char *)fl_malloc(len);
        if (et[strlen(et) - 1] == '*') snprintf(r, len, "%s*", et);
        else snprintf(r, len, "%s *", et);
        free(et);
        return r;
    }
    case TY_FN:
    case TY_TUPLE: {
        char *k = type_key(t);
        size_t len = strlen(k) + 4;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "Fl_%s", k);
        free(k);
        return r;
    }
    case TY_ENUM: {
        size_t len = strlen(t->name) + 6;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "FlE_%s", t->name);
        return r;
    }
    case TY_STRUCT: {
        size_t len = strlen(t->name) + 8;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "FlS_%s *", t->name);
        return r;
    }
    case TY_RAW_STRUCT: {
        size_t len = strlen(t->name) + 6;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "FlR_%s", t->name);
        return r;
    }
    case TY_IFACE: {
        size_t len = strlen(t->name) + 8;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "FlIF_%s", t->name);
        return r;
    }
    case TY_LIST: {
        char *ek = type_key(t->elem);
        size_t len = strlen(ek) + 8;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "FlL_%s *", ek);
        free(ek);
        return r;
    }
    case TY_FIXED_ARR: {
        char *fk = type_key(t);
        size_t len = strlen(fk) + 4;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "Fl_%s", fk);
        free(fk);
        return r;
    }
    case TY_MAP: {
        char *mk = type_key(t);
        size_t len = strlen(mk) + 6;
        char *r = (char *)fl_malloc(len);
        snprintf(r, len, "Fl_%s *", mk);
        free(mk);
        return r;
    }
    case TY_JSON:   return fl_strdup_n("FlJson *", 8);
    case TY_THREAD: return fl_strdup_n("FlThread *", 10);
    case TY_MUTEX:  return fl_strdup_n("FlMutex *", 9);
    }
    return fl_strdup_n("void", 4);
}

static char *c_items_ptr_str(const Type *elem) {
    char *ct = c_type_str(elem);
    size_t len = strlen(ct) + 16;
    char *r = (char *)fl_malloc(len);
    if (elem->kind == TY_STR) snprintf(r, len, "%s", g_hosted_str ? "const FlStr *" : "const char *const *");
    else if (elem->kind == TY_PTR || elem->kind == TY_TPTR || elem->kind == TY_STRUCT ||
             elem->kind == TY_LIST || elem->kind == TY_MAP ||
             elem->kind == TY_JSON || elem->kind == TY_THREAD || elem->kind == TY_MUTEX)
        snprintf(r, len, "%sconst *", ct);
    else snprintf(r, len, "const %s *", ct);
    free(ct);
    return r;
}

static void error_type_mismatch(CodeGen *cg, const char *file, int line, int col,
                                const char *fmt_prefix, const Type *expected, const Type *got) {
    char *es = fl_type_to_str(expected);
    char *gs = fl_type_to_str(got);
    fl_error(file, line, col, "%s: expected %s, got %s", fmt_prefix, es, gs);
    free(es); free(gs);
    cg->had_error = true;
}

static void mark_struct_new_recursive(CodeGen *cg, int sidx);

static void mark_defaults_recursive(CodeGen *cg, const Type *t) {
    if (!t) return;
    if (t->kind == TY_LIST) mark_list_op(cg, t, LIST_OP_NEW);
    else if (t->kind == TY_MAP) mark_map_op(cg, t, MAP_OP_NEW);
    else if (t->kind == TY_STRUCT) mark_struct_new_recursive(cg, find_struct_idx(cg, t->name));
    else if (t->kind == TY_TUPLE) {
        for (size_t i = 0; i < t->param_count; i++) mark_defaults_recursive(cg, t->params[i]);
    }
}

static void mark_struct_new_recursive(CodeGen *cg, int sidx) {
    if (sidx < 0 || cg->struct_need_new[sidx]) return;
    const StructDecl *st = &cg->structs[sidx];
    if (st->is_raw) return;
    cg->struct_need_new[sidx] = true;
    for (size_t i = 0; i < st->field_count; i++) {
        mark_defaults_recursive(cg, st->fields[i].type);
    }
}

static bool in_int_list(const int *arr, size_t n, int val) {
    for (size_t i = 0; i < n; i++) if (arr[i] == val) return true;
    return false;
}

static void emit_default_value(CodeGen *cg, const Type *t, StrBuf *sb,
                               const int *visiting, size_t vcount) {
    switch (t->kind) {
    case TY_INT:   sb_append(sb, "INT64_C(0)"); break;
    case TY_I8:    sb_append(sb, "(int8_t)0"); break;
    case TY_I16:   sb_append(sb, "(int16_t)0"); break;
    case TY_I32:   sb_append(sb, "INT32_C(0)"); break;
    case TY_U8:    sb_append(sb, "(uint8_t)0"); break;
    case TY_U16:   sb_append(sb, "(uint16_t)0"); break;
    case TY_U32:   sb_append(sb, "UINT32_C(0)"); break;
    case TY_U64:   sb_append(sb, "UINT64_C(0)"); break;
    case TY_FLOAT: sb_append(sb, "0.0"); break;
    case TY_BOOL:  sb_append(sb, "false"); break;
    case TY_STR:   sb_append(sb, cg->freestanding ? "\"\"" : "FL_STR(\"\")"); break;
    case TY_IFACE: sb_printf(sb, "((FlIF_%s){ NULL, NULL })", t->name); break;
    case TY_PTR:   sb_append(sb, "NULL"); break;
    case TY_TPTR: {
        char *ct = c_type_str(t);
        sb_printf(sb, "((%s)0)", ct);
        free(ct);
        break;
    }
    case TY_FN: {
        char *ct = c_type_str(t);
        sb_printf(sb, "((%s)0)", ct);
        free(ct);
        break;
    }
    case TY_TUPLE: {
        char *tk = type_key(t);
        if (cg->freestanding) {
            sb_printf(sb, "(Fl_%s){0}", tk);
        } else {
            sb_printf(sb, "((Fl_%s){", tk);
            for (size_t i = 0; i < t->param_count; i++) {
                if (i > 0) sb_append(sb, ", ");
                sb_printf(sb, "._fl_t_%lu = ", (unsigned long)i);
                emit_default_value(cg, t->params[i], sb, visiting, vcount);
            }
            sb_append(sb, "})");
        }
        free(tk);
        break;
    }
    case TY_ENUM: {
        const EnumDecl *en = lookup_enum(cg, t->name);
        sb_printf(sb, "_fl_e_%s_%s", en->name, en->variants[0].name);
        break;
    }
    case TY_RAW_STRUCT:
        sb_printf(sb, "(FlR_%s){0}", t->name);
        break;
    case TY_FIXED_ARR: {
        char *fk = type_key(t);
        sb_printf(sb, "(Fl_%s){0}", fk);
        free(fk);
        break;
    }
    case TY_STRUCT: {
        int sidx = find_struct_idx(cg, t->name);
        if (sidx >= 0 && in_int_list(visiting, vcount, sidx)) sb_append(sb, "NULL");
        else {
            if (sidx >= 0) mark_struct_new_recursive(cg, sidx);
            sb_printf(sb, "fl_snew_%s()", t->name);
        }
        break;
    }
    case TY_LIST: {
        mark_list_op(cg, t, LIST_OP_NEW);
        char *ek = type_key(t->elem);
        sb_printf(sb, "fl_lnew_%s()", ek);
        free(ek);
        break;
    }
    case TY_MAP: {
        mark_map_op(cg, t, MAP_OP_NEW);
        char *mk = type_key(t);
        sb_printf(sb, "fl_mnew_%s()", mk);
        free(mk);
        break;
    }
    case TY_JSON:
    case TY_THREAD:
    case TY_MUTEX:
        sb_append(sb, "NULL");
        break;
    default:
        sb_append(sb, "0");
        break;
    }
}

/* ---- Compile-Time Constant Evaluation ---- */

static uint64_t cv_to_u64(const ConstVal *v) {
    if (v->type->kind == TY_FLOAT) return (uint64_t)(int64_t)v->fval;
    if (v->type->kind == TY_BOOL) return v->bval ? 1 : 0;
    if (v->is_u64 || is_unsigned_kind(v->type->kind)) return v->uval;
    return (uint64_t)v->ival;
}

static int64_t cv_to_i64(const ConstVal *v) {
    if (v->type->kind == TY_FLOAT) return (int64_t)v->fval;
    if (v->type->kind == TY_BOOL) return v->bval ? 1 : 0;
    if (v->is_u64 || is_unsigned_kind(v->type->kind)) return (int64_t)v->uval;
    return v->ival;
}

static double cv_to_f64(const ConstVal *v) {
    if (v->type->kind == TY_FLOAT) return v->fval;
    if (v->is_u64 || is_unsigned_kind(v->type->kind)) return (double)v->uval;
    return (double)v->ival;
}

static void cv_store_int_kind(ConstVal *out, TypeKind tk, uint64_t raw) {
    out->type = fl_type_prim(tk);
    switch (tk) {
    case TY_I8:  out->ival = (int8_t)raw;   out->uval = (uint64_t)(int8_t)raw;   out->is_u64 = false; break;
    case TY_I16: out->ival = (int16_t)raw;  out->uval = (uint64_t)(int16_t)raw;  out->is_u64 = false; break;
    case TY_I32: out->ival = (int32_t)raw;  out->uval = (uint64_t)(int32_t)raw;  out->is_u64 = false; break;
    case TY_U8:  out->uval = (uint8_t)raw;  out->ival = (int64_t)(uint8_t)raw;   out->is_u64 = false; break;
    case TY_U16: out->uval = (uint16_t)raw; out->ival = (int64_t)(uint16_t)raw;  out->is_u64 = false; break;
    case TY_U32: out->uval = (uint32_t)raw; out->ival = (int64_t)(uint32_t)raw;  out->is_u64 = false; break;
    case TY_U64: out->uval = raw;           out->ival = (int64_t)raw;            out->is_u64 = true;  break;
    default:     out->ival = (int64_t)raw;  out->uval = raw;                     out->is_u64 = false; break;
    }
}

static bool eval_const_expr(CodeGen *cg, const Expr *e, size_t max_const_idx, ConstVal *out) {
    memset(out, 0, sizeof(*out));
    switch (e->kind) {
    case EXPR_INT:
        if (e->as.int_lit.is_char) cv_store_int_kind(out, TY_U8, e->as.int_lit.val);
        else if (e->as.int_lit.is_u64) cv_store_int_kind(out, TY_U64, e->as.int_lit.val);
        else cv_store_int_kind(out, TY_INT, e->as.int_lit.val);
        return true;
    case EXPR_FLOAT:
        out->type = fl_type_prim(TY_FLOAT);
        out->fval = e->as.float_val;
        return true;
    case EXPR_BOOL:
        out->type = fl_type_prim(TY_BOOL);
        out->bval = e->as.bool_val;
        return true;
    case EXPR_NULL:
        out->type = fl_type_prim(TY_PTR);
        out->uval = 0;
        return true;
    case EXPR_STRING:
        if (e->as.str.has_interp) {
            fl_error(e->file, e->line, e->col, "Constant string cannot contain interpolation");
            cg->had_error = true; return false;
        }
        out->type = fl_type_prim(TY_STR);
        out->sval = fl_strdup_n(e->as.str.parts[0].text, e->as.str.parts[0].len);
        return true;
    case EXPR_IDENT: {
        int ci = find_const_idx(cg, e->as.ident);
        if (ci >= 0 && (size_t)ci < max_const_idx) {
            const ConstVal *src = &cg->const_vals[ci];
            *out = *src;
            out->type = fl_type_clone(src->type);
            if (src->sval) out->sval = fl_strdup_n(src->sval, strlen(src->sval));
            return true;
        }
        const FuncDecl *fn = lookup_func(cg, e->as.ident);
        if (fn) {
            if (!resolve_type(cg, fn->ret_type, fn->file, fn->line, fn->col)) return false;
            Type **ps = NULL;
            if (fn->param_count > 0) {
                ps = (Type **)fl_calloc(fn->param_count, sizeof(Type *));
                for (size_t i = 0; i < fn->param_count; i++) {
                    if (!resolve_type(cg, fn->params[i].type, fn->file, fn->params[i].line, fn->params[i].col)) {
                        for (size_t j = 0; j < i; j++) fl_type_free(ps[j]);
                        free(ps);
                        return false;
                    }
                    ps[i] = fl_type_clone(fn->params[i].type);
                }
            }
            Type *ft = fl_type_fn(ps, fn->param_count, fl_type_clone(fn->ret_type));
            ft->abi = fn->attrs.abi;
            if (ft->abi != FL_ABI_DEFAULT) cg->need_abi_macros = true;
            register_fntype(cg, ft);
            out->type = ft;
            out->sval = fl_strdup_n(fn->name, strlen(fn->name));
            return true;
        }
        fl_error(e->file, e->line, e->col,
                 "Expression must be a compile-time constant ('%s')", e->as.ident);
        cg->had_error = true; return false;
    }
    case EXPR_FIELD:
        if (e->as.field.target->kind == EXPR_IDENT) {
            const EnumDecl *en = lookup_enum(cg, e->as.field.target->as.ident);
            if (en) {
                int vi = find_variant_idx(en, e->as.field.field);
                if (vi < 0) {
                    fl_error(e->file, e->line, e->col, "Enum '%s' has no variant '%s'", en->name, e->as.field.field);
                    cg->had_error = true; return false;
                }
                out->type = fl_type_named(TY_ENUM, en->name);
                out->ival = vi;
                out->uval = (uint64_t)vi;
                out->sval = fl_strdup_n(e->as.field.field, strlen(e->as.field.field));
                return true;
            }
        }
        fl_error(e->file, e->line, e->col, "Non-constant field expression");
        cg->had_error = true; return false;
    case EXPR_UNARY: {
        ConstVal inner = {0};
        if (!eval_const_expr(cg, e->as.unary.operand, max_const_idx, &inner)) return false;
        if (e->as.unary.op == TOK_MINUS) {
            if (inner.type->kind == TY_FLOAT) { out->type = fl_type_prim(TY_FLOAT); out->fval = -inner.fval; }
            else if (is_int_type(inner.type)) cv_store_int_kind(out, inner.type->kind, (uint64_t)(0 - cv_to_u64(&inner)));
            else { fl_error(e->file, e->line, e->col, "Invalid unary '-' in constant expression"); fl_type_free(inner.type); free(inner.sval); cg->had_error = true; return false; }
        } else if (e->as.unary.op == TOK_TILDE) {
            if (!is_int_type(inner.type)) { fl_error(e->file, e->line, e->col, "Bitwise '~' in constant requires integer"); fl_type_free(inner.type); free(inner.sval); cg->had_error = true; return false; }
            cv_store_int_kind(out, inner.type->kind, ~cv_to_u64(&inner));
        } else if (e->as.unary.op == TOK_KW_NOT) {
            if (inner.type->kind != TY_BOOL) { fl_error(e->file, e->line, e->col, "Operator 'not' in constant requires bool"); fl_type_free(inner.type); free(inner.sval); cg->had_error = true; return false; }
            out->type = fl_type_prim(TY_BOOL);
            out->bval = !inner.bval;
        } else {
            fl_error(e->file, e->line, e->col, "Cannot dereference pointer in constant expression");
            fl_type_free(inner.type); free(inner.sval); cg->had_error = true; return false;
        }
        fl_type_free(inner.type); free(inner.sval);
        return true;
    }
    case EXPR_CAST: {
        ConstVal inner = {0};
        if (!eval_const_expr(cg, e->as.cast.expr, max_const_idx, &inner)) return false;
        Type *tt = e->as.cast.target_type;
        if (!resolve_type(cg, tt, e->file, e->line, e->col)) { fl_type_free(inner.type); free(inner.sval); return false; }
        if (is_int_type(tt) && (is_numeric(inner.type) || inner.type->kind == TY_BOOL)) {
            cv_store_int_kind(out, tt->kind, cv_to_u64(&inner));
        } else if (tt->kind == TY_FLOAT && is_numeric(inner.type)) {
            out->type = fl_type_prim(TY_FLOAT); out->fval = cv_to_f64(&inner);
        } else if (tt->kind == TY_U64 && (inner.type->kind == TY_PTR || inner.type->kind == TY_TPTR)) {
            cv_store_int_kind(out, TY_U64, inner.uval);
        } else if ((tt->kind == TY_PTR || tt->kind == TY_TPTR) && inner.type->kind == TY_U64) {
            out->type = fl_type_clone(tt); out->uval = inner.uval;
        } else if ((tt->kind == TY_PTR || tt->kind == TY_TPTR) &&
                   (inner.type->kind == TY_PTR || inner.type->kind == TY_TPTR)) {
            out->type = fl_type_clone(tt); out->uval = inner.uval;
        } else {
            fl_error(e->file, e->line, e->col, "Invalid cast in constant expression");
            fl_type_free(inner.type); free(inner.sval); cg->had_error = true; return false;
        }
        fl_type_free(inner.type); free(inner.sval);
        return true;
    }
    case EXPR_BINARY: {
        ConstVal l = {0}, r = {0};
        if (!eval_const_expr(cg, e->as.binary.left, max_const_idx, &l) ||
            !eval_const_expr(cg, e->as.binary.right, max_const_idx, &r)) {
            fl_type_free(l.type); free(l.sval); fl_type_free(r.type); free(r.sval); return false;
        }
        TokKind op = e->as.binary.op;
        if (op == TOK_KW_AND || op == TOK_KW_OR) {
            if (l.type->kind != TY_BOOL || r.type->kind != TY_BOOL) goto bad;
            out->type = fl_type_prim(TY_BOOL);
            out->bval = (op == TOK_KW_AND) ? (l.bval && r.bval) : (l.bval || r.bval);
        } else if (op == TOK_EQEQ || op == TOK_NEQ || op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
            bool res_b = false;
            if (is_numeric(l.type) && is_numeric(r.type)) {
                if (l.type->kind == TY_FLOAT || r.type->kind == TY_FLOAT) {
                    double lf = cv_to_f64(&l), rf = cv_to_f64(&r);
                    res_b = op == TOK_EQEQ ? (lf == rf) : op == TOK_NEQ ? (lf != rf)
                          : op == TOK_LT ? (lf < rf) : op == TOK_LE ? (lf <= rf)
                          : op == TOK_GT ? (lf > rf) : (lf >= rf);
                } else if (is_unsigned_kind(common_int_kind(l.type, e->as.binary.left, r.type, e->as.binary.right))) {
                    uint64_t lu = cv_to_u64(&l), ru = cv_to_u64(&r);
                    res_b = op == TOK_EQEQ ? (lu == ru) : op == TOK_NEQ ? (lu != ru)
                          : op == TOK_LT ? (lu < ru) : op == TOK_LE ? (lu <= ru)
                          : op == TOK_GT ? (lu > ru) : (lu >= ru);
                } else {
                    int64_t li = cv_to_i64(&l), ri = cv_to_i64(&r);
                    res_b = op == TOK_EQEQ ? (li == ri) : op == TOK_NEQ ? (li != ri)
                          : op == TOK_LT ? (li < ri) : op == TOK_LE ? (li <= ri)
                          : op == TOK_GT ? (li > ri) : (li >= ri);
                }
            } else if (l.type->kind == TY_BOOL && r.type->kind == TY_BOOL && (op == TOK_EQEQ || op == TOK_NEQ)) {
                res_b = (op == TOK_EQEQ) ? (l.bval == r.bval) : (l.bval != r.bval);
            } else if (l.type->kind == TY_ENUM && r.type->kind == TY_ENUM &&
                       strcmp(l.type->name, r.type->name) == 0 && (op == TOK_EQEQ || op == TOK_NEQ)) {
                res_b = (op == TOK_EQEQ) ? (l.ival == r.ival) : (l.ival != r.ival);
            } else if ((l.type->kind == TY_PTR || l.type->kind == TY_TPTR) &&
                       (r.type->kind == TY_PTR || r.type->kind == TY_TPTR) &&
                       (op == TOK_EQEQ || op == TOK_NEQ)) {
                res_b = (op == TOK_EQEQ) ? (l.uval == r.uval) : (l.uval != r.uval);
            } else {
                goto bad;
            }
            out->type = fl_type_prim(TY_BOOL);
            out->bval = res_b;
        } else if (op == TOK_AMP || op == TOK_PIPE || op == TOK_CARET || op == TOK_SHL || op == TOK_SHR) {
            if (!is_int_type(l.type) || !is_int_type(r.type)) goto bad;
            TypeKind tk = (op == TOK_SHL || op == TOK_SHR) ? l.type->kind
                          : common_int_kind(l.type, e->as.binary.left, r.type, e->as.binary.right);
            uint64_t lu = cv_to_u64(&l), ru = cv_to_u64(&r), res = 0;
            if (op == TOK_AMP) res = lu & ru;
            else if (op == TOK_PIPE) res = lu | ru;
            else if (op == TOK_CARET) res = lu ^ ru;
            else if (op == TOK_SHL) res = (ru >= 64) ? 0 : (lu << ru);
            else {
                if (is_unsigned_kind(tk)) res = (ru >= 64) ? 0 : (lu >> ru);
                else res = (uint64_t)((ru >= 64) ? (cv_to_i64(&l) < 0 ? -1 : 0) : (cv_to_i64(&l) >> ru));
            }
            cv_store_int_kind(out, tk, res);
        } else if (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH || op == TOK_PERCENT) {
            if (!is_numeric(l.type) || !is_numeric(r.type)) goto bad;
            if (l.type->kind == TY_FLOAT || r.type->kind == TY_FLOAT) {
                if (op == TOK_PERCENT) goto bad;
                double lf = cv_to_f64(&l), rf = cv_to_f64(&r);
                out->type = fl_type_prim(TY_FLOAT);
                out->fval = op == TOK_PLUS ? lf + rf : op == TOK_MINUS ? lf - rf : op == TOK_STAR ? lf * rf : lf / rf;
            } else {
                TypeKind tk = common_int_kind(l.type, e->as.binary.left, r.type, e->as.binary.right);
                if (op == TOK_SLASH || op == TOK_PERCENT) {
                    if (cv_to_u64(&r) == 0) {
                        fl_error(e->file, e->line, e->col, "Division by zero in constant expression");
                        fl_type_free(l.type); free(l.sval); fl_type_free(r.type); free(r.sval);
                        cg->had_error = true; return false;
                    }
                    if (is_unsigned_kind(tk)) {
                        uint64_t lu = cv_to_u64(&l), ru = cv_to_u64(&r);
                        cv_store_int_kind(out, tk, op == TOK_SLASH ? (lu / ru) : (lu % ru));
                    } else {
                        int64_t li = cv_to_i64(&l), ri = cv_to_i64(&r);
                        cv_store_int_kind(out, tk, (uint64_t)(op == TOK_SLASH ? (li / ri) : (li % ri)));
                    }
                } else {
                    uint64_t lu = cv_to_u64(&l), ru = cv_to_u64(&r);
                    cv_store_int_kind(out, tk, op == TOK_PLUS ? lu + ru : op == TOK_MINUS ? lu - ru : lu * ru);
                }
            }
        } else goto bad;
        fl_type_free(l.type); free(l.sval); fl_type_free(r.type); free(r.sval);
        return true;
    bad:
        fl_error(e->file, e->line, e->col, "Invalid constant binary expression");
        fl_type_free(l.type); free(l.sval); fl_type_free(r.type); free(r.sval);
        cg->had_error = true; return false;
    }
    default:
        fl_error(e->file, e->line, e->col, "Initializer must be a compile-time constant expression");
        cg->had_error = true; return false;
    }
}

static void emit_const_val(const CodeGen *cg, const ConstVal *cv, StrBuf *out) {
    switch (cv->type->kind) {
    case TY_I8:    sb_printf(out, "(int8_t)%" PRId32, (int32_t)cv->ival); break;
    case TY_I16:   sb_printf(out, "(int16_t)%" PRId32, (int32_t)cv->ival); break;
    case TY_I32:   sb_printf(out, "INT32_C(%" PRId32 ")", (int32_t)cv->ival); break;
    case TY_U8:    sb_printf(out, "(uint8_t)%" PRIu64, cv->uval); break;
    case TY_U16:   sb_printf(out, "(uint16_t)%" PRIu64, cv->uval); break;
    case TY_U32:   sb_printf(out, "UINT32_C(%" PRIu64 ")", cv->uval); break;
    case TY_U64:   sb_printf(out, "UINT64_C(%" PRIu64 ")", cv->uval); break;
    case TY_INT:
        if (cv->ival == INT64_MIN) sb_append(out, "(-INT64_C(9223372036854775807) - 1)");
        else sb_printf(out, "INT64_C(%" PRId64 ")", cv->ival);
        break;
    case TY_FLOAT: {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.17g", cv->fval);
        sb_append(out, buf);
        if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E')) sb_append(out, ".0");
        break;
    }
    case TY_BOOL:  sb_append(out, cv->bval ? "true" : "false"); break;
    case TY_ENUM:  sb_printf(out, "_fl_e_%s_%s", cv->type->name, cv->sval); break;
    case TY_PTR:
        if (cv->uval == 0) sb_append(out, "NULL");
        else sb_printf(out, "((void *)(uintptr_t)UINT64_C(%" PRIu64 "))", cv->uval);
        break;
    case TY_TPTR: {
        char *ct = c_type_str(cv->type);
        if (cv->uval == 0) sb_printf(out, "((%s)0)", ct);
        else sb_printf(out, "((%s)(uintptr_t)UINT64_C(%" PRIu64 "))", ct, cv->uval);
        free(ct);
        break;
    }
    case TY_FN:
        if (!cv->sval) {
            char *ct = c_type_str(cv->type);
            sb_printf(out, "((%s)0)", ct);
            free(ct);
        } else {
            const FuncDecl *fn = lookup_func(cg, cv->sval);
            if (fn) emit_func_cname(cg, fn, out);
            else if (cg->freestanding) sb_append(out, cv->sval);
            else sb_printf(out, "_fl_fn_%s", cv->sval);
        }
        break;
    case TY_STR:
        if (!cg->freestanding) sb_append(out, "{ ");
        sb_append_char(out, '"');
        sb_append_cstr_body(out, cv->sval, strlen(cv->sval), false);
        sb_append_char(out, '"');
        if (!cg->freestanding) sb_append(out, ", NULL }");
        break;
    default:
        sb_append(out, "{0}");
        break;
    }
}

/* ---- Scope, Defer, Label & Utility Helpers ---- */

static const char *strip_outer_parens(const StrBuf *sb, size_t *out_len) {
    const char *s = sb->data;
    size_t len = sb->len;
    while (len >= 2 && s[0] == '(' && s[len - 1] == ')') {
        int depth = 0;
        bool wraps_all = true, in_str = false;
        for (size_t i = 0; i < len - 1; i++) {
            char c = s[i];
            if (in_str) { if (c == '\\') i++; else if (c == '"') in_str = false; continue; }
            if (c == '"') { in_str = true; continue; }
            if (c == '(') depth++;
            else if (c == ')') { depth--; if (depth == 0) { wraps_all = false; break; } }
        }
        if (!wraps_all) break;
        s++; len -= 2;
    }
    *out_len = len;
    return s;
}

static void emit_indent(const CodeGen *cg, StrBuf *sb) {
    for (int i = 0; i < cg->indent; i++) sb_append(sb, "    ");
}

static void emit_unwind_try(const CodeGen *cg, int count, StrBuf *sb) {
    for (int i = 0; i < count; i++) {
        emit_indent(cg, sb);
        sb_append(sb, "_fl_try_top = _fl_try_top->prev;\n");
    }
}

static void emit_coerced_value(const Type *target, const Type *actual, const StrBuf *expr_buf, StrBuf *out) {
    if (target->kind == TY_FLOAT && is_int_type(actual)) {
        sb_printf(out, "(double)(%s)", expr_buf->data);
    } else if (is_int_type(target) && is_int_type(actual) && target->kind != actual->kind) {
        sb_printf(out, "(%s)(%s)", c_int_kind_str(target->kind), expr_buf->data);
    } else if (target->kind == TY_IFACE && actual->kind == TY_STRUCT &&
               struct_implements_iface(actual->name, target->name)) {
        sb_printf(out, "((FlIF_%s){ (FlObj *)(%s), &_fl_itbl_%s_%s })", target->name, expr_buf->data, actual->name, target->name);
    } else if (target->kind == TY_IFACE && actual->kind == TY_PTR) {
        sb_printf(out, "((FlIF_%s){ NULL, NULL })", target->name);
    } else if (target->kind == TY_STRUCT && actual->kind == TY_STRUCT &&
               strcmp(target->name, actual->name) != 0 &&
               is_struct_subtype(actual->name, target->name)) {
        sb_printf(out, "((FlS_%s *)(%s))", target->name, expr_buf->data);
    } else if (target->kind == TY_PTR && actual->kind == TY_TPTR) {
        sb_printf(out, "((void *)(uintptr_t)(%s))", expr_buf->data);
    } else if ((target->kind == TY_TPTR || target->kind == TY_FN || target->kind == TY_STRUCT ||
                target->kind == TY_JSON || target->kind == TY_THREAD || target->kind == TY_MUTEX) &&
               actual->kind == TY_PTR) {
        char *ct = c_type_str(target);
        sb_printf(out, "((%s)0)", ct);
        free(ct);
    } else {
        sb_append_n(out, expr_buf->data, expr_buf->len);
    }
}

static void defer_list_push(DeferEntry **arr, size_t *count, size_t *cap, DeferEntry ent) {
    if (*count >= *cap) {
        *cap = *cap == 0 ? 4 : *cap * 2;
        *arr = (DeferEntry *)fl_realloc(*arr, *cap * sizeof(DeferEntry));
    }
    (*arr)[(*count)++] = ent;
}

static void emit_defer_entry_inner(const CodeGen *cg, const DeferEntry *d, StrBuf *out) {
    if (d->has_flag) {
        emit_indent(cg, out);
        sb_printf(out, "if (_fl_df_%u) { _fl_df_%u = false; %s }\n", d->flag_id, d->flag_id, d->code);
    } else {
        emit_indent(cg, out);
        sb_printf(out, "%s\n", d->code);
    }
}

static void emit_defer_entry(const CodeGen *cg, const DeferEntry *d, StrBuf *out) {
    sb_append(out, "{\n");
    emit_defer_entry_inner(cg, d, out);
    sb_append(out, "}\n");
}

static void emit_scope_defers(const CodeGen *cg, const Scope *sc, StrBuf *out) {
    for (size_t i = sc->defer_count; i > 0; i--) {
        emit_defer_entry(cg, &sc->defers[i - 1], out);
    }
}

static void emit_defers_down_to(const CodeGen *cg, size_t target_scope_idx, StrBuf *out) {
    for (size_t s = cg->scope_count; s > target_scope_idx; s--) {
        emit_scope_defers(cg, &cg->scopes[s - 1], out);
    }
}

static void emit_zone_expr_str(const CodeGen *cg, int target_zone_depth, StrBuf *out) {
    if (cg->freestanding) { sb_append(out, "NULL"); return; }
    if (target_zone_depth < 0) sb_append(out, "NULL");
    else if (target_zone_depth == 0) sb_append(out, "_fl_fz");
    else sb_printf(out, "(&_fl_z_%u)", cg->zone_id_stack[target_zone_depth]);
}

static void emit_arc_retain_val(const CodeGen *cg, const Type *t, const char *val, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    if (t->kind == TY_STR) sb_printf(out, "fl_str_retain(%s);\n", val);
    else if (t->kind == TY_IFACE) sb_printf(out, "fl_retain((%s).obj);\n", val);
    else if (is_managed_obj_kind(t->kind)) sb_printf(out, "fl_retain((FlObj *)(%s));\n", val);
    else {
        char *k = type_key(t);
        sb_printf(out, "fl_retain_%s(%s);\n", k, val);
        free(k);
    }
}

static void emit_arc_release_val(const CodeGen *cg, const Type *t, const char *val, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    if (t->kind == TY_STR) sb_printf(out, "fl_str_release(%s);\n", val);
    else if (t->kind == TY_IFACE) sb_printf(out, "fl_release((%s).obj);\n", val);
    else if (is_managed_obj_kind(t->kind)) sb_printf(out, "fl_release((FlObj *)(%s));\n", val);
    else {
        char *k = type_key(t);
        sb_printf(out, "fl_release_%s(%s);\n", k, val);
        free(k);
    }
}

static void emit_arc_assign_expr(const CodeGen *cg, const Type *t, const char *old_s,
                                 const char *new_s, const char *tz_s, StrBuf *out) {
    if (!type_needs_arc(cg, t)) { sb_append(out, new_s); return; }
    if (t->kind == TY_STR) {
        sb_printf(out, "fl_assign_str_val(%s, %s, %s)", old_s, new_s, tz_s);
    } else if (t->kind == TY_IFACE) {
        sb_printf(out, "fl_assign_IF_%s(%s, %s, %s)", t->name, old_s, new_s, tz_s);
    } else if (is_managed_obj_kind(t->kind)) {
        char *ct = c_type_str(t);
        sb_printf(out, "(%s)fl_assign_obj_val((FlObj *)(%s), (FlObj *)(%s), %s)", ct, old_s, new_s, tz_s);
        free(ct);
    } else {
        char *k = type_key(t);
        sb_printf(out, "fl_assign_%s_val(%s, %s, %s)", k, old_s, new_s, tz_s);
        free(k);
    }
}

static void emit_arc_zero_val(const CodeGen *cg, const Type *t, StrBuf *out) {
    if (t->kind == TY_STR) sb_append(out, cg->freestanding ? "\"\"" : "FL_STR(\"\")");
    else if (t->kind == TY_IFACE) sb_printf(out, "(FlIF_%s){ NULL, NULL }", t->name);
    else if (is_managed_obj_kind(t->kind)) sb_append(out, "NULL");
    else {
        char *k = type_key(t);
        sb_printf(out, "(Fl_%s){0}", k);
        free(k);
    }
}

static void emit_scope_releases(const CodeGen *cg, const Scope *sc, StrBuf *out) {
    if (cg->freestanding) return;
    for (size_t i = sc->count; i > 0; i--) {
        const VarSym *vs = &sc->vars[i - 1];
        if (vs->is_ref || !type_needs_arc(cg, vs->type)) continue;
        emit_indent(cg, out);
        emit_arc_release_val(cg, vs->type, vs->c_name, out);
        if (cg->td_depth > 0) {
            emit_indent(cg, out);
            sb_printf(out, "%s = ", vs->c_name);
            emit_arc_zero_val(cg, vs->type, out);
            sb_append(out, ";\n");
        }
    }
}

static void emit_scope_cleanup(const CodeGen *cg, const Scope *sc, StrBuf *out) {
    emit_scope_defers(cg, sc, out);
    emit_scope_releases(cg, sc, out);
    if (sc->is_zone && !cg->freestanding) {
        emit_indent(cg, out);
        sb_printf(out, "fl_zone_exit(&_fl_z_%u);\n", sc->zone_id);
    }
}

static void emit_cleanup_down_to(const CodeGen *cg, size_t target_scope_idx, bool exit_target_zone, StrBuf *out) {
    for (size_t s = cg->scope_count; s > target_scope_idx; s--) {
        const Scope *sc = &cg->scopes[s - 1];
        emit_scope_defers(cg, sc, out);
        emit_scope_releases(cg, sc, out);
        if (sc->is_zone && !cg->freestanding && (s - 1 > target_scope_idx || exit_target_zone)) {
            emit_indent(cg, out);
            sb_printf(out, "fl_zone_exit(&_fl_z_%u);\n", sc->zone_id);
        }
    }
}

static void emit_td_defers(const CodeGen *cg, const TryDeferCtx *td, StrBuf *out) {
    for (size_t i = td->defer_count; i > 0; i--) {
        emit_defer_entry(cg, &td->defers[i - 1], out);
    }
}

static void emit_td_releases(const CodeGen *cg, const TryDeferCtx *td, StrBuf *out) {
    if (cg->freestanding) return;
    for (size_t i = td->hvar_count; i > 0; i--) {
        const HoistVar *hv = &td->hvars[i - 1];
        emit_indent(cg, out);
        emit_arc_release_val(cg, hv->type, hv->c_name, out);
        emit_indent(cg, out);
        sb_printf(out, "%s = ", hv->c_name);
        emit_arc_zero_val(cg, hv->type, out);
        sb_append(out, ";\n");
    }
}

static void td_add_hvar(TryDeferCtx *td, const char *c_name, const Type *type) {
    if (td->hvar_count >= td->hvar_cap) {
        td->hvar_cap = td->hvar_cap == 0 ? 8 : td->hvar_cap * 2;
        td->hvars = (HoistVar *)fl_realloc(td->hvars, td->hvar_cap * sizeof(HoistVar));
    }
    td->hvars[td->hvar_count].c_name = fl_strdup_n(c_name, strlen(c_name));
    td->hvars[td->hvar_count].type = fl_type_clone(type);
    td->hvar_count++;
}

static void td_free(TryDeferCtx *td) {
    sb_free(&td->hoist);
    for (size_t i = 0; i < td->defer_count; i++) free(td->defers[i].code);
    free(td->defers);
    for (size_t i = 0; i < td->hvar_count; i++) {
        free(td->hvars[i].c_name);
        fl_type_free(td->hvars[i].type);
    }
    free(td->hvars);
    td->defers = NULL; td->defer_count = 0; td->defer_cap = 0;
    td->hvars = NULL; td->hvar_count = 0; td->hvar_cap = 0;
}

static void push_scope(CodeGen *cg) {
    if (cg->scope_count >= cg->scope_cap) {
        cg->scope_cap = cg->scope_cap == 0 ? 8 : cg->scope_cap * 2;
        cg->scopes = (Scope *)fl_realloc(cg->scopes, cg->scope_cap * sizeof(Scope));
    }
    memset(&cg->scopes[cg->scope_count], 0, sizeof(Scope));
    cg->scope_count++;
}

static void pop_scope(CodeGen *cg) {
    if (cg->scope_count == 0) return;
    Scope *sc = &cg->scopes[--cg->scope_count];
    cg->active_defer_count -= (int)sc->defer_count;
    for (size_t i = 0; i < sc->count; i++) {
        free(sc->vars[i].name);
        free(sc->vars[i].c_name);
        fl_type_free(sc->vars[i].type);
    }
    free(sc->vars);
    for (size_t i = 0; i < sc->defer_count; i++) free(sc->defers[i].code);
    free(sc->defers);
    memset(sc, 0, sizeof(*sc));
}

static const VarSym *lookup_var_current(const CodeGen *cg, const char *name) {
    if (cg->scope_count == 0) return NULL;
    const Scope *sc = &cg->scopes[cg->scope_count - 1];
    for (size_t i = 0; i < sc->count; i++) {
        if (strcmp(sc->vars[i].name, name) == 0) return &sc->vars[i];
    }
    return NULL;
}

static const VarSym *lookup_var(const CodeGen *cg, const char *name) {
    for (size_t s = cg->scope_count; s > 0; s--) {
        const Scope *sc = &cg->scopes[s - 1];
        for (size_t i = 0; i < sc->count; i++) {
            if (strcmp(sc->vars[i].name, name) == 0) return &sc->vars[i];
        }
    }
    return NULL;
}

static VarSym *lookup_var_mut(CodeGen *cg, const char *name) {
    for (size_t s = cg->scope_count; s > 0; s--) {
        Scope *sc = &cg->scopes[s - 1];
        for (size_t i = 0; i < sc->count; i++) {
            if (strcmp(sc->vars[i].name, name) == 0) return &sc->vars[i];
        }
    }
    return NULL;
}

static void emit_scope_unused_warnings(const CodeGen *cg, const Scope *sc) {
    (void)cg;
    if (!sc) return;
    for (size_t i = 0; i < sc->count; i++) {
        const VarSym *vs = &sc->vars[i];
        if (vs->used || vs->is_param || vs->is_ref) continue;
        if (!vs->name || vs->name[0] == '_' || vs->name[0] == '<') continue;
        fl_warn_span(vs->file, vs->line, vs->col, strlen(vs->name),
                     "Unused local variable '%s'", vs->name);
    }
}

static bool is_outer_local(const CodeGen *cg, const char *name) {
    for (int d = cg->outer_scope_depth - 1; d >= 0; d--) {
        const Scope *scopes = cg->outer_scopes[d];
        size_t scount = cg->outer_scope_counts[d];
        for (size_t s = scount; s > 0; s--) {
            const Scope *sc = &scopes[s - 1];
            for (size_t i = 0; i < sc->count; i++) {
                if (strcmp(sc->vars[i].name, name) == 0) return true;
            }
        }
    }
    return false;
}

static const VarSym *declare_var_ex(CodeGen *cg, const char *name, const char *c_name,
                                    const Type *type, bool is_ref,
                                    const char *file, int line, int col) {
    if (lookup_var_current(cg, name)) {
        fl_error(file, line, col, "Variable '%s' is already declared in this scope", name);
        cg->had_error = true; return NULL;
    }
    Scope *sc = &cg->scopes[cg->scope_count - 1];
    if (sc->count >= sc->cap) {
        sc->cap = sc->cap == 0 ? 8 : sc->cap * 2;
        sc->vars = (VarSym *)fl_realloc(sc->vars, sc->cap * sizeof(VarSym));
    }
    VarSym *vs = &sc->vars[sc->count++];
    vs->name = fl_strdup_n(name, strlen(name));
    vs->c_name = fl_strdup_n(c_name, strlen(c_name));
    vs->type = fl_type_clone(type);
    vs->is_ref = is_ref;
    vs->is_param = (name && name[0] == '<');
    vs->used = false;
    vs->file = file;
    vs->line = line;
    vs->col = col;
    vs->zone_depth = cg->zone_depth;
    return vs;
}

static const VarSym *declare_var(CodeGen *cg, const char *name, const Type *type,
                                 const char *file, int line, int col) {
    char buf[256];
    snprintf(buf, sizeof(buf), "_fl_v_%s", name);
    return declare_var_ex(cg, name, buf, type, false, file, line, col);
}

static void emit_var_decl_prefix_c(const CodeGen *cg, const Type *t, const char *c_name, StrBuf *sb) {
    char *ct = c_type_str(t);
    sb_append(sb, ct);
    bool is_u = (strncmp(c_name, "_fl_v__", 7) == 0);
    if (!is_u && strncmp(c_name, "_fl_hv_", 7) == 0) {
        const char *p = c_name + 7;
        while (*p >= '0' && *p <= '9') p++;
        if (p[0] == '_' && p[1] == '_') is_u = true;
    }
    const char *unused = is_u ? " FL_MAYBE_UNUSED" : "";
    bool ptr_end = (ct[strlen(ct) - 1] == '*');
    if (cg->func_has_try || cg->td_depth > 0) {
        sb_printf(sb, "%svolatile%s %s", ptr_end ? "" : " ", unused, c_name);
    } else if (is_u) {
        sb_printf(sb, "%sFL_MAYBE_UNUSED %s", ptr_end ? "" : " ", c_name);
    } else {
        sb_printf(sb, "%s%s", ptr_end ? "" : " ", c_name);
    }
    free(ct);
}

static void clear_labels(CodeGen *cg) {
    for (size_t i = 0; i < cg->label_count; i++) free(cg->labels[i].name);
    free(cg->labels);
    cg->labels = NULL; cg->label_count = 0; cg->label_cap = 0;
}

static const LabelSym *lookup_label(const CodeGen *cg, const char *name) {
    for (size_t i = 0; i < cg->label_count; i++) {
        if (strcmp(cg->labels[i].name, name) == 0) return &cg->labels[i];
    }
    return NULL;
}

static bool expr_has_try(const Expr *e);
static bool stmt_list_has_try(const StmtList *list);

static bool expr_has_try(const Expr *e) {
    if (!e) return false;
    switch (e->kind) {
    case EXPR_LAMBDA: return false; /* compiled as a separate C function */
    case EXPR_ZONE: return stmt_list_has_try(&e->as.zone_expr.body);
    case EXPR_UNARY: return expr_has_try(e->as.unary.operand);
    case EXPR_BINARY: return expr_has_try(e->as.binary.left) || expr_has_try(e->as.binary.right);
    case EXPR_CAST: return expr_has_try(e->as.cast.expr);
    case EXPR_IS:   return expr_has_try(e->as.is_expr.expr);
    case EXPR_CALL:
        for (size_t i = 0; i < e->as.call.arg_count; i++) if (expr_has_try(e->as.call.args[i])) return true;
        return false;
    case EXPR_CALL_EXPR:
        if (expr_has_try(e->as.call_expr.callee)) return true;
        for (size_t i = 0; i < e->as.call_expr.arg_count; i++) if (expr_has_try(e->as.call_expr.args[i])) return true;
        return false;
    case EXPR_TUPLE:
        for (size_t i = 0; i < e->as.tuple.item_count; i++) if (expr_has_try(e->as.tuple.items[i])) return true;
        return false;
    case EXPR_LIST:
        for (size_t i = 0; i < e->as.list.item_count; i++) if (expr_has_try(e->as.list.items[i])) return true;
        return false;
    case EXPR_INDEX: return expr_has_try(e->as.index.target) || expr_has_try(e->as.index.index);
    case EXPR_FIELD: return expr_has_try(e->as.field.target);
    case EXPR_METHOD_CALL:
        if (expr_has_try(e->as.mcall.target)) return true;
        for (size_t i = 0; i < e->as.mcall.arg_count; i++) if (expr_has_try(e->as.mcall.args[i])) return true;
        return false;
    case EXPR_STRING:
        for (size_t i = 0; i < e->as.str.part_count; i++)
            if (e->as.str.parts[i].is_expr && expr_has_try(e->as.str.parts[i].expr)) return true;
        return false;
    default: return false;
    }
}

static bool stmt_list_has_try(const StmtList *list) {
    for (size_t i = 0; i < list->count; i++) {
        const Stmt *s = list->items[i];
        switch (s->kind) {
        case STMT_TRY: return true;
        case STMT_ZONE:   if (stmt_list_has_try(&s->as.zone_stmt.body)) return true; break;
        case STMT_KEEP:   if (expr_has_try(s->as.keep_stmt.value)) return true; break;
        case STMT_VAR_DECL: if (expr_has_try(s->as.var_decl.init)) return true; break;
        case STMT_ASSIGN: if (expr_has_try(s->as.assign.value)) return true; break;
        case STMT_LVALUE_ASSIGN: if (expr_has_try(s->as.lvalue_assign.value)) return true; break;
        case STMT_TUPLE_UNPACK: if (expr_has_try(s->as.unpack.value)) return true; break;
        case STMT_RETURN: if (expr_has_try(s->as.ret.value)) return true; break;
        case STMT_SHOW:   if (expr_has_try(s->as.show.value)) return true; break;
        case STMT_EXPR:   if (expr_has_try(s->as.expr_stmt.expr)) return true; break;
        case STMT_IF:
            for (size_t b = 0; b < s->as.if_stmt.branch_count; b++)
                if (stmt_list_has_try(&s->as.if_stmt.branches[b].body)) return true;
            if (s->as.if_stmt.has_else && stmt_list_has_try(&s->as.if_stmt.else_body)) return true;
            break;
        case STMT_MATCH:
            for (size_t c = 0; c < s->as.match_stmt.case_count; c++)
                if (stmt_list_has_try(&s->as.match_stmt.cases[c].body)) return true;
            if (s->as.match_stmt.has_else && stmt_list_has_try(&s->as.match_stmt.else_body)) return true;
            break;
        case STMT_REPEAT: if (stmt_list_has_try(&s->as.repeat_stmt.body)) return true; break;
        case STMT_FOR:    if (stmt_list_has_try(&s->as.for_stmt.body)) return true; break;
        case STMT_WHILE:  if (stmt_list_has_try(&s->as.while_stmt.body)) return true; break;
        default: break;
        }
    }
    return false;
}

static bool stmt_list_has_defer(const StmtList *list) {
    for (size_t i = 0; i < list->count; i++) {
        const Stmt *s = list->items[i];
        switch (s->kind) {
        case STMT_DEFER: return true;
        case STMT_ZONE:   if (stmt_list_has_defer(&s->as.zone_stmt.body)) return true; break;
        case STMT_IF:
            for (size_t b = 0; b < s->as.if_stmt.branch_count; b++)
                if (stmt_list_has_defer(&s->as.if_stmt.branches[b].body)) return true;
            if (s->as.if_stmt.has_else && stmt_list_has_defer(&s->as.if_stmt.else_body)) return true;
            break;
        case STMT_MATCH:
            for (size_t c = 0; c < s->as.match_stmt.case_count; c++)
                if (stmt_list_has_defer(&s->as.match_stmt.cases[c].body)) return true;
            if (s->as.match_stmt.has_else && stmt_list_has_defer(&s->as.match_stmt.else_body)) return true;
            break;
        case STMT_TRY:
            if (stmt_list_has_defer(&s->as.try_stmt.try_body) ||
                stmt_list_has_defer(&s->as.try_stmt.catch_body) ||
                (s->as.try_stmt.has_finally && stmt_list_has_defer(&s->as.try_stmt.finally_body))) return true;
            break;
        case STMT_REPEAT: if (stmt_list_has_defer(&s->as.repeat_stmt.body)) return true; break;
        case STMT_FOR:    if (stmt_list_has_defer(&s->as.for_stmt.body)) return true; break;
        case STMT_WHILE:  if (stmt_list_has_defer(&s->as.while_stmt.body)) return true; break;
        default: break;
        }
    }
    return false;
}

static bool expr_contains_lambda_try(const Expr *e);
static bool stmt_list_contains_any_try(const StmtList *list);

static bool expr_contains_lambda_try(const Expr *e) {
    if (!e) return false;
    switch (e->kind) {
    case EXPR_LAMBDA: return stmt_list_contains_any_try(&e->as.lambda.body);
    case EXPR_ZONE: return stmt_list_contains_any_try(&e->as.zone_expr.body);
    case EXPR_UNARY: return expr_contains_lambda_try(e->as.unary.operand);
    case EXPR_BINARY: return expr_contains_lambda_try(e->as.binary.left) || expr_contains_lambda_try(e->as.binary.right);
    case EXPR_CAST: return expr_contains_lambda_try(e->as.cast.expr);
    case EXPR_IS:   return expr_contains_lambda_try(e->as.is_expr.expr);
    case EXPR_CALL:
        for (size_t i = 0; i < e->as.call.arg_count; i++) if (expr_contains_lambda_try(e->as.call.args[i])) return true;
        return false;
    case EXPR_CALL_EXPR:
        if (expr_contains_lambda_try(e->as.call_expr.callee)) return true;
        for (size_t i = 0; i < e->as.call_expr.arg_count; i++) if (expr_contains_lambda_try(e->as.call_expr.args[i])) return true;
        return false;
    case EXPR_TUPLE:
        for (size_t i = 0; i < e->as.tuple.item_count; i++) if (expr_contains_lambda_try(e->as.tuple.items[i])) return true;
        return false;
    case EXPR_LIST:
        for (size_t i = 0; i < e->as.list.item_count; i++) if (expr_contains_lambda_try(e->as.list.items[i])) return true;
        return false;
    case EXPR_INDEX: return expr_contains_lambda_try(e->as.index.target) || expr_contains_lambda_try(e->as.index.index);
    case EXPR_FIELD: return expr_contains_lambda_try(e->as.field.target);
    case EXPR_METHOD_CALL:
        if (expr_contains_lambda_try(e->as.mcall.target)) return true;
        for (size_t i = 0; i < e->as.mcall.arg_count; i++) if (expr_contains_lambda_try(e->as.mcall.args[i])) return true;
        return false;
    case EXPR_STRING:
        for (size_t i = 0; i < e->as.str.part_count; i++)
            if (e->as.str.parts[i].is_expr && expr_contains_lambda_try(e->as.str.parts[i].expr)) return true;
        return false;
    default: return false;
    }
}

static bool stmt_list_contains_any_try(const StmtList *list) {
    for (size_t i = 0; i < list->count; i++) {
        const Stmt *s = list->items[i];
        switch (s->kind) {
        case STMT_TRY: return true;
        case STMT_ZONE:   if (stmt_list_contains_any_try(&s->as.zone_stmt.body)) return true; break;
        case STMT_KEEP:   if (expr_contains_lambda_try(s->as.keep_stmt.value)) return true; break;
        case STMT_VAR_DECL: if (expr_contains_lambda_try(s->as.var_decl.init)) return true; break;
        case STMT_ASSIGN: if (expr_contains_lambda_try(s->as.assign.value)) return true; break;
        case STMT_COMPOUND_ASSIGN: if (expr_contains_lambda_try(s->as.compound.value)) return true; break;
        case STMT_LVALUE_ASSIGN: if (expr_contains_lambda_try(s->as.lvalue_assign.value)) return true; break;
        case STMT_TUPLE_UNPACK: if (expr_contains_lambda_try(s->as.unpack.value)) return true; break;
        case STMT_RETURN: if (expr_contains_lambda_try(s->as.ret.value)) return true; break;
        case STMT_SHOW:   if (expr_contains_lambda_try(s->as.show.value)) return true; break;
        case STMT_EXPR:   if (expr_contains_lambda_try(s->as.expr_stmt.expr)) return true; break;
        case STMT_DEFER:  { Stmt *tmp = s->as.defer_stmt.stmt; StmtList one = { &tmp, 1, 1 }; if (stmt_list_contains_any_try(&one)) return true; break; }
        case STMT_IF:
            for (size_t b = 0; b < s->as.if_stmt.branch_count; b++) {
                if (expr_contains_lambda_try(s->as.if_stmt.branches[b].cond)) return true;
                if (stmt_list_contains_any_try(&s->as.if_stmt.branches[b].body)) return true;
            }
            if (s->as.if_stmt.has_else && stmt_list_contains_any_try(&s->as.if_stmt.else_body)) return true;
            break;
        case STMT_MATCH:
            if (expr_contains_lambda_try(s->as.match_stmt.subject)) return true;
            for (size_t c = 0; c < s->as.match_stmt.case_count; c++)
                if (stmt_list_contains_any_try(&s->as.match_stmt.cases[c].body)) return true;
            if (s->as.match_stmt.has_else && stmt_list_contains_any_try(&s->as.match_stmt.else_body)) return true;
            break;
        case STMT_REPEAT: if (stmt_list_contains_any_try(&s->as.repeat_stmt.body)) return true; break;
        case STMT_FOR:    if (stmt_list_contains_any_try(&s->as.for_stmt.body)) return true; break;
        case STMT_WHILE:
            if (expr_contains_lambda_try(s->as.while_stmt.cond)) return true;
            if (stmt_list_contains_any_try(&s->as.while_stmt.body)) return true;
            break;
        default: break;
        }
    }
    return false;
}

static bool program_has_try(const Program *prog) {
    if (stmt_list_contains_any_try(&prog->top_stmts)) return true;
    for (size_t i = 0; i < prog->func_count; i++) {
        if (stmt_list_contains_any_try(&prog->funcs[i].body)) return true;
    }
    for (size_t i = 0; i < prog->struct_count; i++) {
        for (size_t m = 0; m < prog->structs[i].method_count; m++) {
            if (stmt_list_contains_any_try(&prog->structs[i].methods[m].body)) return true;
        }
    }
    return false;
}

static bool collect_labels_list(CodeGen *cg, const StmtList *list, int tdepth, int tid, int defer_cnt, int zdepth) {
    int local_defers = defer_cnt;
    for (size_t i = 0; i < list->count; i++) {
        const Stmt *s = list->items[i];
        switch (s->kind) {
        case STMT_DEFER:
            local_defers++;
            break;
        case STMT_LABEL:
            if (lookup_label(cg, s->as.label.name)) {
                fl_error(s->file, s->line, s->col, "Duplicate label '%s'", s->as.label.name);
                cg->had_error = true; return false;
            }
            if (cg->label_count >= cg->label_cap) {
                cg->label_cap = cg->label_cap == 0 ? 8 : cg->label_cap * 2;
                cg->labels = (LabelSym *)fl_realloc(cg->labels, cg->label_cap * sizeof(LabelSym));
            }
            cg->labels[cg->label_count].name = fl_strdup_n(s->as.label.name, strlen(s->as.label.name));
            cg->labels[cg->label_count].try_depth = tdepth;
            cg->labels[cg->label_count].try_id = tid;
            cg->labels[cg->label_count].defer_count = local_defers;
            cg->labels[cg->label_count].zone_depth = zdepth;
            cg->labels[cg->label_count].line = s->line;
            cg->labels[cg->label_count].col = s->col;
            cg->label_count++;
            break;
        case STMT_ZONE:
            if (!collect_labels_list(cg, &s->as.zone_stmt.body, tdepth, tid, local_defers, zdepth + 1)) return false;
            break;
        case STMT_IF:
            for (size_t b = 0; b < s->as.if_stmt.branch_count; b++)
                if (!collect_labels_list(cg, &s->as.if_stmt.branches[b].body, tdepth, tid, local_defers, zdepth)) return false;
            if (s->as.if_stmt.has_else)
                if (!collect_labels_list(cg, &s->as.if_stmt.else_body, tdepth, tid, local_defers, zdepth)) return false;
            break;
        case STMT_MATCH:
            for (size_t c = 0; c < s->as.match_stmt.case_count; c++)
                if (!collect_labels_list(cg, &s->as.match_stmt.cases[c].body, tdepth, tid, local_defers, zdepth)) return false;
            if (s->as.match_stmt.has_else)
                if (!collect_labels_list(cg, &s->as.match_stmt.else_body, tdepth, tid, local_defers, zdepth)) return false;
            break;
        case STMT_TRY:
            if (!collect_labels_list(cg, &s->as.try_stmt.try_body, tdepth + 1, ++cg->next_try_id, local_defers, zdepth)) return false;
            if (!collect_labels_list(cg, &s->as.try_stmt.catch_body, tdepth, tid, local_defers, zdepth)) return false;
            if (s->as.try_stmt.has_finally && !collect_labels_list(cg, &s->as.try_stmt.finally_body, tdepth, tid, local_defers, zdepth)) return false;
            break;
        case STMT_REPEAT: if (!collect_labels_list(cg, &s->as.repeat_stmt.body, tdepth, tid, local_defers, zdepth)) return false; break;
        case STMT_FOR:    if (!collect_labels_list(cg, &s->as.for_stmt.body, tdepth, tid, local_defers, zdepth)) return false; break;
        case STMT_WHILE:  if (!collect_labels_list(cg, &s->as.while_stmt.body, tdepth, tid, local_defers, zdepth)) return false; break;
        default: break;
        }
    }
    return true;
}

static const char *bin_op_c(TokKind op) {
    switch (op) {
    case TOK_PLUS:    return "+";
    case TOK_MINUS:   return "-";
    case TOK_STAR:    return "*";
    case TOK_SLASH:   return "/";
    case TOK_PERCENT: return "%";
    case TOK_AMP:     return "&";
    case TOK_PIPE:    return "|";
    case TOK_CARET:   return "^";
    case TOK_SHL:     return "<<";
    case TOK_SHR:     return ">>";
    case TOK_EQEQ:    return "==";
    case TOK_NEQ:     return "!=";
    case TOK_LT:      return "<";
    case TOK_LE:      return "<=";
    case TOK_GT:      return ">";
    case TOK_GE:      return ">=";
    case TOK_KW_AND:  return "&&";
    case TOK_KW_OR:   return "||";
    default:          return "?";
    }
}

static const char *printf_spec_for(TypeKind k) {
    switch (k) {
    case TY_INT:   return "%\" PRId64 \"";
    case TY_I8:    return "%\" PRId8 \"";
    case TY_I16:   return "%\" PRId16 \"";
    case TY_I32:   return "%\" PRId32 \"";
    case TY_U8:    return "%\" PRIu8 \"";
    case TY_U16:   return "%\" PRIu16 \"";
    case TY_U32:   return "%\" PRIu32 \"";
    case TY_U64:   return "%\" PRIu64 \"";
    case TY_FLOAT: return "%.15g";
    case TY_PTR:
    case TY_TPTR:  return "%p";
    default:       return "%s";
    }
}

/* ---- Forward Declarations ---- */

static bool gen_expr(CodeGen *cg, const Expr *e, StrBuf *out, Type **out_type,
                     bool allow_void, const Type *expected_type);
static bool gen_stmt_list(CodeGen *cg, const StmtList *list, StrBuf *out);
static bool gen_stmt(CodeGen *cg, const Stmt *s, StrBuf *out);
static bool gen_lvalue_ptr(CodeGen *cg, const Expr *e, StrBuf *out_ptr, Type **out_type,
                           bool allow_map_get, bool fixed_arr_to_elem0);
static const Type *peek_lval_type(CodeGen *cg, const Expr *e);
static bool gen_lvalue_ptr_try_fixed(CodeGen *cg, const Expr *e, StrBuf *out_ptr, Type **out_type);
static void emit_fn_sig(const CodeGen *cg, const FuncDecl *fn, const StructDecl *owner, StrBuf *out);
static bool gen_func_body(CodeGen *cg, const FuncDecl *fn, const StructDecl *owner, StrBuf *body);
static bool check_raw_cycle_struct(const CodeGen *cg, int sidx, int *stack, size_t depth);
static bool check_static_assert(CodeGen *cg, const Expr *cond, const char *msg,
                                const char *file, int line, int col, size_t max_const_idx,
                                StrBuf *c_out, bool is_top_level);

/* ---- Generic Type Substitution & Monomorphization ---- */

static void subst_expr_types(Expr *e, char *const *tp_names, Type *const *tp_vals, size_t tp_count);
static void subst_stmt_list_types(StmtList *list, char *const *tp_names, Type *const *tp_vals, size_t tp_count);

static int find_tp_idx(const char *name, char *const *tp_names, size_t tp_count) {
    if (!name) return -1;
    for (size_t i = 0; i < tp_count; i++) {
        if (strcmp(tp_names[i], name) == 0) return (int)i;
    }
    return -1;
}

static void subst_type(Type *t, char *const *tp_names, Type *const *tp_vals, size_t tp_count) {
    if (!t || tp_count == 0) return;
    if ((t->kind == TY_STRUCT || t->kind == TY_RAW_STRUCT || t->kind == TY_ENUM) &&
        t->type_arg_count == 0 && t->name) {
        int ti = find_tp_idx(t->name, tp_names, tp_count);
        if (ti >= 0) {
            copy_type_into(t, tp_vals[ti]);
            return;
        }
    }
    if (t->key) subst_type(t->key, tp_names, tp_vals, tp_count);
    if (t->elem) subst_type(t->elem, tp_names, tp_vals, tp_count);
    if (t->arr_len_expr) subst_expr_types(t->arr_len_expr, tp_names, tp_vals, tp_count);
    for (size_t i = 0; i < t->param_count; i++) subst_type(t->params[i], tp_names, tp_vals, tp_count);
    for (size_t i = 0; i < t->type_arg_count; i++) subst_type(t->type_args[i], tp_names, tp_vals, tp_count);
}

static void subst_expr_types(Expr *e, char *const *tp_names, Type *const *tp_vals, size_t tp_count) {
    if (!e || tp_count == 0) return;
    switch (e->kind) {
    case EXPR_STRING:
        for (size_t i = 0; i < e->as.str.part_count; i++)
            if (e->as.str.parts[i].is_expr) subst_expr_types(e->as.str.parts[i].expr, tp_names, tp_vals, tp_count);
        break;
    case EXPR_UNARY:
        subst_expr_types(e->as.unary.operand, tp_names, tp_vals, tp_count);
        break;
    case EXPR_BINARY:
        subst_expr_types(e->as.binary.left, tp_names, tp_vals, tp_count);
        subst_expr_types(e->as.binary.right, tp_names, tp_vals, tp_count);
        break;
    case EXPR_CAST:
        subst_expr_types(e->as.cast.expr, tp_names, tp_vals, tp_count);
        subst_type(e->as.cast.target_type, tp_names, tp_vals, tp_count);
        break;
    case EXPR_IS:
        subst_expr_types(e->as.is_expr.expr, tp_names, tp_vals, tp_count);
        subst_type(e->as.is_expr.target_type, tp_names, tp_vals, tp_count);
        break;
    case EXPR_SIZEOF:
        subst_type(e->as.sizeof_expr.target_type, tp_names, tp_vals, tp_count);
        break;
    case EXPR_CALL:
        for (size_t i = 0; i < e->as.call.type_arg_count; i++)
            subst_type(e->as.call.type_args[i], tp_names, tp_vals, tp_count);
        for (size_t i = 0; i < e->as.call.arg_count; i++)
            subst_expr_types(e->as.call.args[i], tp_names, tp_vals, tp_count);
        break;
    case EXPR_CALL_EXPR:
        subst_expr_types(e->as.call_expr.callee, tp_names, tp_vals, tp_count);
        for (size_t i = 0; i < e->as.call_expr.arg_count; i++)
            subst_expr_types(e->as.call_expr.args[i], tp_names, tp_vals, tp_count);
        break;
    case EXPR_TUPLE:
        for (size_t i = 0; i < e->as.tuple.item_count; i++)
            subst_expr_types(e->as.tuple.items[i], tp_names, tp_vals, tp_count);
        break;
    case EXPR_LIST:
        for (size_t i = 0; i < e->as.list.item_count; i++)
            subst_expr_types(e->as.list.items[i], tp_names, tp_vals, tp_count);
        break;
    case EXPR_INDEX:
        subst_expr_types(e->as.index.target, tp_names, tp_vals, tp_count);
        subst_expr_types(e->as.index.index, tp_names, tp_vals, tp_count);
        break;
    case EXPR_FIELD:
        subst_expr_types(e->as.field.target, tp_names, tp_vals, tp_count);
        break;
    case EXPR_METHOD_CALL:
        subst_expr_types(e->as.mcall.target, tp_names, tp_vals, tp_count);
        for (size_t i = 0; i < e->as.mcall.arg_count; i++)
            subst_expr_types(e->as.mcall.args[i], tp_names, tp_vals, tp_count);
        break;
    case EXPR_ZONE:
        subst_stmt_list_types(&e->as.zone_expr.body, tp_names, tp_vals, tp_count);
        break;
    case EXPR_LAMBDA:
        for (size_t i = 0; i < e->as.lambda.param_count; i++)
            subst_type(e->as.lambda.params[i].type, tp_names, tp_vals, tp_count);
        subst_type(e->as.lambda.ret_type, tp_names, tp_vals, tp_count);
        subst_stmt_list_types(&e->as.lambda.body, tp_names, tp_vals, tp_count);
        break;
    default:
        break;
    }
}

static void subst_stmt_types(Stmt *s, char *const *tp_names, Type *const *tp_vals, size_t tp_count) {
    if (!s || tp_count == 0) return;
    switch (s->kind) {
    case STMT_VAR_DECL:
        subst_type(s->as.var_decl.ann_type, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.var_decl.init, tp_names, tp_vals, tp_count);
        break;
    case STMT_ASSIGN:
        subst_expr_types(s->as.assign.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_COMPOUND_ASSIGN:
        subst_expr_types(s->as.compound.target, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.compound.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_LVALUE_ASSIGN:
        subst_expr_types(s->as.lvalue_assign.target, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.lvalue_assign.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_TUPLE_UNPACK:
        subst_expr_types(s->as.unpack.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_SHOW:
        subst_expr_types(s->as.show.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_RETURN:
        subst_expr_types(s->as.ret.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_THROW:
        subst_expr_types(s->as.throw_stmt.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_DEFER:
        subst_stmt_types(s->as.defer_stmt.stmt, tp_names, tp_vals, tp_count);
        break;
    case STMT_ASM:
        for (size_t i = 0; i < s->as.asm_stmt.operand_count; i++)
            subst_expr_types(s->as.asm_stmt.operands[i].expr, tp_names, tp_vals, tp_count);
        break;
    case STMT_ASSERT:
        subst_expr_types(s->as.assert_stmt.cond, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.assert_stmt.msg, tp_names, tp_vals, tp_count);
        break;
    case STMT_STATIC_ASSERT:
        subst_expr_types(s->as.static_assert_stmt.cond, tp_names, tp_vals, tp_count);
        break;
    case STMT_ZONE:
        subst_stmt_list_types(&s->as.zone_stmt.body, tp_names, tp_vals, tp_count);
        break;
    case STMT_KEEP:
        subst_expr_types(s->as.keep_stmt.value, tp_names, tp_vals, tp_count);
        break;
    case STMT_IF:
        for (size_t i = 0; i < s->as.if_stmt.branch_count; i++) {
            subst_expr_types(s->as.if_stmt.branches[i].cond, tp_names, tp_vals, tp_count);
            subst_stmt_list_types(&s->as.if_stmt.branches[i].body, tp_names, tp_vals, tp_count);
        }
        subst_stmt_list_types(&s->as.if_stmt.else_body, tp_names, tp_vals, tp_count);
        break;
    case STMT_MATCH:
        subst_expr_types(s->as.match_stmt.subject, tp_names, tp_vals, tp_count);
        for (size_t i = 0; i < s->as.match_stmt.case_count; i++) {
            subst_expr_types(s->as.match_stmt.cases[i].pattern, tp_names, tp_vals, tp_count);
            subst_stmt_list_types(&s->as.match_stmt.cases[i].body, tp_names, tp_vals, tp_count);
        }
        subst_stmt_list_types(&s->as.match_stmt.else_body, tp_names, tp_vals, tp_count);
        break;
    case STMT_TRY:
        subst_stmt_list_types(&s->as.try_stmt.try_body, tp_names, tp_vals, tp_count);
        subst_stmt_list_types(&s->as.try_stmt.catch_body, tp_names, tp_vals, tp_count);
        if (s->as.try_stmt.has_finally) subst_stmt_list_types(&s->as.try_stmt.finally_body, tp_names, tp_vals, tp_count);
        break;
    case STMT_REPEAT:
        subst_expr_types(s->as.repeat_stmt.count, tp_names, tp_vals, tp_count);
        subst_stmt_list_types(&s->as.repeat_stmt.body, tp_names, tp_vals, tp_count);
        break;
    case STMT_FOR:
        subst_expr_types(s->as.for_stmt.start, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.for_stmt.end, tp_names, tp_vals, tp_count);
        subst_expr_types(s->as.for_stmt.step, tp_names, tp_vals, tp_count);
        subst_stmt_list_types(&s->as.for_stmt.body, tp_names, tp_vals, tp_count);
        break;
    case STMT_WHILE:
        subst_expr_types(s->as.while_stmt.cond, tp_names, tp_vals, tp_count);
        subst_stmt_list_types(&s->as.while_stmt.body, tp_names, tp_vals, tp_count);
        break;
    case STMT_EXPR:
        subst_expr_types(s->as.expr_stmt.expr, tp_names, tp_vals, tp_count);
        break;
    default:
        break;
    }
}

static void subst_stmt_list_types(StmtList *list, char *const *tp_names, Type *const *tp_vals, size_t tp_count) {
    for (size_t i = 0; i < list->count; i++) subst_stmt_types(list->items[i], tp_names, tp_vals, tp_count);
}

static void subst_func_types(FuncDecl *fn, char *const *tp_names, Type *const *tp_vals, size_t tp_count) {
    for (size_t i = 0; i < fn->param_count; i++) subst_type(fn->params[i].type, tp_names, tp_vals, tp_count);
    subst_type(fn->ret_type, tp_names, tp_vals, tp_count);
    subst_stmt_list_types(&fn->body, tp_names, tp_vals, tp_count);
}

static int cg_add_struct(CodeGen *cg, StructDecl st) {
    size_t old_cap = cg->struct_cap;
    if (cg->struct_count >= cg->struct_cap) {
        size_t nc = cg->struct_cap == 0 ? 8 : cg->struct_cap * 2;
        cg->structs = (StructDecl *)fl_realloc(cg->structs, nc * sizeof(StructDecl));
        cg->struct_need_new = (bool *)fl_realloc(cg->struct_need_new, nc * sizeof(bool));
        cg->struct_need_cons = (bool *)fl_realloc(cg->struct_need_cons, nc * sizeof(bool));
        cg->struct_emitted = (bool *)fl_realloc(cg->struct_emitted, nc * sizeof(bool));
        cg->struct_methods_done = (bool *)fl_realloc(cg->struct_methods_done, nc * sizeof(bool));
        memset(cg->struct_need_new + old_cap, 0, (nc - old_cap) * sizeof(bool));
        memset(cg->struct_need_cons + old_cap, 0, (nc - old_cap) * sizeof(bool));
        memset(cg->struct_emitted + old_cap, 0, (nc - old_cap) * sizeof(bool));
        memset(cg->struct_methods_done + old_cap, 0, (nc - old_cap) * sizeof(bool));
        cg->struct_cap = nc;
    }
    int idx = (int)cg->struct_count++;
    cg->structs[idx] = st;
    return idx;
}

static int cg_add_func(CodeGen *cg, FuncDecl fn) {
    size_t old_cap = cg->func_cap;
    if (cg->func_count >= cg->func_cap) {
        size_t nc = cg->func_cap == 0 ? 8 : cg->func_cap * 2;
        cg->funcs = (FuncDecl *)fl_realloc(cg->funcs, nc * sizeof(FuncDecl));
        cg->func_body_done = (bool *)fl_realloc(cg->func_body_done, nc * sizeof(bool));
        memset(cg->func_body_done + old_cap, 0, (nc - old_cap) * sizeof(bool));
        cg->func_cap = nc;
    }
    int idx = (int)cg->func_count++;
    cg->funcs[idx] = fn;
    return idx;
}

static char *make_mangled_name(const CodeGen *cg, const char *base,
                               Type *const *args, size_t arg_count, bool is_struct) {
    StrBuf sb = {0};
    sb_printf(&sb, "%s__G", base);
    for (size_t i = 0; i < arg_count; i++) {
        char *k = type_key(args[i]);
        sb_printf(&sb, "__%s", k);
        free(k);
    }
    bool collision = is_struct ? (find_struct_idx(cg, sb.data) >= 0) : (find_func_idx(cg, sb.data) >= 0);
    if (!collision) return sb.data;
    for (unsigned int suffix = 2; ; suffix++) {
        StrBuf cand = {0};
        sb_printf(&cand, "%s_%u", sb.data, suffix);
        bool c2 = is_struct ? (find_struct_idx(cg, cand.data) >= 0) : (find_func_idx(cg, cand.data) >= 0);
        if (!c2) { sb_free(&sb); return cand.data; }
        sb_free(&cand);
    }
}

static int find_gen_inst(const GenInst *insts, size_t count, int tmpl_idx,
                         Type *const *args, size_t arg_count) {
    for (size_t i = 0; i < count; i++) {
        if (insts[i].tmpl_idx != tmpl_idx || insts[i].arg_count != arg_count) continue;
        bool match = true;
        for (size_t j = 0; j < arg_count; j++) {
            if (!fl_type_eq(insts[i].args[j], args[j])) { match = false; break; }
        }
        if (match) return insts[i].concrete_idx;
    }
    return -1;
}

static void push_gen_inst(GenInst **arr, size_t *count, size_t *cap,
                          int tmpl_idx, Type *const *args, size_t arg_count,
                          int concrete_idx, const char *file, int line, int col) {
    if (*count >= *cap) {
        *cap = *cap == 0 ? 8 : *cap * 2;
        *arr = (GenInst *)fl_realloc(*arr, *cap * sizeof(GenInst));
    }
    GenInst *gi = &(*arr)[(*count)++];
    gi->tmpl_idx = tmpl_idx;
    gi->arg_count = arg_count;
    gi->args = (Type **)fl_calloc(arg_count, sizeof(Type *));
    for (size_t i = 0; i < arg_count; i++) gi->args[i] = fl_type_clone(args[i]);
    gi->concrete_idx = concrete_idx;
    gi->inst_file = file;
    gi->inst_line = line;
    gi->inst_col = col;
}

static int instantiate_struct(CodeGen *cg, int gsi, Type *const *resolved_args,
                              const char *file, int line, int col) {
    const StructDecl *tmpl = cg->gen_structs[gsi];
    size_t tp_count = tmpl->type_param_count;
    int existing = find_gen_inst(cg->gen_struct_insts, cg->gen_struct_inst_count,
                                 gsi, resolved_args, tp_count);
    if (existing >= 0) return existing;

    if (!tmpl->is_raw && fs_disallow(cg, file, line, col, "Generic heap structs are")) return -1;

    char *mangled = make_mangled_name(cg, tmpl->name, resolved_args, tp_count, true);
    StructDecl st = fl_struct_clone(tmpl);
    free(st.name);
    st.name = mangled;
    char **tp_names = st.type_params;
    st.type_params = NULL;
    st.type_param_count = 0;
    st.gen_template_name = fl_strdup_n(tmpl->name, strlen(tmpl->name));
    st.gen_type_arg_count = tp_count;
    st.gen_type_args = (Type **)fl_calloc(tp_count, sizeof(Type *));
    for (size_t i = 0; i < tp_count; i++) st.gen_type_args[i] = fl_type_clone(resolved_args[i]);

    for (size_t f = 0; f < st.field_count; f++)
        subst_type(st.fields[f].type, tp_names, resolved_args, tp_count);
    for (size_t m = 0; m < st.method_count; m++)
        subst_func_types(&st.methods[m], tp_names, resolved_args, tp_count);
    for (size_t sa = 0; sa < st.static_assert_count; sa++)
        subst_expr_types(st.static_asserts[sa].cond, tp_names, resolved_args, tp_count);
    for (size_t i = 0; i < tp_count; i++) free(tp_names[i]);
    free(tp_names);

    int sidx = cg_add_struct(cg, st);
    push_gen_inst(&cg->gen_struct_insts, &cg->gen_struct_inst_count, &cg->gen_struct_inst_cap,
                  gsi, resolved_args, tp_count, sidx, file, line, col);

    /* Validate and resolve fields (re-index cg->structs[sidx] because nested inst may realloc) */
    size_t fcount = cg->structs[sidx].field_count;
    for (size_t f = 0; f < fcount; f++) {
        for (size_t g = 0; g < f; g++) {
            if (strcmp(cg->structs[sidx].fields[f].name, cg->structs[sidx].fields[g].name) == 0) {
                fl_error(cg->structs[sidx].file, cg->structs[sidx].fields[f].line, cg->structs[sidx].fields[f].col,
                         "Duplicate field '%s' in '%s'", cg->structs[sidx].fields[f].name, tmpl->name);
                cg->had_error = true; return -1;
            }
        }
        bool is_weak = cg->structs[sidx].fields[f].is_weak;
        bool is_raw = cg->structs[sidx].is_raw;
        bool is_union = cg->structs[sidx].is_union;
        const char *st_file = cg->structs[sidx].file;
        int fline = cg->structs[sidx].fields[f].line;
        int fcol = cg->structs[sidx].fields[f].col;
        if (is_weak) {
            if (fs_disallow(cg, st_file, fline, fcol, "'weak' fields are")) return -1;
            if (is_raw) {
                fl_error(st_file, fline, fcol, "'weak' field '%s' is not allowed inside %s '%s'",
                         cg->structs[sidx].fields[f].name, is_union ? "raw union" : "raw struct", tmpl->name);
                cg->had_error = true; return -1;
            }
        }
        Type *ft_copy = fl_type_clone(cg->structs[sidx].fields[f].type);
        if (!resolve_type(cg, ft_copy, st_file, fline, fcol)) {
            fl_type_free(ft_copy);
            fprintf(stderr, "  note: while instantiating generic type '%s' at %s:%d:%d\n",
                    tmpl->name, file ? file : "<input>", line, col);
            return -1;
        }
        fl_type_free(cg->structs[sidx].fields[f].type);
        cg->structs[sidx].fields[f].type = ft_copy;
        if (is_weak && ft_copy->kind != TY_STRUCT) {
            char *fs = fl_type_to_str(ft_copy);
            fl_error(st_file, fline, fcol, "'weak' field '%s' in struct '%s' must reference a heap struct, got %s",
                     cg->structs[sidx].fields[f].name, tmpl->name, fs);
            free(fs); cg->had_error = true; return -1;
        }
        if (is_raw && !is_fixed_size_type(ft_copy)) {
            char *fs = fl_type_to_str(ft_copy);
            fl_error(st_file, fline, fcol, "%s '%s' field '%s' must be a fixed-size type, got %s",
                     is_union ? "Raw union" : "Raw struct", tmpl->name, cg->structs[sidx].fields[f].name, fs);
            free(fs);
            fprintf(stderr, "  note: while instantiating generic type '%s' at %s:%d:%d\n",
                    tmpl->name, file ? file : "<input>", line, col);
            cg->had_error = true; return -1;
        }
    }

    size_t mcount = cg->structs[sidx].method_count;
    for (size_t m = 0; m < mcount; m++) {
        for (size_t k = 0; k < m; k++) {
            if (strcmp(cg->structs[sidx].methods[m].name, cg->structs[sidx].methods[k].name) == 0) {
                fl_error(cg->structs[sidx].methods[m].file, cg->structs[sidx].methods[m].line,
                         cg->structs[sidx].methods[m].col, "Duplicate method '%s' in '%s'",
                         cg->structs[sidx].methods[m].name, tmpl->name);
                cg->had_error = true; return -1;
            }
        }
        if (lookup_field(&cg->structs[sidx], cg->structs[sidx].methods[m].name)) {
            fl_error(cg->structs[sidx].methods[m].file, cg->structs[sidx].methods[m].line,
                     cg->structs[sidx].methods[m].col, "Method '%s' conflicts with field of the same name in '%s'",
                     cg->structs[sidx].methods[m].name, tmpl->name);
            cg->had_error = true; return -1;
        }
        const char *mf = cg->structs[sidx].methods[m].file;
        int ml = cg->structs[sidx].methods[m].line;
        int mc = cg->structs[sidx].methods[m].col;
        Type *rt_copy = fl_type_clone(cg->structs[sidx].methods[m].ret_type);
        if (!resolve_type(cg, rt_copy, mf, ml, mc)) { fl_type_free(rt_copy); return -1; }
        fl_type_free(cg->structs[sidx].methods[m].ret_type);
        cg->structs[sidx].methods[m].ret_type = rt_copy;
        size_t pcount = cg->structs[sidx].methods[m].param_count;
        for (size_t p = 0; p < pcount; p++) {
            int pl = cg->structs[sidx].methods[m].params[p].line;
            int pc = cg->structs[sidx].methods[m].params[p].col;
            Type *pt_copy = fl_type_clone(cg->structs[sidx].methods[m].params[p].type);
            if (!resolve_type(cg, pt_copy, mf, pl, pc)) { fl_type_free(pt_copy); return -1; }
            fl_type_free(cg->structs[sidx].methods[m].params[p].type);
            cg->structs[sidx].methods[m].params[p].type = pt_copy;
        }
    }

    int stk[64];
    if (!check_raw_cycle_struct(cg, sidx, stk, 0)) { cg->had_error = true; return -1; }
    size_t sacount = cg->structs[sidx].static_assert_count;
    for (size_t sa = 0; sa < sacount; sa++) {
        Expr *sa_cond = fl_expr_clone(cg->structs[sidx].static_asserts[sa].cond);
        char *sa_msg = cg->structs[sidx].static_asserts[sa].msg
                       ? fl_strdup_n(cg->structs[sidx].static_asserts[sa].msg, strlen(cg->structs[sidx].static_asserts[sa].msg))
                       : NULL;
        const char *sa_file = cg->structs[sidx].static_asserts[sa].file;
        int sa_line = cg->structs[sidx].static_asserts[sa].line;
        int sa_col = cg->structs[sidx].static_asserts[sa].col;
        bool ok_sa = check_static_assert(cg, sa_cond, sa_msg, sa_file, sa_line, sa_col,
                                         cg->prog->const_count, NULL, true);
        fl_expr_free(sa_cond);
        free(sa_msg);
        if (!ok_sa) {
            fprintf(stderr, "  note: while instantiating generic type '%s' at %s:%d:%d\n",
                    tmpl->name, file ? file : "<input>", line, col);
            return -1;
        }
    }
    return sidx;
}

static int instantiate_func(CodeGen *cg, int gfi, Type *const *resolved_args,
                            const char *file, int line, int col) {
    const FuncDecl *tmpl = cg->gen_funcs[gfi];
    size_t tp_count = tmpl->type_param_count;
    int existing = find_gen_inst(cg->gen_func_insts, cg->gen_func_inst_count,
                                 gfi, resolved_args, tp_count);
    if (existing >= 0) return existing;

    char *mangled = make_mangled_name(cg, tmpl->name, resolved_args, tp_count, false);
    FuncDecl fn = fl_func_clone(tmpl);
    free(fn.name);
    fn.name = mangled;
    fn.is_internal = true;
    char **tp_names = fn.type_params;
    fn.type_params = NULL;
    fn.type_param_count = 0;
    subst_func_types(&fn, tp_names, resolved_args, tp_count);
    for (size_t i = 0; i < tp_count; i++) free(tp_names[i]);
    free(tp_names);

    int fidx = cg_add_func(cg, fn);
    push_gen_inst(&cg->gen_func_insts, &cg->gen_func_inst_count, &cg->gen_func_inst_cap,
                  gfi, resolved_args, tp_count, fidx, file, line, col);

    const char *ff = cg->funcs[fidx].file;
    int fl = cg->funcs[fidx].line, fc = cg->funcs[fidx].col;
    Type *rt_copy = fl_type_clone(cg->funcs[fidx].ret_type);
    if (!resolve_type(cg, rt_copy, ff, fl, fc)) {
        fl_type_free(rt_copy);
        fprintf(stderr, "  note: while instantiating generic function '%s' at %s:%d:%d\n",
                tmpl->name, file ? file : "<input>", line, col);
        return -1;
    }
    fl_type_free(cg->funcs[fidx].ret_type);
    cg->funcs[fidx].ret_type = rt_copy;
    size_t pcount = cg->funcs[fidx].param_count;
    for (size_t p = 0; p < pcount; p++) {
        int pl = cg->funcs[fidx].params[p].line, pc = cg->funcs[fidx].params[p].col;
        Type *pt_copy = fl_type_clone(cg->funcs[fidx].params[p].type);
        if (!resolve_type(cg, pt_copy, ff, pl, pc)) {
            fl_type_free(pt_copy);
            fprintf(stderr, "  note: while instantiating generic function '%s' at %s:%d:%d\n",
                    tmpl->name, file ? file : "<input>", line, col);
            return -1;
        }
        fl_type_free(cg->funcs[fidx].params[p].type);
        cg->funcs[fidx].params[p].type = pt_copy;
    }
    return fidx;
}

static bool unify_type_pattern(CodeGen *cg, const Type *pat, const Type *actual,
                               char *const *tp_names, size_t tp_count,
                               Type **inferred, bool *from_lit, uint64_t *lit_val, bool *lit_neg,
                               const Expr *arg_expr, const char *ctx_name,
                               const char *file, int line, int col) {
    if (!pat || !actual) return true;
    if ((pat->kind == TY_STRUCT || pat->kind == TY_RAW_STRUCT || pat->kind == TY_ENUM) &&
        pat->type_arg_count == 0 && pat->name) {
        int ti = find_tp_idx(pat->name, tp_names, tp_count);
        if (ti >= 0) {
            if (arg_expr && arg_expr->kind == EXPR_NULL) return true;
            uint64_t lv = 0; bool lneg = false;
            bool is_plain_lit = extract_int_lit(arg_expr, &lv, &lneg) &&
                                !(arg_expr && arg_expr->kind == EXPR_INT && (arg_expr->as.int_lit.is_u64 || arg_expr->as.int_lit.is_char));
            if (!inferred[ti]) {
                inferred[ti] = fl_type_clone(actual);
                from_lit[ti] = is_plain_lit;
                lit_val[ti] = lv;
                lit_neg[ti] = lneg;
                return true;
            }
            if (fl_type_eq(inferred[ti], actual)) return true;
            if (is_int_type(inferred[ti]) && is_int_type(actual)) {
                if (from_lit[ti] && int_val_fits_kind(lit_val[ti], lit_neg[ti], actual->kind)) {
                    fl_type_free(inferred[ti]);
                    inferred[ti] = fl_type_clone(actual);
                    from_lit[ti] = false;
                    return true;
                }
                if (is_plain_lit && int_val_fits_kind(lv, lneg, inferred[ti]->kind)) return true;
                if (int_widens(actual->kind, inferred[ti]->kind)) return true;
                if (int_widens(inferred[ti]->kind, actual->kind)) {
                    fl_type_free(inferred[ti]);
                    inferred[ti] = fl_type_clone(actual);
                    from_lit[ti] = false;
                    return true;
                }
            } else if (inferred[ti]->kind == TY_FLOAT && is_int_type(actual)) {
                return true;
            } else if (actual->kind == TY_FLOAT && is_int_type(inferred[ti]) && from_lit[ti]) {
                fl_type_free(inferred[ti]);
                inferred[ti] = fl_type_prim(TY_FLOAT);
                from_lit[ti] = false;
                return true;
            }
            char *s1 = fl_type_to_str(inferred[ti]), *s2 = fl_type_to_str(actual);
            fl_error(file, line, col, "Cannot infer type parameter '%s' for '%s': conflicting types %s and %s",
                     tp_names[ti], ctx_name, s1, s2);
            free(s1); free(s2); cg->had_error = true; return false;
        }
    }
    if ((pat->kind == TY_STRUCT || pat->kind == TY_RAW_STRUCT) && pat->type_arg_count > 0) {
        if (actual->kind != TY_STRUCT && actual->kind != TY_RAW_STRUCT) return true;
        const StructDecl *st = lookup_struct(cg, actual->name);
        if (!st || !st->gen_template_name || strcmp(st->gen_template_name, pat->name) != 0 ||
            st->gen_type_arg_count != pat->type_arg_count) return true;
        for (size_t i = 0; i < pat->type_arg_count; i++) {
            if (!unify_type_pattern(cg, pat->type_args[i], st->gen_type_args[i], tp_names, tp_count,
                                    inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col))
                return false;
        }
        return true;
    }
    if (pat->kind == TY_LIST && actual->kind == TY_LIST)
        return unify_type_pattern(cg, pat->elem, actual->elem, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col);
    if (pat->kind == TY_TPTR && actual->kind == TY_TPTR)
        return unify_type_pattern(cg, pat->elem, actual->elem, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col);
    if (pat->kind == TY_FIXED_ARR && actual->kind == TY_FIXED_ARR)
        return unify_type_pattern(cg, pat->elem, actual->elem, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col);
    if (pat->kind == TY_MAP && actual->kind == TY_MAP)
        return unify_type_pattern(cg, pat->key, actual->key, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col) &&
               unify_type_pattern(cg, pat->elem, actual->elem, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col);
    if (pat->kind == TY_TUPLE && actual->kind == TY_TUPLE && pat->param_count == actual->param_count) {
        for (size_t i = 0; i < pat->param_count; i++) {
            if (!unify_type_pattern(cg, pat->params[i], actual->params[i], tp_names, tp_count,
                                    inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col))
                return false;
        }
        return true;
    }
    if (pat->kind == TY_FN && actual->kind == TY_FN && pat->param_count == actual->param_count) {
        for (size_t i = 0; i < pat->param_count; i++) {
            if (!unify_type_pattern(cg, pat->params[i], actual->params[i], tp_names, tp_count,
                                    inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col))
                return false;
        }
        return unify_type_pattern(cg, pat->elem, actual->elem, tp_names, tp_count,
                                  inferred, from_lit, lit_val, lit_neg, NULL, ctx_name, file, line, col);
    }
    return true;
}

/* ---- LValue Address Helper (powers addr_of, compound assign, raw struct methods) ---- */

static bool is_tuple_index_field(const char *field, size_t *out_idx) {
    if (!field || field[0] < '0' || field[0] > '9') return false;
    size_t v = 0;
    for (const char *p = field; *p; p++) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (size_t)(*p - '0');
    }
    *out_idx = v;
    return true;
}

static bool gen_lvalue_ptr(CodeGen *cg, const Expr *e, StrBuf *out_ptr, Type **out_type,
                           bool allow_map_get, bool fixed_arr_to_elem0) {
    if (e->kind == EXPR_UNARY && e->as.unary.op == TOK_STAR) {
        StrBuf pb = {0}; Type *pt = NULL;
        if (!gen_expr(cg, e->as.unary.operand, &pb, &pt, false, NULL)) { sb_free(&pb); return false; }
        if (pt->kind != TY_TPTR) {
            char *ts = fl_type_to_str(pt);
            fl_error(e->file, e->line, e->col, "Cannot dereference value of type %s", ts);
            free(ts); fl_type_free(pt); sb_free(&pb); cg->had_error = true; return false;
        }
        char *ct = c_type_str(pt);
        if (cg->freestanding) {
            if (fixed_arr_to_elem0 && pt->elem->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "((%s)->data)", pb.data);
                *out_type = fl_type_clone(pt->elem->elem);
            } else {
                sb_printf(out_ptr, "(%s)", pb.data);
                *out_type = fl_type_clone(pt->elem);
            }
        } else {
            cg->need_chk_ptr = true; cg->need_throw = true;
            if (fixed_arr_to_elem0 && pt->elem->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "(((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\"))->data)", ct, pb.data);
                *out_type = fl_type_clone(pt->elem->elem);
            } else {
                sb_printf(out_ptr, "((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\"))", ct, pb.data);
                *out_type = fl_type_clone(pt->elem);
            }
        }
        free(ct); fl_type_free(pt); sb_free(&pb);
        return true;
    }

    if (e->kind == EXPR_IDENT) {
        VarSym *sym = lookup_var_mut(cg, e->as.ident);
        if (sym) {
            sym->used = true;
            if (sym->is_ref && sym->type->kind == TY_RAW_STRUCT) {
                sb_append(out_ptr, sym->c_name);
            } else if (fixed_arr_to_elem0 && sym->type->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "(%s.data)", sym->c_name);
                *out_type = fl_type_clone(sym->type->elem);
                return true;
            } else {
                sb_printf(out_ptr, "(&%s)", sym->c_name);
            }
            *out_type = fl_type_clone(sym->type);
            return true;
        }
        int gi = find_global_idx(cg, e->as.ident);
        if (gi >= 0) {
            const Type *gt = cg->prog->globals[gi].ann_type;
            if (fixed_arr_to_elem0 && gt->kind == TY_FIXED_ARR) {
                sb_append_char(out_ptr, '(');
                emit_global_cname(&cg->prog->globals[gi], out_ptr);
                sb_append(out_ptr, ".data)");
                *out_type = fl_type_clone(gt->elem);
                return true;
            }
            sb_append(out_ptr, "(&");
            emit_global_cname(&cg->prog->globals[gi], out_ptr);
            sb_append_char(out_ptr, ')');
            *out_type = fl_type_clone(gt);
            return true;
        }
        if (find_const_idx(cg, e->as.ident) >= 0) {
            fl_error(e->file, e->line, e->col, "Cannot take address of or modify constant '%s'", e->as.ident);
        } else if (is_outer_local(cg, e->as.ident)) {
            fl_error(e->file, e->line, e->col, "Lambda cannot capture outer local variable '%s'", e->as.ident);
        } else {
            fl_error(e->file, e->line, e->col, "Undefined variable '%s'", e->as.ident);
        }
        cg->had_error = true;
        return false;
    }

    if (e->kind == EXPR_FIELD) {
        size_t tidx = 0;
        bool is_tup_idx = is_tuple_index_field(e->as.field.field, &tidx);
        StrBuf tb = {0};
        Type *tt = NULL;
        bool via_tptr = false;
        /* Obtain pointer to struct or tuple target */
        const Type *peek_t = peek_lval_type(cg, e->as.field.target);
        if (peek_t && peek_t->kind == TY_TPTR &&
            (peek_t->elem->kind == TY_RAW_STRUCT || (is_tup_idx && peek_t->elem->kind == TY_TUPLE))) {
            if (!gen_expr(cg, e->as.field.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
            via_tptr = true;
        } else if (e->as.field.target->kind == EXPR_IDENT &&
                   lookup_var(cg, e->as.field.target->as.ident) &&
                   (lookup_var(cg, e->as.field.target->as.ident)->type->kind == TY_RAW_STRUCT ||
                    lookup_var(cg, e->as.field.target->as.ident)->type->kind == TY_TUPLE)) {
            if (!gen_lvalue_ptr(cg, e->as.field.target, &tb, &tt, allow_map_get, false)) {
                sb_free(&tb); return false;
            }
        } else if (e->as.field.target->kind == EXPR_IDENT &&
                   !lookup_var(cg, e->as.field.target->as.ident) &&
                   find_global_idx(cg, e->as.field.target->as.ident) >= 0 &&
                   (cg->prog->globals[find_global_idx(cg, e->as.field.target->as.ident)].ann_type->kind == TY_RAW_STRUCT ||
                    cg->prog->globals[find_global_idx(cg, e->as.field.target->as.ident)].ann_type->kind == TY_TUPLE)) {
            if (!gen_lvalue_ptr(cg, e->as.field.target, &tb, &tt, allow_map_get, false)) {
                sb_free(&tb); return false;
            }
        } else if (e->as.field.target->kind == EXPR_FIELD || e->as.field.target->kind == EXPR_INDEX ||
                   (e->as.field.target->kind == EXPR_UNARY && e->as.field.target->as.unary.op == TOK_STAR)) {
            if (!gen_lvalue_ptr(cg, e->as.field.target, &tb, &tt, true, false)) {
                sb_free(&tb); return false;
            }
            if (tt->kind == TY_STRUCT) {
                StrBuf tmp = {0};
                sb_printf(&tmp, "(*%s)", tb.data);
                sb_free(&tb); tb = tmp;
            } else if (tt->kind == TY_TPTR) {
                StrBuf tmp = {0};
                sb_printf(&tmp, "(*%s)", tb.data);
                sb_free(&tb); tb = tmp;
                via_tptr = true;
            }
        } else {
            if (!gen_expr(cg, e->as.field.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
            if (tt->kind == TY_TPTR &&
                (tt->elem->kind == TY_RAW_STRUCT || (is_tup_idx && tt->elem->kind == TY_TUPLE))) {
                via_tptr = true;
            } else if (tt->kind != TY_STRUCT) {
                fl_error(e->file, e->line, e->col, "Expression is not addressable");
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
        }

        if (via_tptr && tt->kind == TY_TPTR) {
            char *ptc = c_type_str(tt);
            StrBuf checked = {0};
            if (cg->freestanding) sb_printf(&checked, "(%s)", tb.data);
            else {
                cg->need_chk_ptr = true; cg->need_throw = true;
                sb_printf(&checked, "((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\"))", ptc, tb.data);
            }
            free(ptc); sb_free(&tb); tb = checked;
            Type *inner = fl_type_clone(tt->elem);
            fl_type_free(tt); tt = inner;
        }

        if (is_tup_idx) {
            if (tt->kind != TY_TUPLE) {
                char *ts = fl_type_to_str(tt);
                fl_error(e->file, e->line, e->col, "Cannot access tuple index .%lu on type %s", (unsigned long)tidx, ts);
                free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            if (tidx >= tt->param_count) {
                fl_error(e->file, e->line, e->col, "Tuple index .%lu out of bounds (tuple has %lu elements)",
                         (unsigned long)tidx, (unsigned long)tt->param_count);
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            const Type *et = tt->params[tidx];
            if (fixed_arr_to_elem0 && et->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "((%s)->_fl_t_%lu.data)", tb.data, (unsigned long)tidx);
                *out_type = fl_type_clone(et->elem);
            } else {
                sb_printf(out_ptr, "(&((%s)->_fl_t_%lu))", tb.data, (unsigned long)tidx);
                *out_type = fl_type_clone(et);
            }
            fl_type_free(tt); sb_free(&tb);
            return true;
        }

        if (tt->kind != TY_STRUCT && tt->kind != TY_RAW_STRUCT) {
            char *ts = fl_type_to_str(tt);
            fl_error(e->file, e->line, e->col, "Cannot access field '%s' on type %s", e->as.field.field, ts);
            free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        const StructDecl *st = lookup_struct(cg, tt->name);
        const FieldDecl *fd = lookup_field(st, e->as.field.field);
        if (!fd) {
            fl_error(e->file, e->line, e->col, "%s '%s' has no field '%s'",
                     st->is_union ? "Raw union" : (st->is_raw ? "Raw struct" : "Struct"),
                     st->name, e->as.field.field);
            fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        if (fixed_arr_to_elem0 && fd->type->kind == TY_FIXED_ARR) {
            sb_printf(out_ptr, "((%s)->_fl_f_%s.data)", tb.data, fd->name);
            *out_type = fl_type_clone(fd->type->elem);
        } else {
            sb_printf(out_ptr, "(&((%s)->_fl_f_%s))", tb.data, fd->name);
            *out_type = fl_type_clone(fd->type);
        }
        fl_type_free(tt); sb_free(&tb);
        return true;
    }

    if (e->kind == EXPR_INDEX) {
        StrBuf tb = {0}, ib = {0};
        Type *tt = NULL, *it = NULL;
        /* Fixed array needs pointer to Fl_FA_* */
        bool target_is_lval = (e->as.index.target->kind == EXPR_IDENT ||
                               e->as.index.target->kind == EXPR_FIELD ||
                               e->as.index.target->kind == EXPR_INDEX ||
                               (e->as.index.target->kind == EXPR_UNARY && e->as.index.target->as.unary.op == TOK_STAR));
        if (target_is_lval && gen_lvalue_ptr_try_fixed(cg, e->as.index.target, &tb, &tt)) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "Array index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            int fidx = register_fixed_arr(cg, tt);
            cg->farrs[fidx].need_at = true;
            if (!cg->freestanding) cg->need_throw = true;
            char *fk = cg->farrs[fidx].key;
            StrBuf argp = {0};
            if (cg->func_has_try || cg->td_depth > 0) sb_printf(&argp, "(Fl_%s *)(uintptr_t)(%s)", fk, tb.data);
            else sb_append(&argp, tb.data);
            if (fixed_arr_to_elem0 && tt->elem->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "(fl_fa_at_%s(%s, (int64_t)(%s))->data)", fk, argp.data, ib.data);
                *out_type = fl_type_clone(tt->elem->elem);
            } else {
                sb_printf(out_ptr, "fl_fa_at_%s(%s, (int64_t)(%s))", fk, argp.data, ib.data);
                *out_type = fl_type_clone(tt->elem);
            }
            sb_free(&argp);
            fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
            return true;
        }
        if (cg->had_error) return false;

        if (!gen_expr(cg, e->as.index.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
        if (tt->kind == TY_TPTR) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "Pointer index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            char *ct = c_type_str(tt);
            if (cg->freestanding) {
                if (fixed_arr_to_elem0 && tt->elem->kind == TY_FIXED_ARR) {
                    sb_printf(out_ptr, "(((%s) + (int64_t)(%s))->data)", tb.data, ib.data);
                    *out_type = fl_type_clone(tt->elem->elem);
                } else {
                    sb_printf(out_ptr, "((%s) + (int64_t)(%s))", tb.data, ib.data);
                    *out_type = fl_type_clone(tt->elem);
                }
            } else {
                cg->need_chk_ptr = true; cg->need_throw = true;
                if (fixed_arr_to_elem0 && tt->elem->kind == TY_FIXED_ARR) {
                    sb_printf(out_ptr, "((((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer indexing\")) + (int64_t)(%s))->data)", ct, tb.data, ib.data);
                    *out_type = fl_type_clone(tt->elem->elem);
                } else {
                    sb_printf(out_ptr, "(((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer indexing\")) + (int64_t)(%s))", ct, tb.data, ib.data);
                    *out_type = fl_type_clone(tt->elem);
                }
            }
            free(ct); fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
            return true;
        }
        if (fs_disallow(cg, e->file, e->line, e->col, "Dynamic indexing is")) {
            fl_type_free(tt); sb_free(&tb); return false;
        }
        if (tt->kind == TY_LIST) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "List index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            mark_list_op(cg, tt, LIST_OP_AT);
            char *ek = type_key(tt->elem);
            if (fixed_arr_to_elem0 && tt->elem->kind == TY_FIXED_ARR) {
                sb_printf(out_ptr, "(fl_lat_%s(%s, (int64_t)(%s))->data)", ek, tb.data, ib.data);
                *out_type = fl_type_clone(tt->elem->elem);
            } else {
                sb_printf(out_ptr, "fl_lat_%s(%s, (int64_t)(%s))", ek, tb.data, ib.data);
                *out_type = fl_type_clone(tt->elem);
            }
            free(ek);
        } else if (tt->kind == TY_MAP && allow_map_get) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, tt->key)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_assignable_expr(tt->key, it, e->as.index.index)) {
                error_type_mismatch(cg, e->as.index.index->file, e->as.index.index->line,
                                    e->as.index.index->col, "Map key type mismatch", tt->key, it);
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); return false;
            }
            mark_map_op(cg, tt, MAP_OP_GET);
            char *mk = type_key(tt);
            sb_printf(out_ptr, "fl_mget_%s(%s, ", mk, tb.data);
            emit_coerced_value(tt->key, it, &ib, out_ptr);
            sb_append(out_ptr, ")");
            free(mk);
            *out_type = fl_type_clone(tt->elem);
        } else {
            fl_error(e->file, e->line, e->col, "Expression is not addressable");
            fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
        return true;
    }

    fl_error(e->file, e->line, e->col, "Expression is not addressable (expected variable, field, or element)");
    cg->had_error = true;
    return false;
}

/* Pure static type inspection for lvalues (no code emission, no errors) */
static const Type *peek_lval_type(CodeGen *cg, const Expr *e) {
    if (!e) return NULL;
    if (e->kind == EXPR_UNARY && e->as.unary.op == TOK_STAR) {
        const Type *pt = peek_lval_type(cg, e->as.unary.operand);
        return (pt && pt->kind == TY_TPTR) ? pt->elem : NULL;
    }
    if (e->kind == EXPR_IDENT) {
        const VarSym *sym = lookup_var(cg, e->as.ident);
        if (sym) return sym->type;
        int gi = find_global_idx(cg, e->as.ident);
        if (gi >= 0) return cg->prog->globals[gi].ann_type;
        return NULL;
    }
    if (e->kind == EXPR_FIELD) {
        const Type *tt = peek_lval_type(cg, e->as.field.target);
        if (!tt) return NULL;
        if (tt->kind == TY_TPTR) tt = tt->elem;
        size_t tidx = 0;
        if (is_tuple_index_field(e->as.field.field, &tidx)) {
            if (tt->kind == TY_TUPLE && tidx < tt->param_count) return tt->params[tidx];
            return NULL;
        }
        if (tt->kind != TY_STRUCT && tt->kind != TY_RAW_STRUCT) return NULL;
        const StructDecl *st = lookup_struct(cg, tt->name);
        if (!st) return NULL;
        const FieldDecl *fd = lookup_field(st, e->as.field.field);
        return fd ? fd->type : NULL;
    }
    if (e->kind == EXPR_INDEX) {
        const Type *tt = peek_lval_type(cg, e->as.index.target);
        if (!tt) return NULL;
        if (tt->kind == TY_FIXED_ARR || tt->kind == TY_LIST || tt->kind == TY_MAP || tt->kind == TY_TPTR) {
            return tt->elem;
        }
        return NULL;
    }
    return NULL;
}

/* Peek helper: if expr is an lvalue of TY_FIXED_ARR, emit pointer to Fl_FA_* */
static bool gen_lvalue_ptr_try_fixed(CodeGen *cg, const Expr *e, StrBuf *out_ptr, Type **out_type) {
    const Type *t = peek_lval_type(cg, e);
    if (t && t->kind == TY_FIXED_ARR) {
        return gen_lvalue_ptr(cg, e, out_ptr, out_type, true, false);
    }
    return false;
}

/* ---- Format String Helper ---- */

static bool emit_formatted_call(CodeGen *cg, const char *fn_name, const Expr *str_expr,
                                bool trailing_newline, StrBuf *out) {
    StrBuf fmt = {0}, args = {0};
    size_t arg_count = 0;

    sb_append(&fmt, "\"");
    for (size_t i = 0; i < str_expr->as.str.part_count; i++) {
        const StrPart *part = &str_expr->as.str.parts[i];
        if (!part->is_expr) {
            sb_append_cstr_body(&fmt, part->text, part->len, true);
        } else {
            StrBuf eb = {0}; Type *et = NULL;
            if (!gen_expr(cg, part->expr, &eb, &et, false, NULL)) {
                sb_free(&eb); sb_free(&fmt); sb_free(&args); return false;
            }
            sb_append(&args, ", "); arg_count++;
            if (is_int_type(et) || et->kind == TY_FLOAT) {
                sb_append(&fmt, printf_spec_for(et->kind));
                sb_append_n(&args, eb.data, eb.len);
            } else if (et->kind == TY_BOOL) {
                sb_append(&fmt, "%s");
                sb_printf(&args, "((%s) ? \"true\" : \"false\")", eb.data);
            } else if (et->kind == TY_STR) {
                sb_append(&fmt, "%s");
                if (cg->freestanding) sb_append_n(&args, eb.data, eb.len);
                else sb_printf(&args, "(%s).data", eb.data);
            } else if (et->kind == TY_PTR || et->kind == TY_TPTR) {
                sb_append(&fmt, "%p");
                sb_printf(&args, "(void *)(%s)", eb.data);
            } else if (et->kind == TY_ENUM) {
                int eidx = find_enum_idx(cg, et->name);
                if (eidx >= 0) cg->enum_need_name[eidx] = true;
                sb_append(&fmt, "%s");
                sb_printf(&args, "fl_ename_%s(%s)", et->name, eb.data);
            } else {
                char *ts = fl_type_to_str(et);
                fl_error(part->expr->file, part->expr->line, part->expr->col,
                         "Cannot interpolate value of type %s into string", ts);
                free(ts); cg->had_error = true;
                fl_type_free(et); sb_free(&eb); sb_free(&fmt); sb_free(&args); return false;
            }
            fl_type_free(et); sb_free(&eb);
        }
    }
    if (trailing_newline) sb_append(&fmt, "\\n");
    sb_append(&fmt, "\"");

    sb_printf(out, "%s(%s", fn_name, fmt.data);
    if (arg_count > 0) sb_append_n(out, args.data, args.len);
    sb_append(out, ")");
    sb_free(&fmt); sb_free(&args);
    return true;
}

/* ---- Built-in Calls ---- */

static bool check_arg_count(CodeGen *cg, const Expr *e, size_t expected) {
    if (e->as.call.arg_count != expected) {
        fl_error(e->file, e->line, e->col,
                 "Built-in '%s' expects %lu argument(s), got %lu",
                 e->as.call.name, (unsigned long)expected, (unsigned long)e->as.call.arg_count);
        cg->had_error = true; return false;
    }
    return true;
}

static bool gen_typed_arg(CodeGen *cg, const Expr *call, size_t idx, const Type *expected,
                          StrBuf *out, Type **out_actual, const char *ctx_name) {
    Type *at = NULL;
    const Expr *arg_expr = call->as.call.args[idx];
    StrBuf raw = {0};
    if (!gen_expr(cg, arg_expr, &raw, &at, false, expected)) { sb_free(&raw); return false; }
    if (!is_assignable_expr(expected, at, arg_expr)) {
        char *es = fl_type_to_str(expected), *as = fl_type_to_str(at);
        fl_error(arg_expr->file, arg_expr->line, arg_expr->col,
                 "Argument %lu of '%s' expects %s, got %s",
                 (unsigned long)(idx + 1), ctx_name, es, as);
        free(es); free(as); fl_type_free(at); sb_free(&raw);
        cg->had_error = true; return false;
    }
    emit_coerced_value(expected, at, &raw, out);
    sb_free(&raw);
    if (out_actual) *out_actual = at;
    else fl_type_free(at);
    return true;
}

static bool gen_builtin_call(CodeGen *cg, const Expr *e, StrBuf *out, Type **out_type, bool allow_void) {
    const char *name = e->as.call.name;

    if (cg->freestanding) {
        bool allowed =
            strcmp(name, "addr_of") == 0 || strcmp(name, "len") == 0 ||
            strcmp(name, "ptr_add") == 0 ||
            strcmp(name, "peek8") == 0 || strcmp(name, "poke8") == 0 ||
            strcmp(name, "peek16") == 0 || strcmp(name, "poke16") == 0 ||
            strcmp(name, "peek32") == 0 || strcmp(name, "poke32") == 0 ||
            strcmp(name, "peek64") == 0 || strcmp(name, "poke64") == 0 ||
            strcmp(name, "peek_f32") == 0 || strcmp(name, "poke_f32") == 0 ||
            strcmp(name, "peek_f64") == 0 || strcmp(name, "poke_f64") == 0 ||
            strcmp(name, "rotl64") == 0 || strcmp(name, "rotr64") == 0 ||
            strcmp(name, "volatile_load") == 0 || strcmp(name, "volatile_store") == 0 ||
            strcmp(name, "compiler_barrier") == 0 ||
            strcmp(name, "clz64") == 0 || strcmp(name, "ctz64") == 0 ||
            strcmp(name, "popcnt64") == 0 ||
            strcmp(name, "bswap16") == 0 || strcmp(name, "bswap32") == 0 || strcmp(name, "bswap64") == 0 ||
            strcmp(name, "u16_len") == 0 ||
            strcmp(name, "abs") == 0 || strcmp(name, "min") == 0 || strcmp(name, "max") == 0;
        if (!allowed) {
            fl_error(e->file, e->line, e->col, "Built-in '%s' is not available in freestanding mode", name);
            cg->had_error = true; return false;
        }
    }

    Type *t_int = fl_type_prim(TY_INT);
    Type *t_u8  = fl_type_prim(TY_U8);
    Type *t_u16 = fl_type_prim(TY_U16);
    Type *t_u32 = fl_type_prim(TY_U32);
    Type *t_u64 = fl_type_prim(TY_U64);
    Type *t_flt = fl_type_prim(TY_FLOAT);
    Type *t_str = fl_type_prim(TY_STR);
    Type *t_ptr = fl_type_prim(TY_PTR);
    bool ok = false;

    if (strcmp(name, "addr_of") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf pb = {0}; Type *lt = NULL;
        if (!gen_lvalue_ptr(cg, e->as.call.args[0], &pb, &lt, false, true)) { sb_free(&pb); goto done; }
        Type *ret_t = fl_type_tptr(fl_type_clone(lt));
        char *ct = c_type_str(ret_t);
        sb_printf(out, "((%s)(uintptr_t)(%s))", ct, pb.data);
        free(ct); fl_type_free(lt); sb_free(&pb);
        *out_type = ret_t;
        ok = true; goto done;
    }

    if (strcmp(name, "volatile_load") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf pb = {0}; Type *pt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &pb, &pt, false, NULL)) { sb_free(&pb); goto done; }
        if (pt->kind != TY_TPTR || !is_fixed_size_type(pt->elem)) {
            char *ps = fl_type_to_str(pt);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'volatile_load' expects a typed pointer *T to a fixed-size type, got %s", ps);
            free(ps); fl_type_free(pt); sb_free(&pb); cg->had_error = true; goto done;
        }
        char *et = c_type_str(pt->elem);
        if (cg->freestanding) {
            sb_printf(out, "(*(volatile %s *)(%s))", et, pb.data);
        } else {
            cg->need_chk_ptr = true; cg->need_throw = true;
            sb_printf(out, "(*(volatile %s *)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer in volatile_load\"))", et, pb.data);
        }
        free(et); sb_free(&pb);
        *out_type = fl_type_clone(pt->elem);
        fl_type_free(pt);
        ok = true; goto done;
    }

    if (strcmp(name, "volatile_store") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'volatile_store' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf pb = {0}, vb = {0}; Type *pt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &pb, &pt, false, NULL)) { sb_free(&pb); goto done; }
        if (pt->kind != TY_TPTR || !is_fixed_size_type(pt->elem)) {
            char *ps = fl_type_to_str(pt);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'volatile_store' expects a typed pointer *T to a fixed-size type, got %s", ps);
            free(ps); fl_type_free(pt); sb_free(&pb); cg->had_error = true; goto done;
        }
        if (!gen_typed_arg(cg, e, 1, pt->elem, &vb, NULL, name)) {
            fl_type_free(pt); sb_free(&pb); sb_free(&vb); goto done;
        }
        char *et = c_type_str(pt->elem);
        if (cg->freestanding) {
            sb_printf(out, "(*(volatile %s *)(%s) = (%s))", et, pb.data, vb.data);
        } else {
            cg->need_chk_ptr = true; cg->need_throw = true;
            sb_printf(out, "(*(volatile %s *)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer in volatile_store\") = (%s))", et, pb.data, vb.data);
        }
        free(et); fl_type_free(pt); sb_free(&pb); sb_free(&vb);
        *out_type = fl_type_prim(TY_NONE);
        ok = true; goto done;
    }

    if (strcmp(name, "compiler_barrier") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'compiler_barrier' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 0)) goto done;
        sb_append(out, "__asm__ volatile(\"\" ::: \"memory\")");
        *out_type = fl_type_prim(TY_NONE);
        ok = true; goto done;
    }

    if (strcmp(name, "rotl64") == 0 || strcmp(name, "rotr64") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_u64, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_u32, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        if (strcmp(name, "rotl64") == 0) cg->need_rotl64 = true; else cg->need_rotr64 = true;
        sb_printf(out, "fl_%s(%s, %s)", name, a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_U64); ok = true; goto done;
    }
    if (strcmp(name, "peek_f32") == 0 || strcmp(name, "peek_f64") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name)) { sb_free(&a0); goto done; }
        if (!cg->freestanding) cg->need_throw = true;
        if (name[6] == '3') cg->need_peek_f32 = true; else cg->need_peek_f64 = true;
        sb_printf(out, "fl_%s(%s)", name, a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "poke_f32") == 0 || strcmp(name, "poke_f64") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in '%s' does not return a value", name); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_flt, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        if (!cg->freestanding) cg->need_throw = true;
        if (name[6] == '3') cg->need_poke_f32 = true; else cg->need_poke_f64 = true;
        sb_printf(out, "fl_%s(%s, %s)", name, a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "clz64") == 0 || strcmp(name, "ctz64") == 0 || strcmp(name, "popcnt64") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_u64, &a0, NULL, name)) { sb_free(&a0); goto done; }
        if (strcmp(name, "clz64") == 0) cg->need_clz64 = true;
        else if (strcmp(name, "ctz64") == 0) cg->need_ctz64 = true;
        else cg->need_popcnt64 = true;
        sb_printf(out, "fl_%s(%s)", name, a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_U32); ok = true; goto done;
    }

    if (strcmp(name, "bswap16") == 0 || strcmp(name, "bswap32") == 0 || strcmp(name, "bswap64") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        const Type *vt = (name[5] == '1') ? t_u16 : (name[5] == '3' ? t_u32 : t_u64);
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, vt, &a0, NULL, name)) { sb_free(&a0); goto done; }
        if (name[5] == '1') cg->need_bswap16 = true;
        else if (name[5] == '3') cg->need_bswap32 = true;
        else cg->need_bswap64 = true;
        sb_printf(out, "fl_%s(%s)", name, a0.data);
        sb_free(&a0); *out_type = fl_type_clone(vt); ok = true; goto done;
    }

    if (strcmp(name, "u16_len") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        Type *t_pu16 = fl_type_tptr(fl_type_prim(TY_U16));
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_pu16, &a0, NULL, name)) { fl_type_free(t_pu16); sb_free(&a0); goto done; }
        fl_type_free(t_pu16);
        cg->need_u16_len = true;
        if (!cg->freestanding) { cg->need_chk_ptr = true; cg->need_throw = true; }
        sb_printf(out, "fl_u16_len(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }

    if (strcmp(name, "mem_stats") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_mem_stats = true;
        sb_append(out, "fl_mem_stats()");
        *out_type = fl_type_named(TY_RAW_STRUCT, "MemStats"); ok = true; goto done;
    }
    if (strcmp(name, "mem_collect_cycles") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_mem_collect = true;
        sb_append(out, "fl_mem_collect_cycles()");
        *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "mem_set_auto_collect") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'mem_set_auto_collect' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        Type *t_bool = fl_type_prim(TY_BOOL);
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_bool, &a0, NULL, name)) { fl_type_free(t_bool); sb_free(&a0); goto done; }
        fl_type_free(t_bool);
        cg->need_mem_auto_gc = true;
        sb_printf(out, "fl_mem_set_auto_collect(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "clear") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'clear' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf ab = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind == TY_LIST) {
            mark_list_op(cg, at, LIST_OP_CLEAR);
            char *ek = type_key(at->elem);
            sb_printf(out, "fl_lclear_%s(%s)", ek, ab.data);
            free(ek);
        } else if (at->kind == TY_MAP) {
            mark_map_op(cg, at, MAP_OP_CLEAR);
            char *mk = type_key(at);
            sb_printf(out, "fl_mclear_%s(%s)", mk, ab.data);
            free(mk);
        } else {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'clear' expects a list or map, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        cg->need_clear = true;
        fl_type_free(at); sb_free(&ab); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "mem_alloc") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_int, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_mem_alloc = true; cg->need_throw = true;
        sb_printf(out, "fl_mem_alloc(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_PTR); ok = true; goto done;
    }
    if (strcmp(name, "mem_free") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'mem_free' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_mem_free = true;
        sb_printf(out, "fl_mem_free(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "mem_copy") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'mem_copy' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_ptr, &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_mem_copy = true; cg->need_throw = true;
        sb_printf(out, "fl_mem_copy(%s, %s, %s)", a0.data, a1.data, a2.data);
        sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "mem_write_file") == 0) {
        if (fs_disallow(cg, e->file, e->line, e->col, "Built-in 'mem_write_file' is")) goto done;
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_ptr, &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_mem_write_file = true;
        sb_printf(out, "fl_mem_write_file(%s, %s, %s)", a0.data, a1.data, a2.data);
        sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "mem_read_file") == 0) {
        if (fs_disallow(cg, e->file, e->line, e->col, "Built-in 'mem_read_file' is")) goto done;
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_ptr, &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_mem_read_file = true;
        sb_printf(out, "fl_mem_read_file(%s, %s, %s)", a0.data, a1.data, a2.data);
        sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "mem_set") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'mem_set' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_u8,  &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_mem_set = true; cg->need_throw = true;
        sb_printf(out, "fl_mem_set(%s, %s, %s)", a0.data, a1.data, a2.data);
        sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "ptr_add") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_ptr_add = true;
        sb_printf(out, "fl_ptr_add(%s, %s)", a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_PTR); ok = true; goto done;
    }

    if (strcmp(name, "peek8") == 0 || strcmp(name, "peek16") == 0 ||
        strcmp(name, "peek32") == 0 || strcmp(name, "peek64") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name)) { sb_free(&a0); goto done; }
        if (!cg->freestanding) cg->need_throw = true;
        if (name[4] == '8')      { cg->need_peek8  = true; *out_type = fl_type_prim(TY_U8); }
        else if (name[4] == '1') { cg->need_peek16 = true; *out_type = fl_type_prim(TY_U16); }
        else if (name[4] == '3') { cg->need_peek32 = true; *out_type = fl_type_prim(TY_U32); }
        else                     { cg->need_peek64 = true; *out_type = fl_type_prim(TY_U64); }
        sb_printf(out, "fl_%s(%s)", name, a0.data);
        sb_free(&a0); ok = true; goto done;
    }
    if (strcmp(name, "poke8") == 0 || strcmp(name, "poke16") == 0 ||
        strcmp(name, "poke32") == 0 || strcmp(name, "poke64") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in '%s' does not return a value", name); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 2)) goto done;
        const Type *vt = name[4] == '8' ? t_u8 : name[4] == '1' ? t_u16 : name[4] == '3' ? t_u32 : t_u64;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, vt,    &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        if (!cg->freestanding) cg->need_throw = true;
        if (name[4] == '8')      cg->need_poke8  = true;
        else if (name[4] == '1') cg->need_poke16 = true;
        else if (name[4] == '3') cg->need_poke32 = true;
        else                     cg->need_poke64 = true;
        sb_printf(out, "fl_%s(%s, %s)", name, a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "push") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'push' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf ab = {0}, vb = {0}; Type *at = NULL, *vt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'push' expects a list as first argument, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        if (!gen_expr(cg, e->as.call.args[1], &vb, &vt, false, at->elem)) { fl_type_free(at); sb_free(&ab); sb_free(&vb); goto done; }
        if (!is_assignable_expr(at->elem, vt, e->as.call.args[1])) {
            char *vs = fl_type_to_str(vt), *as = fl_type_to_str(at);
            fl_error(e->as.call.args[1]->file, e->as.call.args[1]->line, e->as.call.args[1]->col,
                     "Cannot push %s into list of type %s", vs, as);
            free(vs); free(as); fl_type_free(at); fl_type_free(vt); sb_free(&ab); sb_free(&vb); cg->had_error = true; goto done;
        }
        mark_list_op(cg, at, LIST_OP_PUSH);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lpush_%s(%s, ", ek, ab.data);
        emit_coerced_value(at->elem, vt, &vb, out);
        sb_append_char(out, ')');
        free(ek); fl_type_free(at); fl_type_free(vt); sb_free(&ab); sb_free(&vb);
        *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "pop") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf ab = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'pop' expects a list, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        mark_list_op(cg, at, LIST_OP_POP);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lpop_%s(%s)", ek, ab.data);
        free(ek); *out_type = fl_type_clone(at->elem);
        fl_type_free(at); sb_free(&ab); ok = true; goto done;
    }

    if (strcmp(name, "sort") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'sort' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf ab = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST || (at->elem->kind != TY_INT && at->elem->kind != TY_FLOAT && at->elem->kind != TY_STR)) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'sort' expects int[], float[], or str[], got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        mark_list_op(cg, at, LIST_OP_SORT);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lsort_%s(%s)", ek, ab.data);
        free(ek); fl_type_free(at); sb_free(&ab);
        *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "reverse") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'reverse' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf ab = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'reverse' expects a list, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        mark_list_op(cg, at, LIST_OP_REVERSE);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lrev_%s(%s)", ek, ab.data);
        free(ek); fl_type_free(at); sb_free(&ab);
        *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "slice") == 0) {
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf ab = {0}, sb1 = {0}, sb2 = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'slice' expects a list as first argument, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        if (!gen_typed_arg(cg, e, 1, t_int, &sb1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &sb2, NULL, name)) {
            fl_type_free(at); sb_free(&ab); sb_free(&sb1); sb_free(&sb2); goto done;
        }
        mark_list_op(cg, at, LIST_OP_SLICE);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lslice_%s(%s, %s, %s)", ek, ab.data, sb1.data, sb2.data);
        free(ek); sb_free(&ab); sb_free(&sb1); sb_free(&sb2);
        *out_type = at; ok = true; goto done;
    }

    if (strcmp(name, "sort_by") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'sort_by' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf ab = {0}, cb = {0}; Type *at = NULL, *ct = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind != TY_LIST) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'sort_by' expects a list as first argument, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        Type **ps = (Type **)fl_calloc(2, sizeof(Type *));
        ps[0] = fl_type_clone(at->elem);
        ps[1] = fl_type_clone(at->elem);
        Type *exp_cmp = fl_type_fn(ps, 2, fl_type_prim(TY_INT));
        if (!gen_expr(cg, e->as.call.args[1], &cb, &ct, false, exp_cmp)) {
            fl_type_free(exp_cmp); fl_type_free(at); sb_free(&ab); sb_free(&cb); goto done;
        }
        if (!is_assignable_expr(exp_cmp, ct, e->as.call.args[1])) {
            char *es = fl_type_to_str(exp_cmp), *cs = fl_type_to_str(ct);
            fl_error(e->as.call.args[1]->file, e->as.call.args[1]->line, e->as.call.args[1]->col,
                     "Built-in 'sort_by' comparator expects %s, got %s", es, cs);
            free(es); free(cs); fl_type_free(exp_cmp); fl_type_free(at); fl_type_free(ct);
            sb_free(&ab); sb_free(&cb); cg->had_error = true; goto done;
        }
        fl_type_free(exp_cmp);
        mark_list_op(cg, at, LIST_OP_SORT_BY);
        char *ek = type_key(at->elem);
        sb_printf(out, "fl_lsort_by_%s(%s, ", ek, ab.data);
        if (e->as.call.args[1]->kind == EXPR_NULL) {
            Type **ps2 = (Type **)fl_calloc(2, sizeof(Type *));
            ps2[0] = fl_type_clone(at->elem);
            ps2[1] = fl_type_clone(at->elem);
            Type *ft2 = fl_type_fn(ps2, 2, fl_type_prim(TY_INT));
            char *fct = c_type_str(ft2);
            sb_printf(out, "((%s)0)", fct);
            free(fct); fl_type_free(ft2);
        } else {
            sb_append_n(out, cb.data, cb.len);
        }
        sb_append_char(out, ')');
        free(ek); fl_type_free(at); fl_type_free(ct); sb_free(&ab); sb_free(&cb);
        *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strncmp(name, "json_", 5) == 0) {
        cg->need_json = true;
        cg->need_throw = true;
        Type *t_json = fl_type_prim(TY_JSON);
        Type *t_bool = fl_type_prim(TY_BOOL);
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (strcmp(name, "json_parse") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_parse(%s)", a0.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_stringify") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_stringify(%s)", a0.data); *out_type = fl_type_prim(TY_STR); ok = true;
        } else if (strcmp(name, "json_kind") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_kind(%s)", a0.data); *out_type = fl_type_prim(TY_STR); ok = true;
        } else if (strcmp(name, "json_get") == 0) {
            if (!check_arg_count(cg, e, 2) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name) ||
                !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_get(%s, %s)", a0.data, a1.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_at") == 0) {
            if (!check_arg_count(cg, e, 2) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name) ||
                !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_at(%s, %s)", a0.data, a1.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_has") == 0) {
            if (!check_arg_count(cg, e, 2) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name) ||
                !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_has(%s, %s)", a0.data, a1.data); *out_type = fl_type_prim(TY_BOOL); ok = true;
        } else if (strcmp(name, "json_len") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_len(%s)", a0.data); *out_type = fl_type_prim(TY_INT); ok = true;
        } else if (strcmp(name, "json_as_str") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_as_str(%s)", a0.data); *out_type = fl_type_prim(TY_STR); ok = true;
        } else if (strcmp(name, "json_as_int") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_as_int(%s)", a0.data); *out_type = fl_type_prim(TY_INT); ok = true;
        } else if (strcmp(name, "json_as_float") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_as_float(%s)", a0.data); *out_type = fl_type_prim(TY_FLOAT); ok = true;
        } else if (strcmp(name, "json_as_bool") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_as_bool(%s)", a0.data); *out_type = fl_type_prim(TY_BOOL); ok = true;
        } else if (strcmp(name, "json_null") == 0) {
            if (!check_arg_count(cg, e, 0)) goto json_done;
            sb_append(out, "fl_json_null()"); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_bool") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_bool, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_bool(%s)", a0.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_int") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_int, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_int(%s)", a0.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_float") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_float(%s)", a0.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_str") == 0) {
            if (!check_arg_count(cg, e, 1) || !gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_str(%s)", a0.data); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_array") == 0) {
            if (!check_arg_count(cg, e, 0)) goto json_done;
            sb_append(out, "fl_json_array()"); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_object") == 0) {
            if (!check_arg_count(cg, e, 0)) goto json_done;
            sb_append(out, "fl_json_object()"); *out_type = fl_type_prim(TY_JSON); ok = true;
        } else if (strcmp(name, "json_push") == 0) {
            if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'json_push' does not return a value"); cg->had_error = true; goto json_done; }
            if (!check_arg_count(cg, e, 2) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name) ||
                !gen_typed_arg(cg, e, 1, t_json, &a1, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_push(%s, %s)", a0.data, a1.data); *out_type = fl_type_prim(TY_NONE); ok = true;
        } else if (strcmp(name, "json_set") == 0) {
            if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'json_set' does not return a value"); cg->had_error = true; goto json_done; }
            if (!check_arg_count(cg, e, 3) || !gen_typed_arg(cg, e, 0, t_json, &a0, NULL, name) ||
                !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name) ||
                !gen_typed_arg(cg, e, 2, t_json, &a2, NULL, name)) goto json_done;
            sb_printf(out, "fl_json_set(%s, %s, %s)", a0.data, a1.data, a2.data); *out_type = fl_type_prim(TY_NONE); ok = true;
        }
    json_done:
        sb_free(&a0); sb_free(&a1); sb_free(&a2);
        fl_type_free(t_json); fl_type_free(t_bool);
        goto done;
    }

    if (strcmp(name, "thread_spawn") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        Type *fn_void = fl_type_fn(NULL, 0, fl_type_prim(TY_NONE));
        int fti = register_fntype(cg, fn_void);
        cg->fntypes[fti].need_chk = true;
        cg->need_threads = true; cg->need_throw = true;
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, fn_void, &a0, NULL, name)) { fl_type_free(fn_void); sb_free(&a0); goto done; }
        fl_type_free(fn_void);
        sb_printf(out, "fl_thread_spawn(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_THREAD); ok = true; goto done;
    }
    if (strcmp(name, "thread_join") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'thread_join' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        cg->need_threads = true; cg->need_throw = true;
        Type *t_thr = fl_type_prim(TY_THREAD);
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_thr, &a0, NULL, name)) { fl_type_free(t_thr); sb_free(&a0); goto done; }
        fl_type_free(t_thr);
        sb_printf(out, "fl_thread_join(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "mutex_new") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_threads = true; cg->need_throw = true;
        sb_append(out, "fl_mutex_new()");
        *out_type = fl_type_prim(TY_MUTEX); ok = true; goto done;
    }
    if (strcmp(name, "mutex_lock") == 0 || strcmp(name, "mutex_unlock") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in '%s' does not return a value", name); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        cg->need_threads = true; cg->need_throw = true;
        Type *t_mtx = fl_type_prim(TY_MUTEX);
        StrBuf a0 = {0};
        if (!gen_typed_arg(cg, e, 0, t_mtx, &a0, NULL, name)) { fl_type_free(t_mtx); sb_free(&a0); goto done; }
        fl_type_free(t_mtx);
        sb_printf(out, "fl_%s(%s)", name, a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }

    if (strcmp(name, "len") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf ab = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &ab, &at, false, NULL)) { sb_free(&ab); goto done; }
        if (at->kind == TY_FIXED_ARR) {
            sb_printf(out, "((void)(%s), INT64_C(%lu))", ab.data, (unsigned long)at->arr_len);
        } else if (cg->freestanding) {
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "'len' in freestanding mode only supports fixed arrays [T; N]");
            fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        } else if (at->kind == TY_STR) {
            sb_printf(out, "((int64_t)strlen((%s).data))", ab.data);
        } else if (at->kind == TY_LIST || at->kind == TY_MAP) {
            sb_printf(out, "((int64_t)(%s)->len)", ab.data);
        } else {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'len' expects a list, fixed array, map, or str, got %s", as);
            free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; goto done;
        }
        fl_type_free(at); sb_free(&ab); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }

    if (strcmp(name, "has") == 0 || strcmp(name, "del") == 0) {
        bool is_has = (name[0] == 'h');
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf mb = {0}, kb = {0}; Type *mt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &mb, &mt, false, NULL)) { sb_free(&mb); goto done; }
        if (mt->kind != TY_MAP) {
            char *ms = fl_type_to_str(mt);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in '%s' expects a map as first argument, got %s", name, ms);
            free(ms); fl_type_free(mt); sb_free(&mb); cg->had_error = true; goto done;
        }
        if (!gen_typed_arg(cg, e, 1, mt->key, &kb, NULL, name)) { fl_type_free(mt); sb_free(&mb); sb_free(&kb); goto done; }
        mark_map_op(cg, mt, is_has ? MAP_OP_HAS : MAP_OP_DEL);
        char *mk = type_key(mt);
        sb_printf(out, "fl_m%s_%s(%s, %s)", is_has ? "has" : "del", mk, mb.data, kb.data);
        free(mk); fl_type_free(mt); sb_free(&mb); sb_free(&kb); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "keys") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf mb = {0}; Type *mt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &mb, &mt, false, NULL)) { sb_free(&mb); goto done; }
        if (mt->kind != TY_MAP) {
            char *ms = fl_type_to_str(mt);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'keys' expects a map, got %s", ms);
            free(ms); fl_type_free(mt); sb_free(&mb); cg->had_error = true; goto done;
        }
        mark_map_op(cg, mt, MAP_OP_KEYS);
        char *mk = type_key(mt);
        sb_printf(out, "fl_mkeys_%s(%s)", mk, mb.data);
        free(mk); *out_type = fl_type_list(fl_type_clone(mt->key));
        fl_type_free(mt); sb_free(&mb); ok = true; goto done;
    }

    if (strcmp(name, "read_file") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_read_file = true; cg->need_throw = true;
        sb_printf(out, "fl_read_file(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "write_file") == 0 || strcmp(name, "append_file") == 0) {
        bool is_append = (name[0] == 'a');
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        if (is_append) cg->need_append_file = true; else cg->need_write_file = true;
        sb_printf(out, "fl_%s(%s, %s)", name, a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "file_exists") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_file_exists = true;
        sb_printf(out, "fl_file_exists(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "read_bytes") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        Type *u8_list = fl_type_list(fl_type_prim(TY_U8));
        mark_list_op(cg, u8_list, LIST_OP_NEW | LIST_OP_PUSH);
        cg->need_read_bytes = true; cg->need_throw = true;
        sb_printf(out, "fl_read_bytes(%s)", a0.data); sb_free(&a0); *out_type = u8_list; ok = true; goto done;
    }
    if (strcmp(name, "write_bytes") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        Type *u8_list = fl_type_list(fl_type_prim(TY_U8));
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, u8_list, &a1, NULL, name)) { fl_type_free(u8_list); sb_free(&a0); sb_free(&a1); goto done; }
        fl_type_free(u8_list); cg->need_write_bytes = true;
        sb_printf(out, "fl_write_bytes(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "list_dir") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        Type *str_list = fl_type_list(fl_type_prim(TY_STR));
        mark_list_op(cg, str_list, LIST_OP_NEW | LIST_OP_PUSH);
        cg->need_list_dir = true; cg->need_throw = true;
        sb_printf(out, "fl_list_dir(%s)", a0.data); sb_free(&a0); *out_type = str_list; ok = true; goto done;
    }
    if (strcmp(name, "mkdir") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_mkdir = true;
        sb_printf(out, "fl_mkdir(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "remove_file") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_remove_file = true;
        sb_printf(out, "fl_remove_file(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "cwd") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_cwd = true; cg->need_throw = true;
        sb_append(out, "fl_cwd()"); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "ord") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_ord = true; cg->need_throw = true;
        sb_printf(out, "fl_ord(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "chr") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_int, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_chr = true; cg->need_throw = true;
        sb_printf(out, "fl_chr(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "rand") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_int, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_rand = true; cg->need_throw = true;
        sb_printf(out, "fl_rand(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "sleep") == 0) {
        if (!allow_void) { fl_error(e->file, e->line, e->col, "Built-in 'sleep' does not return a value"); cg->had_error = true; goto done; }
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_int, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_sleep = true;
        sb_printf(out, "fl_sleep(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_NONE); ok = true; goto done;
    }
    if (strcmp(name, "exec") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_exec = true;
        sb_printf(out, "fl_exec(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }

    if (strcmp(name, "to_str") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &a0, &at, false, NULL)) { sb_free(&a0); goto done; }
        if (is_int_type(at) || at->kind == TY_FLOAT) {
            cg->need_fmt = true;
            sb_printf(out, "fl_fmt(\"%s\", %s)", printf_spec_for(at->kind), a0.data);
        } else if (at->kind == TY_BOOL) sb_printf(out, "((%s) ? FL_STR(\"true\") : FL_STR(\"false\"))", a0.data);
        else if (at->kind == TY_STR) sb_printf(out, "(%s)", a0.data);
        else if (at->kind == TY_PTR || at->kind == TY_TPTR) { cg->need_fmt = true; sb_printf(out, "fl_fmt(\"%%p\", (void *)(%s))", a0.data); }
        else if (at->kind == TY_ENUM) {
            int eidx = find_enum_idx(cg, at->name);
            if (eidx >= 0) cg->enum_need_name[eidx] = true;
            sb_printf(out, "fl_str_wrap(fl_ename_%s(%s))", at->name, a0.data);
        } else {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'to_str' does not support type %s", as);
            free(as); fl_type_free(at); sb_free(&a0); cg->had_error = true; goto done;
        }
        fl_type_free(at); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "to_hex") == 0 || strcmp(name, "to_bin") == 0) {
        bool is_hex = (name[3] == 'h');
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &a0, &at, false, NULL)) { sb_free(&a0); goto done; }
        if (!is_int_type(at)) {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in '%s' expects an integer, got %s", name, as);
            free(as); fl_type_free(at); sb_free(&a0); cg->had_error = true; goto done;
        }
        uint64_t mask = int_kind_mask(at->kind);
        if (is_hex) { cg->need_to_hex = true; cg->need_fmt = true; }
        else cg->need_to_bin = true;
        sb_printf(out, "fl_%s(((uint64_t)(%s)) & UINT64_C(%" PRIu64 "))", name, a0.data, mask);
        fl_type_free(at); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "to_int") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_parse_int = true; cg->need_to_int = true; cg->need_throw = true;
        sb_printf(out, "fl_to_int(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "to_float") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_parse_float = true; cg->need_to_float = true; cg->need_throw = true;
        sb_printf(out, "fl_to_float(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }

    if (strcmp(name, "split") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        Type *str_list = fl_type_list(fl_type_prim(TY_STR));
        mark_list_op(cg, str_list, LIST_OP_NEW | LIST_OP_PUSH);
        cg->need_split = true;
        sb_printf(out, "fl_split(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = str_list; ok = true; goto done;
    }
    if (strcmp(name, "join") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        Type *str_list = fl_type_list(fl_type_prim(TY_STR));
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, str_list, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) { fl_type_free(str_list); sb_free(&a0); sb_free(&a1); goto done; }
        fl_type_free(str_list); cg->need_join = true;
        sb_printf(out, "fl_join(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "trim") == 0 || strcmp(name, "upper") == 0 || strcmp(name, "lower") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        if (name[0] == 't') cg->need_trim = true;
        else if (name[0] == 'u') cg->need_upper = true;
        else cg->need_lower = true;
        sb_printf(out, "fl_%s(%s)", name, a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "contains") == 0 || strcmp(name, "starts_with") == 0 || strcmp(name, "ends_with") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        if (name[0] == 'c') cg->need_contains = true;
        else if (name[0] == 's') cg->need_starts_with = true;
        else cg->need_ends_with = true;
        sb_printf(out, "fl_%s(%s, %s)", name, a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "replace") == 0) {
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_str, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_replace = true;
        sb_printf(out, "fl_replace(%s, %s, %s)", a0.data, a1.data, a2.data); sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "index_of") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_str, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_index_of = true;
        sb_printf(out, "fl_index_of(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "substr") == 0) {
        if (!check_arg_count(cg, e, 3)) goto done;
        StrBuf a0 = {0}, a1 = {0}, a2 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name) ||
            !gen_typed_arg(cg, e, 2, t_int, &a2, NULL, name)) { sb_free(&a0); sb_free(&a1); sb_free(&a2); goto done; }
        cg->need_substr = true;
        sb_printf(out, "fl_substr(%s, %s, %s)", a0.data, a1.data, a2.data); sb_free(&a0); sb_free(&a1); sb_free(&a2); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }

    if (strcmp(name, "abs") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; Type *at = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &a0, &at, false, NULL)) { sb_free(&a0); goto done; }
        if (is_int_type(at)) {
            if (is_unsigned_kind(at->kind)) { sb_printf(out, "(%s)", a0.data); *out_type = fl_type_clone(at); }
            else {
                cg->need_abs_int = true;
                if (!cg->freestanding) cg->need_throw = true;
                sb_printf(out, "fl_abs_int((int64_t)(%s))", a0.data); *out_type = fl_type_prim(TY_INT);
            }
        } else if (at->kind == TY_FLOAT) {
            if (fs_disallow(cg, e->file, e->line, e->col, "Floating-point abs() is")) { fl_type_free(at); sb_free(&a0); goto done; }
            cg->need_math = true; sb_printf(out, "fabs(%s)", a0.data); *out_type = fl_type_prim(TY_FLOAT);
        } else {
            char *as = fl_type_to_str(at);
            fl_error(e->as.call.args[0]->file, e->as.call.args[0]->line, e->as.call.args[0]->col,
                     "Built-in 'abs' expects int or float, got %s", as);
            free(as); fl_type_free(at); sb_free(&a0); cg->had_error = true; goto done;
        }
        fl_type_free(at); sb_free(&a0); ok = true; goto done;
    }
    if (strcmp(name, "min") == 0 || strcmp(name, "max") == 0) {
        bool is_min = (name[1] == 'i');
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0}; Type *t0 = NULL, *t1 = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &a0, &t0, false, NULL) ||
            !gen_expr(cg, e->as.call.args[1], &a1, &t1, false, NULL)) {
            fl_type_free(t0); fl_type_free(t1); sb_free(&a0); sb_free(&a1); goto done;
        }
        if (!is_numeric(t0) || !is_numeric(t1)) {
            char *s0 = fl_type_to_str(t0), *s1 = fl_type_to_str(t1);
            fl_error(e->file, e->line, e->col, "Built-in '%s' expects numeric arguments, got %s and %s", name, s0, s1);
            free(s0); free(s1); fl_type_free(t0); fl_type_free(t1); sb_free(&a0); sb_free(&a1); cg->had_error = true; goto done;
        }
        if (t0->kind == TY_FLOAT || t1->kind == TY_FLOAT) {
            if (is_min) cg->need_min_float = true; else cg->need_max_float = true;
            sb_printf(out, "fl_%s_float((double)(%s), (double)(%s))", is_min ? "min" : "max", a0.data, a1.data);
            *out_type = fl_type_prim(TY_FLOAT);
        } else {
            if (is_min) cg->need_min_int = true; else cg->need_max_int = true;
            sb_printf(out, "fl_%s_int((int64_t)(%s), (int64_t)(%s))", is_min ? "min" : "max", a0.data, a1.data);
            *out_type = fl_type_prim(TY_INT);
        }
        fl_type_free(t0); fl_type_free(t1); sb_free(&a0); sb_free(&a1); ok = true; goto done;
    }
    if (strcmp(name, "sqrt") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_math = true; sb_printf(out, "sqrt(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "pow") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_flt, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_math = true; sb_printf(out, "pow(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "sin") == 0 || strcmp(name, "cos") == 0 || strcmp(name, "tan") == 0 ||
        strcmp(name, "floor") == 0 || strcmp(name, "ceil") == 0 || strcmp(name, "round") == 0 ||
        strcmp(name, "fabs") == 0 || strcmp(name, "exp") == 0 || strcmp(name, "log") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_math = true; sb_printf(out, "%s(%s)", name, a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "atan2") == 0 || strcmp(name, "fmod") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_flt, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_math = true; sb_printf(out, "%s(%s, %s)", name, a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "args") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        Type *str_list = fl_type_list(fl_type_prim(TY_STR));
        mark_list_op(cg, str_list, LIST_OP_NEW | LIST_OP_PUSH);
        cg->need_args = true; sb_append(out, "fl_args()"); *out_type = str_list; ok = true; goto done;
    }
    if (strcmp(name, "env") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_env = true; sb_printf(out, "fl_env(%s)", a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "asin") == 0 || strcmp(name, "acos") == 0 ||
        strcmp(name, "sinh") == 0 || strcmp(name, "cosh") == 0 || strcmp(name, "tanh") == 0 ||
        strcmp(name, "log2") == 0 || strcmp(name, "log10") == 0 || strcmp(name, "cbrt") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_math = true; sb_printf(out, "%s(%s)", name, a0.data); sb_free(&a0); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "hypot") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_flt, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_math = true; sb_printf(out, "hypot(%s, %s)", a0.data, a1.data); sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_FLOAT); ok = true; goto done;
    }
    if (strcmp(name, "is_nan") == 0 || strcmp(name, "is_inf") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_flt, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_math = true; sb_printf(out, "(%s(%s) != 0)", strcmp(name, "is_nan") == 0 ? "isnan" : "isinf", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_BOOL); ok = true; goto done;
    }
    if (strcmp(name, "char_at") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_char_at = true; cg->need_throw = true;
        sb_printf(out, "fl_char_at(%s, %s)", a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_U8); ok = true; goto done;
    }
    if (strcmp(name, "str_hash") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_str_hash = true;
        sb_printf(out, "fl_str_hash(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_U64); ok = true; goto done;
    }
    if (strcmp(name, "utf16_len") == 0) {
        if (!check_arg_count(cg, e, 1)) goto done;
        StrBuf a0 = {0}; if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name)) { sb_free(&a0); goto done; }
        cg->need_utf16_len = true;
        sb_printf(out, "fl_utf16_len(%s)", a0.data);
        sb_free(&a0); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "utf16_at") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_str, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_utf16_at = true; cg->need_throw = true;
        sb_printf(out, "fl_utf16_at(%s, %s)", a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_U16); ok = true; goto done;
    }
    if (strcmp(name, "from_utf8_bytes") == 0) {
        if (!check_arg_count(cg, e, 2)) goto done;
        StrBuf a0 = {0}, a1 = {0};
        if (!gen_typed_arg(cg, e, 0, t_ptr, &a0, NULL, name) ||
            !gen_typed_arg(cg, e, 1, t_int, &a1, NULL, name)) { sb_free(&a0); sb_free(&a1); goto done; }
        cg->need_from_utf8_bytes = true; cg->need_throw = true;
        sb_printf(out, "fl_from_utf8_bytes(%s, %s)", a0.data, a1.data);
        sb_free(&a0); sb_free(&a1); *out_type = fl_type_prim(TY_STR); ok = true; goto done;
    }
    if (strcmp(name, "type_name") == 0 || strcmp(name, "type_id") == 0) {
        bool want_name = (name[5] == 'n');
        if (!check_arg_count(cg, e, 1)) goto done;
        if (e->as.call.args[0]->kind == EXPR_NULL) {
            if (want_name) { sb_append(out, "FL_STR(\"null\")"); *out_type = fl_type_prim(TY_STR); }
            else { sb_append(out, "INT64_C(0)"); *out_type = fl_type_prim(TY_INT); }
            ok = true; goto done;
        }
        StrBuf a0 = {0}; Type *vt = NULL;
        if (!gen_expr(cg, e->as.call.args[0], &a0, &vt, false, NULL)) { sb_free(&a0); goto done; }
        if (vt->kind == TY_STRUCT) {
            int sidx = find_struct_idx(cg, vt->name);
            int ridx = sidx >= 0 ? struct_root_idx(cg, sidx) : -1;
            if (ridx >= 0 && struct_is_oop(cg, ridx)) {
                if (want_name) sb_printf(out, "_fl_tname_%s((const FlS_%s *)(%s))", cg->structs[ridx].name, cg->structs[ridx].name, a0.data);
                else sb_printf(out, "(int64_t)_fl_tid_%s((const FlS_%s *)(%s))", cg->structs[ridx].name, cg->structs[ridx].name, a0.data);
            } else {
                if (want_name) {
                    sb_append(out, "FL_STR(\"");
                    sb_append_cstr_body(out, vt->name, strlen(vt->name), false);
                    sb_append(out, "\")");
                } else {
                    sb_printf(out, "INT64_C(%d)", sidx >= 0 ? sidx + 1 : 0);
                }
            }
        } else if (vt->kind == TY_IFACE) {
            if (want_name) sb_printf(out, "_fl_itname_%s(%s)", vt->name, a0.data);
            else sb_printf(out, "(int64_t)_fl_itid_%s(%s)", vt->name, a0.data);
        } else {
            char *ts = fl_type_to_str(vt);
            if (want_name) {
                sb_printf(out, "((void)(%s), FL_STR(\"", a0.data);
                sb_append_cstr_body(out, ts, strlen(ts), false);
                sb_append(out, "\"))");
            } else {
                uint64_t h = UINT64_C(14695981039346656037);
                for (const unsigned char *p = (const unsigned char *)ts; *p; p++) { h ^= (uint64_t)*p; h *= UINT64_C(1099511628211); }
                uint64_t pid = 100000u + (h & 0x3FFFFFFFu);
                sb_printf(out, "((void)(%s), INT64_C(%" PRIu64 "))", a0.data, pid);
            }
            free(ts);
        }
        sb_free(&a0); fl_type_free(vt);
        *out_type = fl_type_prim(want_name ? TY_STR : TY_INT);
        ok = true; goto done;
    }
    if (strcmp(name, "time_us") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_time_us = true; sb_append(out, "fl_time_us()"); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "time_ns") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_time_ns = true; sb_append(out, "fl_time_ns()"); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }
    if (strcmp(name, "time_ms") == 0) {
        if (!check_arg_count(cg, e, 0)) goto done;
        cg->need_time_ms = true; sb_append(out, "fl_time_ms()"); *out_type = fl_type_prim(TY_INT); ok = true; goto done;
    }

done:
    fl_type_free(t_int); fl_type_free(t_u8); fl_type_free(t_u16);
    fl_type_free(t_u32); fl_type_free(t_u64); fl_type_free(t_flt);
    fl_type_free(t_str); fl_type_free(t_ptr);
    return ok;
}

/* ---- Shared Binary Op Codegen (used by EXPR_BINARY and STMT_COMPOUND_ASSIGN) ---- */

static bool gen_bin_op_typed(CodeGen *cg, const char *file, int line, int col,
                             TokKind op, const Expr *le, const StrBuf *lhs, const Type *lt,
                             const Expr *re, const StrBuf *rhs, const Type *rt,
                             StrBuf *out, Type **out_type) {
    if (op == TOK_KW_AND || op == TOK_KW_OR) {
        if (lt->kind != TY_BOOL || rt->kind != TY_BOOL) {
            char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
            fl_error(file, line, col, "Operator %s requires bool operands, got %s and %s", fl_tok_name(op), ls, rs);
            free(ls); free(rs); cg->had_error = true; return false;
        }
        sb_printf(out, "(%s %s %s)", lhs->data, bin_op_c(op), rhs->data);
        *out_type = fl_type_prim(TY_BOOL);
        return true;
    }
    if (op == TOK_AMP || op == TOK_PIPE || op == TOK_CARET) {
        if (!is_int_type(lt) || !is_int_type(rt)) {
            char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
            fl_error(file, line, col, "Bitwise operator %s requires integer operands, got %s and %s", fl_tok_name(op), ls, rs);
            free(ls); free(rs); cg->had_error = true; return false;
        }
        TypeKind rk = common_int_kind(lt, le, rt, re);
        const char *cr = c_int_kind_str(rk);
        sb_printf(out, "((%s)((%s)(%s) %s (%s)(%s)))", cr, cr, lhs->data, bin_op_c(op), cr, rhs->data);
        *out_type = fl_type_prim(rk);
        return true;
    }
    if (op == TOK_SHL || op == TOK_SHR) {
        if (!is_int_type(lt) || !is_int_type(rt)) {
            char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
            fl_error(file, line, col, "Shift operator %s requires integer operands, got %s and %s", fl_tok_name(op), ls, rs);
            free(ls); free(rs); cg->had_error = true; return false;
        }
        const char *cl = c_int_kind_str(lt->kind);
        if (op == TOK_SHL) sb_printf(out, "((%s)((uint64_t)(%s) << (unsigned)(%s)))", cl, lhs->data, rhs->data);
        else if (is_unsigned_kind(lt->kind)) sb_printf(out, "((%s)((uint64_t)(%s) >> (unsigned)(%s)))", cl, lhs->data, rhs->data);
        else sb_printf(out, "((%s)((%s)(%s) >> (unsigned)(%s)))", cl, cl, lhs->data, rhs->data);
        *out_type = fl_type_clone(lt);
        return true;
    }
    if (op == TOK_EQEQ || op == TOK_NEQ) {
        if (lt->kind == TY_STR && rt->kind == TY_STR) {
            if (fs_disallow(cg, file, line, col, "String comparison is")) return false;
            sb_printf(out, "(strcmp((%s).data, (%s).data) %s 0)", lhs->data, rhs->data, op == TOK_EQEQ ? "==" : "!=");
            *out_type = fl_type_prim(TY_BOOL);
            return true;
        }
        if ((lt->kind == TY_BOOL && rt->kind == TY_BOOL) ||
            (lt->kind == TY_PTR && rt->kind == TY_PTR) ||
            (lt->kind == TY_TPTR && rt->kind == TY_TPTR && fl_type_eq(lt, rt)) ||
            (lt->kind == TY_FN && rt->kind == TY_FN && fl_type_eq(lt, rt)) ||
            (lt->kind == TY_STRUCT && rt->kind == TY_STRUCT && fl_type_eq(lt, rt)) ||
            (lt->kind == TY_JSON && rt->kind == TY_JSON) ||
            (lt->kind == TY_THREAD && rt->kind == TY_THREAD) ||
            (lt->kind == TY_MUTEX && rt->kind == TY_MUTEX) ||
            (lt->kind == TY_ENUM && rt->kind == TY_ENUM && fl_type_eq(lt, rt))) {
            sb_printf(out, "(%s %s %s)", lhs->data, bin_op_c(op), rhs->data);
            *out_type = fl_type_prim(TY_BOOL);
            return true;
        }
        if ((lt->kind == TY_TPTR && rt->kind == TY_PTR) ||
            (lt->kind == TY_PTR && rt->kind == TY_TPTR) ||
            ((lt->kind == TY_STRUCT || lt->kind == TY_JSON || lt->kind == TY_THREAD || lt->kind == TY_MUTEX) &&
             rt->kind == TY_PTR && re && re->kind == EXPR_NULL) ||
            (lt->kind == TY_PTR &&
             (rt->kind == TY_STRUCT || rt->kind == TY_JSON || rt->kind == TY_THREAD || rt->kind == TY_MUTEX) &&
             le && le->kind == EXPR_NULL)) {
            sb_printf(out, "((void *)(uintptr_t)(%s) %s (void *)(uintptr_t)(%s))", lhs->data, bin_op_c(op), rhs->data);
            *out_type = fl_type_prim(TY_BOOL);
            return true;
        }
        if (lt->kind == TY_IFACE && re && re->kind == EXPR_NULL) {
            sb_printf(out, "((%s).obj %s NULL)", lhs->data, bin_op_c(op));
            *out_type = fl_type_prim(TY_BOOL); return true;
        }
        if (rt->kind == TY_IFACE && le && le->kind == EXPR_NULL) {
            sb_printf(out, "(NULL %s (%s).obj)", bin_op_c(op), rhs->data);
            *out_type = fl_type_prim(TY_BOOL); return true;
        }
        if (lt->kind == TY_FN && re && re->kind == EXPR_NULL) {
            char *ct = c_type_str(lt);
            sb_printf(out, "((%s) %s ((%s)0))", lhs->data, bin_op_c(op), ct);
            free(ct); *out_type = fl_type_prim(TY_BOOL); return true;
        }
        if (rt->kind == TY_FN && le && le->kind == EXPR_NULL) {
            char *ct = c_type_str(rt);
            sb_printf(out, "(((%s)0) %s (%s))", ct, bin_op_c(op), rhs->data);
            free(ct); *out_type = fl_type_prim(TY_BOOL); return true;
        }
        if (is_numeric(lt) && is_numeric(rt)) {
            if (lt->kind == TY_FLOAT || rt->kind == TY_FLOAT) {
                sb_printf(out, "((double)(%s) %s (double)(%s))", lhs->data, bin_op_c(op), rhs->data);
            } else {
                TypeKind ck = common_int_kind(lt, le, rt, re);
                const char *cc = c_int_kind_str(ck);
                sb_printf(out, "((%s)(%s) %s (%s)(%s))", cc, lhs->data, bin_op_c(op), cc, rhs->data);
            }
            *out_type = fl_type_prim(TY_BOOL);
            return true;
        }
        char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
        fl_error(file, line, col, "Cannot compare %s and %s with %s", ls, rs, fl_tok_name(op));
        free(ls); free(rs); cg->had_error = true; return false;
    }
    if (op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
        if (!is_numeric(lt) || !is_numeric(rt)) {
            char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
            fl_error(file, line, col, "Operator %s requires numeric operands, got %s and %s", fl_tok_name(op), ls, rs);
            free(ls); free(rs); cg->had_error = true; return false;
        }
        if (lt->kind == TY_FLOAT || rt->kind == TY_FLOAT) {
            sb_printf(out, "((double)(%s) %s (double)(%s))", lhs->data, bin_op_c(op), rhs->data);
        } else {
            TypeKind ck = common_int_kind(lt, le, rt, re);
            const char *cc = c_int_kind_str(ck);
            sb_printf(out, "((%s)(%s) %s (%s)(%s))", cc, lhs->data, bin_op_c(op), cc, rhs->data);
        }
        *out_type = fl_type_prim(TY_BOOL);
        return true;
    }
    if (op == TOK_PERCENT) {
        if (!is_int_type(lt) || !is_int_type(rt)) {
            char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
            fl_error(file, line, col, "Operator '%%' requires integer operands, got %s and %s", ls, rs);
            free(ls); free(rs); cg->had_error = true; return false;
        }
        TypeKind rk = common_int_kind(lt, le, rt, re);
        if (!cg->freestanding && rk == TY_INT) {
            cg->need_imod = true; cg->need_throw = true;
            sb_printf(out, "fl_imod((int64_t)(%s), (int64_t)(%s))", lhs->data, rhs->data);
        } else {
            const char *cr = c_int_kind_str(rk);
            sb_printf(out, "((%s)((%s)(%s) %% (%s)(%s)))", cr, cr, lhs->data, cr, rhs->data);
        }
        *out_type = fl_type_prim(rk);
        return true;
    }
    if (op == TOK_PLUS && lt->kind == TY_STR && rt->kind == TY_STR) {
        if (fs_disallow(cg, file, line, col, "String concatenation is")) return false;
        cg->need_str_concat = true;
        sb_printf(out, "fl_str_concat(%s, %s)", lhs->data, rhs->data);
        *out_type = fl_type_prim(TY_STR);
        return true;
    }
    if (!is_numeric(lt) || !is_numeric(rt)) {
        char *ls = fl_type_to_str(lt), *rs = fl_type_to_str(rt);
        fl_error(file, line, col, "Operator %s requires numeric operands, got %s and %s", fl_tok_name(op), ls, rs);
        free(ls); free(rs); cg->had_error = true; return false;
    }
    if (lt->kind == TY_FLOAT || rt->kind == TY_FLOAT) {
        sb_printf(out, "((double)(%s) %s (double)(%s))", lhs->data, bin_op_c(op), rhs->data);
        *out_type = fl_type_prim(TY_FLOAT);
    } else {
        TypeKind rk = common_int_kind(lt, le, rt, re);
        if (op == TOK_SLASH && !cg->freestanding && rk == TY_INT) {
            cg->need_idiv = true; cg->need_throw = true;
            sb_printf(out, "fl_idiv((int64_t)(%s), (int64_t)(%s))", lhs->data, rhs->data);
        } else {
            const char *cr = c_int_kind_str(rk);
            sb_printf(out, "((%s)((%s)(%s) %s (%s)(%s)))", cr, cr, lhs->data, bin_op_c(op), cr, rhs->data);
        }
        *out_type = fl_type_prim(rk);
    }
    return true;
}

/* ---- Expression Generation ---- */

static bool gen_expr(CodeGen *cg, const Expr *e, StrBuf *out, Type **out_type,
                     bool allow_void, const Type *expected_type) {
    switch (e->kind) {
    case EXPR_INT:
        if (e->as.int_lit.is_char) {
            sb_printf(out, "((uint8_t)%" PRIu64 ")", e->as.int_lit.val);
            *out_type = fl_type_prim(TY_U8);
        } else if (e->as.int_lit.is_u64) {
            sb_printf(out, "UINT64_C(%" PRIu64 ")", e->as.int_lit.val);
            *out_type = fl_type_prim(TY_U64);
        } else {
            sb_printf(out, "INT64_C(%" PRIu64 ")", e->as.int_lit.val);
            *out_type = fl_type_prim(TY_INT);
        }
        return true;

    case EXPR_FLOAT: {
        char buf[64];
        snprintf(buf, sizeof(buf), "%.17g", e->as.float_val);
        sb_append(out, buf);
        if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E')) sb_append(out, ".0");
        *out_type = fl_type_prim(TY_FLOAT);
        return true;
    }

    case EXPR_BOOL:
        sb_append(out, e->as.bool_val ? "true" : "false");
        *out_type = fl_type_prim(TY_BOOL);
        return true;

    case EXPR_NULL:
        sb_append(out, "((void *)0)");
        *out_type = fl_type_prim(TY_PTR);
        return true;

    case EXPR_STRING:
        if (!e->as.str.has_interp) {
            if (!cg->freestanding) sb_append(out, "FL_STR(");
            sb_append_char(out, '"');
            sb_append_cstr_body(out, e->as.str.parts[0].text, e->as.str.parts[0].len, false);
            sb_append_char(out, '"');
            if (!cg->freestanding) sb_append_char(out, ')');
            *out_type = fl_type_prim(TY_STR);
            return true;
        }
        if (fs_disallow(cg, e->file, e->line, e->col, "String interpolation is")) return false;
        cg->need_fmt = true;
        if (!emit_formatted_call(cg, "fl_fmt", e, false, out)) return false;
        *out_type = fl_type_prim(TY_STR);
        return true;

    case EXPR_ZONE: {
        if (fs_disallow(cg, e->file, e->line, e->col, "'zone' expression is")) return false;
        if (!cg->pre_stmts) {
            fl_error(e->file, e->line, e->col, "'zone' expression is not allowed in this context");
            cg->had_error = true; return false;
        }
        if (cg->zone_depth >= 63) {
            fl_error(e->file, e->line, e->col, "Too many nested 'zone' blocks");
            cg->had_error = true; return false;
        }
        unsigned int zid = ++cg->tmp_id;
        cg->zone_id_stack[++cg->zone_depth] = zid;
        StrBuf zbody = {0};
        StrBuf *saved_pre = cg->pre_stmts;
        cg->pre_stmts = NULL;
        push_scope(cg);
        size_t zscope_idx = cg->scope_count - 1;
        cg->scopes[zscope_idx].is_zone = true;
        cg->scopes[zscope_idx].is_zone_expr = true;
        cg->scopes[zscope_idx].zone_id = zid;
        cg->scopes[zscope_idx].zone_entry_try_depth = cg->try_depth;
        if (expected_type && expected_type->kind != TY_NONE) {
            cg->scopes[zscope_idx].zone_ret_type = fl_type_clone(expected_type);
        }
        int saved_indent = cg->indent;
        cg->indent = saved_indent + 1;
        bool ok = gen_stmt_list(cg, &e->as.zone_expr.body, &zbody);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[zscope_idx]); emit_scope_defers(cg, &cg->scopes[zscope_idx], &zbody); }
        if (ok) emit_scope_releases(cg, &cg->scopes[zscope_idx], &zbody);
        Type *ret_t = cg->scopes[zscope_idx].zone_ret_type ? fl_type_clone(cg->scopes[zscope_idx].zone_ret_type) : NULL;
        fl_type_free(cg->scopes[zscope_idx].zone_ret_type);
        cg->scopes[zscope_idx].zone_ret_type = NULL;
        pop_scope(cg);
        cg->zone_depth--;
        cg->indent = saved_indent;
        cg->pre_stmts = saved_pre;
        if (!ok) { fl_type_free(ret_t); sb_free(&zbody); return false; }
        if (!ret_t) {
            fl_error(e->file, e->line, e->col, "'zone' expression must contain at least one 'keep' statement");
            sb_free(&zbody); cg->had_error = true; return false;
        }
        char *rct = c_type_str(ret_t);
        cg->need_throw = true;
        emit_indent(cg, cg->pre_stmts);
        sb_printf(cg->pre_stmts, "%s%s_fl_zr_%u = ", rct, rct[strlen(rct) - 1] == '*' ? "" : " ", zid);
        if (type_needs_arc(cg, ret_t)) emit_arc_zero_val(cg, ret_t, cg->pre_stmts);
        else emit_default_value(cg, ret_t, cg->pre_stmts, NULL, 0);
        sb_append(cg->pre_stmts, ";\n");
        free(rct);
        emit_indent(cg, cg->pre_stmts);
        sb_printf(cg->pre_stmts, "{\n");
        cg->indent++;
        emit_indent(cg, cg->pre_stmts);
        sb_printf(cg->pre_stmts, "FlZone _fl_z_%u; fl_zone_enter(&_fl_z_%u);\n", zid, zid);
        if (zbody.len > 0) sb_append_n(cg->pre_stmts, zbody.data, zbody.len);
        sb_free(&zbody);
        emit_indent(cg, cg->pre_stmts);
        sb_append(cg->pre_stmts, "fl_throw(FL_STR(\"zone expression exited without executing 'keep'\"));\n");
        emit_indent(cg, cg->pre_stmts);
        sb_printf(cg->pre_stmts, "_fl_z_end_%u: ;\n", zid);
        emit_indent(cg, cg->pre_stmts);
        sb_printf(cg->pre_stmts, "fl_zone_exit(&_fl_z_%u);\n", zid);
        if (type_needs_arc(cg, ret_t)) {
            char zr_name[64];
            snprintf(zr_name, sizeof(zr_name), "_fl_zr_%u", zid);
            emit_indent(cg, cg->pre_stmts);
            if (ret_t->kind == TY_STR) sb_printf(cg->pre_stmts, "fl_tmp_push_str_new(%s);\n", zr_name);
            else if (is_managed_obj_kind(ret_t->kind)) sb_printf(cg->pre_stmts, "fl_tmp_push_new((FlObj *)(%s));\n", zr_name);
            else {
                char *tk = type_key(ret_t);
                sb_printf(cg->pre_stmts, "fl_tmp_push_new_%s(%s);\n", tk, zr_name);
                free(tk);
            }
        }
        cg->indent--;
        emit_indent(cg, cg->pre_stmts);
        sb_append(cg->pre_stmts, "}\n");
        sb_printf(out, "_fl_zr_%u", zid);
        *out_type = ret_t;
        return true;
    }

    case EXPR_LAMBDA: {
        size_t pcount = e->as.lambda.param_count;
        Param *lparams = NULL;
        if (pcount > 0) {
            lparams = (Param *)fl_calloc(pcount, sizeof(Param));
            for (size_t i = 0; i < pcount; i++) {
                lparams[i].name = fl_strdup_n(e->as.lambda.params[i].name, strlen(e->as.lambda.params[i].name));
                lparams[i].type = fl_type_clone(e->as.lambda.params[i].type);
                lparams[i].line = e->as.lambda.params[i].line;
                lparams[i].col = e->as.lambda.params[i].col;
                if (!resolve_type(cg, lparams[i].type, e->file, lparams[i].line, lparams[i].col)) {
                    for (size_t j = 0; j <= i; j++) { free(lparams[j].name); fl_type_free(lparams[j].type); }
                    free(lparams);
                    return false;
                }
                if (lparams[i].type->kind == TY_NONE) {
                    fl_error(e->file, lparams[i].line, lparams[i].col, "Lambda parameter cannot be void");
                    for (size_t j = 0; j <= i; j++) { free(lparams[j].name); fl_type_free(lparams[j].type); }
                    free(lparams);
                    cg->had_error = true; return false;
                }
            }
        }
        Type *lret = fl_type_clone(e->as.lambda.ret_type);
        if (!resolve_type(cg, lret, e->file, e->line, e->col)) {
            for (size_t i = 0; i < pcount; i++) { free(lparams[i].name); fl_type_free(lparams[i].type); }
            free(lparams); fl_type_free(lret); return false;
        }
        if (cg->outer_scope_depth >= 16) {
            fl_error(e->file, e->line, e->col, "Too many nested lambda expressions");
            for (size_t i = 0; i < pcount; i++) { free(lparams[i].name); fl_type_free(lparams[i].type); }
            free(lparams); fl_type_free(lret); cg->had_error = true; return false;
        }

        char lname[64];
        snprintf(lname, sizeof(lname), "lam_%u", ++cg->lambda_id);
        FuncDecl lam = {0};
        lam.name = fl_strdup_n(lname, strlen(lname));
        lam.params = lparams;
        lam.param_count = pcount;
        lam.ret_type = lret;
        lam.body = fl_stmt_list_clone(&e->as.lambda.body);
        lam.is_internal = true;
        lam.file = e->file;
        lam.line = e->line;
        lam.col = e->col;
        int fidx = cg_add_func(cg, lam);
        cg->func_body_done[fidx] = true;

        /* Save enclosing function context & push outer scopes for capture check */
        Scope *saved_scopes = cg->scopes;
        size_t saved_scount = cg->scope_count, saved_scap = cg->scope_cap;
        TryDeferCtx *saved_td[64]; memcpy(saved_td, cg->td_stack, sizeof(saved_td));
        int saved_td_depth = cg->td_depth;
        LabelSym *saved_labels = cg->labels;
        size_t saved_lcount = cg->label_count, saved_lcap = cg->label_cap;
        Type *saved_ret = cg->current_ret;
        const StructDecl *saved_struct = cg->current_struct;
        bool saved_in_func = cg->in_func;
        bool saved_fn_has_try = cg->func_has_try;
        int saved_try_depth = cg->try_depth;
        int saved_try_ids[64]; memcpy(saved_try_ids, cg->try_id_stack, sizeof(saved_try_ids));
        int saved_loop_depth = cg->loop_depth;
        int saved_loop_try[64]; memcpy(saved_loop_try, cg->loop_try_stack, sizeof(saved_loop_try));
        size_t saved_loop_scope[64]; memcpy(saved_loop_scope, cg->loop_scope_stack, sizeof(saved_loop_scope));
        int saved_zone_depth = cg->zone_depth;
        unsigned int saved_zone_ids[64]; memcpy(saved_zone_ids, cg->zone_id_stack, sizeof(saved_zone_ids));
        StrBuf *saved_pre = cg->pre_stmts;
        bool saved_tm_active = cg->stmt_tm_active;
        unsigned int saved_tm_id = cg->stmt_tm_id;
        int saved_defers = cg->active_defer_count;
        int saved_indent = cg->indent;

        cg->outer_scopes[cg->outer_scope_depth] = saved_scopes;
        cg->outer_scope_counts[cg->outer_scope_depth] = saved_scount;
        cg->outer_scope_depth++;
        cg->scopes = NULL; cg->scope_count = 0; cg->scope_cap = 0;
        cg->td_depth = 0;
        cg->labels = NULL; cg->label_count = 0; cg->label_cap = 0;
        cg->pre_stmts = NULL; cg->stmt_tm_active = false; cg->stmt_tm_id = 0;

        FuncDecl lam_copy = fl_func_clone(&cg->funcs[fidx]);
        bool ok = gen_func_body(cg, &lam_copy, NULL, &cg->lambda_defs);
        fl_func_free(&lam_copy);

        while (cg->scope_count > 0) pop_scope(cg);
        free(cg->scopes);
        clear_labels(cg);
        cg->outer_scope_depth--;

        cg->scopes = saved_scopes; cg->scope_count = saved_scount; cg->scope_cap = saved_scap;
        memcpy(cg->td_stack, saved_td, sizeof(saved_td)); cg->td_depth = saved_td_depth;
        cg->labels = saved_labels; cg->label_count = saved_lcount; cg->label_cap = saved_lcap;
        cg->current_ret = saved_ret; cg->current_struct = saved_struct;
        cg->in_func = saved_in_func; cg->func_has_try = saved_fn_has_try;
        cg->try_depth = saved_try_depth; memcpy(cg->try_id_stack, saved_try_ids, sizeof(saved_try_ids));
        cg->loop_depth = saved_loop_depth; memcpy(cg->loop_try_stack, saved_loop_try, sizeof(saved_loop_try));
        memcpy(cg->loop_scope_stack, saved_loop_scope, sizeof(saved_loop_scope));
        cg->zone_depth = saved_zone_depth; memcpy(cg->zone_id_stack, saved_zone_ids, sizeof(saved_zone_ids));
        cg->pre_stmts = saved_pre; cg->stmt_tm_active = saved_tm_active; cg->stmt_tm_id = saved_tm_id;
        cg->active_defer_count = saved_defers; cg->indent = saved_indent;
        if (!ok) return false;

        Type **ft_ps = NULL;
        if (pcount > 0) {
            ft_ps = (Type **)fl_calloc(pcount, sizeof(Type *));
            for (size_t i = 0; i < pcount; i++) ft_ps[i] = fl_type_clone(cg->funcs[fidx].params[i].type);
        }
        Type *ft = fl_type_fn(ft_ps, pcount, fl_type_clone(cg->funcs[fidx].ret_type));
        ft->abi = cg->funcs[fidx].attrs.abi;
        if (ft->abi != FL_ABI_DEFAULT) cg->need_abi_macros = true;
        register_fntype(cg, ft);
        emit_func_cname(cg, &cg->funcs[fidx], out);
        *out_type = ft;
        return true;
    }

    case EXPR_U16_STRING: {
        if (cg->u16_lit_count >= cg->u16_lit_cap) {
            cg->u16_lit_cap = cg->u16_lit_cap == 0 ? 4 : cg->u16_lit_cap * 2;
            cg->u16_lits = (U16Lit *)fl_realloc(cg->u16_lits, cg->u16_lit_cap * sizeof(U16Lit));
        }
        size_t idx = cg->u16_lit_count++;
        cg->u16_lits[idx].unit_count = e->as.u16_str.unit_count;
        if (e->as.u16_str.unit_count > 0) {
            cg->u16_lits[idx].units = (uint16_t *)fl_malloc(e->as.u16_str.unit_count * sizeof(uint16_t));
            memcpy(cg->u16_lits[idx].units, e->as.u16_str.units, e->as.u16_str.unit_count * sizeof(uint16_t));
        } else {
            cg->u16_lits[idx].units = NULL;
        }
        sb_printf(out, "((uint16_t *)(uintptr_t)_fl_u16_%lu)", (unsigned long)idx);
        *out_type = fl_type_tptr(fl_type_prim(TY_U16));
        return true;
    }

    case EXPR_IDENT: {
        VarSym *sym = lookup_var_mut(cg, e->as.ident);
        if (sym) {
            sym->used = true;
            if (sym->is_ref && sym->type->kind == TY_RAW_STRUCT) sb_printf(out, "(*%s)", sym->c_name);
            else sb_append(out, sym->c_name);
            *out_type = fl_type_clone(sym->type);
            return true;
        }
        int gi = find_global_idx(cg, e->as.ident);
        if (gi >= 0) {
            emit_global_cname(&cg->prog->globals[gi], out);
            *out_type = fl_type_clone(cg->prog->globals[gi].ann_type);
            return true;
        }
        int ci = find_const_idx(cg, e->as.ident);
        if (ci >= 0) {
            sb_printf(out, "_fl_c_%s", cg->prog->consts[ci].name);
            *out_type = fl_type_clone(cg->const_vals[ci].type);
            return true;
        }
        const FuncDecl *fn = lookup_func(cg, e->as.ident);
        if (fn) {
            Type **ps = NULL;
            if (fn->param_count > 0) {
                ps = (Type **)fl_calloc(fn->param_count, sizeof(Type *));
                for (size_t i = 0; i < fn->param_count; i++) ps[i] = fl_type_clone(fn->params[i].type);
            }
            Type *ft = fl_type_fn(ps, fn->param_count, fl_type_clone(fn->ret_type));
            ft->abi = fn->attrs.abi;
            if (ft->abi != FL_ABI_DEFAULT) cg->need_abi_macros = true;
            register_fntype(cg, ft);
            emit_func_cname(cg, fn, out);
            *out_type = ft;
            return true;
        }
        if (is_outer_local(cg, e->as.ident)) {
            fl_error(e->file, e->line, e->col, "Lambda cannot capture outer local variable '%s'", e->as.ident);
        } else {
            fl_error(e->file, e->line, e->col, "Undefined variable '%s'", e->as.ident);
        }
        cg->had_error = true; return false;
    }

    case EXPR_SIZEOF: {
        Type *tt = e->as.sizeof_expr.target_type;
        if (tt->kind == TY_NONE) {
            fl_error(e->file, e->line, e->col, "Cannot take sizeof(void)");
            cg->had_error = true; return false;
        }
        if (!resolve_type(cg, tt, e->file, e->line, e->col)) return false;
        char *ct = c_type_str(tt);
        sb_printf(out, "((int64_t)sizeof(%s))", ct);
        free(ct);
        *out_type = fl_type_prim(TY_INT);
        return true;
    }

    case EXPR_CAST: {
        StrBuf eb = {0}; Type *st = NULL;
        Type *tt = e->as.cast.target_type;
        if (!resolve_type(cg, tt, e->file, e->line, e->col)) return false;
        if (!gen_expr(cg, e->as.cast.expr, &eb, &st, false, NULL)) { sb_free(&eb); return false; }

        bool valid = false;
        if (is_numeric(st) && is_numeric(tt)) {
            char *ct = c_type_str(tt); sb_printf(out, "((%s)(%s))", ct, eb.data); free(ct); valid = true;
        } else if (st->kind == TY_BOOL && is_int_type(tt)) {
            char *ct = c_type_str(tt); sb_printf(out, "((%s)((%s) ? 1 : 0))", ct, eb.data); free(ct); valid = true;
        } else if ((st->kind == TY_PTR || st->kind == TY_TPTR) && tt->kind == TY_U64) {
            sb_printf(out, "((uint64_t)(uintptr_t)(%s))", eb.data); valid = true;
        } else if (st->kind == TY_U64 && (tt->kind == TY_PTR || tt->kind == TY_TPTR)) {
            char *ct = c_type_str(tt); sb_printf(out, "((%s)(uintptr_t)(%s))", ct, eb.data); free(ct); valid = true;
        } else if ((st->kind == TY_PTR || st->kind == TY_TPTR) &&
                   (tt->kind == TY_PTR || tt->kind == TY_TPTR)) {
            char *ct = c_type_str(tt); sb_printf(out, "((%s)(uintptr_t)(%s))", ct, eb.data); free(ct); valid = true;
        }
        if (!valid) {
            char *ss = fl_type_to_str(st), *ts = fl_type_to_str(tt);
            fl_error(e->file, e->line, e->col, "Cannot cast %s to %s", ss, ts);
            free(ss); free(ts); fl_type_free(st); sb_free(&eb); cg->had_error = true; return false;
        }
        *out_type = fl_type_clone(tt);
        fl_type_free(st); sb_free(&eb);
        return true;
    }

    case EXPR_TUPLE: {
        size_t n = e->as.tuple.item_count;
        StrBuf *parts = (StrBuf *)fl_calloc(n, sizeof(StrBuf));
        Type **types = (Type **)fl_calloc(n, sizeof(Type *));
        Type **elems = (Type **)fl_calloc(n, sizeof(Type *));
        bool has_exp = (expected_type && expected_type->kind == TY_TUPLE && expected_type->param_count == n);
        bool ok = true;
        for (size_t i = 0; i < n; i++) {
            const Type *et = has_exp ? expected_type->params[i] : NULL;
            if (!gen_expr(cg, e->as.tuple.items[i], &parts[i], &types[i], false, et)) { ok = false; break; }
            if (types[i]->kind == TY_NONE) {
                fl_error(e->as.tuple.items[i]->file, e->as.tuple.items[i]->line, e->as.tuple.items[i]->col,
                         "Tuple element cannot be void");
                cg->had_error = true; ok = false; break;
            }
            if (has_exp && is_assignable_expr(et, types[i], e->as.tuple.items[i])) {
                elems[i] = fl_type_clone(et);
            } else {
                elems[i] = fl_type_clone(types[i]);
            }
        }
        if (ok) {
            Type *tt = fl_type_tuple(elems, n);
            int tidx = register_tuple(cg, tt);
            sb_printf(out, "((Fl_%s){", cg->tuples[tidx].key);
            for (size_t i = 0; i < n; i++) {
                if (i > 0) sb_append(out, ", ");
                sb_printf(out, "._fl_t_%lu = ", (unsigned long)i);
                emit_coerced_value(tt->params[i], types[i], &parts[i], out);
            }
            sb_append(out, "})");
            *out_type = tt;
            elems = NULL;
        }
        if (elems) { for (size_t i = 0; i < n; i++) fl_type_free(elems[i]); free(elems); }
        for (size_t i = 0; i < n; i++) { sb_free(&parts[i]); fl_type_free(types[i]); }
        free(parts); free(types);
        return ok;
    }

    case EXPR_LIST: {
        size_t n = e->as.list.item_count;
        if (expected_type && expected_type->kind == TY_FIXED_ARR) {
            size_t want = expected_type->arr_len;
            if (n != 0 && n != want) {
                fl_error(e->file, e->line, e->col,
                         "Fixed array literal length mismatch: expected 0 or %lu elements, got %lu",
                         (unsigned long)want, (unsigned long)n);
                cg->had_error = true; return false;
            }
            int fidx = register_fixed_arr(cg, expected_type);
            char *fk = cg->farrs[fidx].key;
            if (n == 0) {
                sb_printf(out, "((Fl_%s){0})", fk);
                *out_type = fl_type_clone(expected_type);
                return true;
            }
            StrBuf *parts = (StrBuf *)fl_calloc(n, sizeof(StrBuf));
            Type **types = (Type **)fl_calloc(n, sizeof(Type *));
            bool ok = true;
            for (size_t i = 0; i < n; i++) {
                const Expr *item = e->as.list.items[i];
                if (!gen_expr(cg, item, &parts[i], &types[i], false, expected_type->elem)) { ok = false; break; }
                if (!is_assignable_expr(expected_type->elem, types[i], item)) {
                    char *es = fl_type_to_str(expected_type->elem), *ts = fl_type_to_str(types[i]);
                    fl_error(item->file, item->line, item->col,
                             "Fixed array element %lu type mismatch: expected %s, got %s",
                             (unsigned long)(i + 1), es, ts);
                    free(es); free(ts); cg->had_error = true; ok = false; break;
                }
            }
            if (ok) {
                sb_printf(out, "((Fl_%s){{", fk);
                for (size_t i = 0; i < n; i++) {
                    if (i > 0) sb_append(out, ", ");
                    emit_coerced_value(expected_type->elem, types[i], &parts[i], out);
                }
                sb_append(out, "}})");
                *out_type = fl_type_clone(expected_type);
            }
            for (size_t i = 0; i < n; i++) { sb_free(&parts[i]); fl_type_free(types[i]); }
            free(parts); free(types);
            return ok;
        }
        if (fs_disallow(cg, e->file, e->line, e->col, "Lists are")) return false;
        const Type *target_elem = (expected_type && expected_type->kind == TY_LIST) ? expected_type->elem : NULL;
        if (n == 0) {
            if (!target_elem) {
                fl_error(e->file, e->line, e->col, "Cannot infer type of empty list literal '[]'");
                cg->had_error = true; return false;
            }
            mark_list_op(cg, expected_type, LIST_OP_NEW);
            char *ek = type_key(target_elem);
            sb_printf(out, "fl_lnew_%s()", ek); free(ek);
            *out_type = fl_type_clone(expected_type);
            return true;
        }
        StrBuf *parts = (StrBuf *)fl_calloc(n, sizeof(StrBuf));
        Type **types = (Type **)fl_calloc(n, sizeof(Type *));
        Type *elem_type = target_elem ? fl_type_clone(target_elem) : NULL;
        bool ok = true;
        for (size_t i = 0; i < n; i++) {
            const Expr *item = e->as.list.items[i];
            if (!gen_expr(cg, item, &parts[i], &types[i], false, target_elem)) { ok = false; break; }
            if (!elem_type) elem_type = fl_type_clone(types[i]);
            else if (!target_elem && is_int_type(elem_type) && types[i]->kind == TY_FLOAT) {
                fl_type_free(elem_type); elem_type = fl_type_prim(TY_FLOAT);
            } else if (!is_assignable_expr(elem_type, types[i], item)) {
                char *es = fl_type_to_str(elem_type), *ts = fl_type_to_str(types[i]);
                fl_error(item->file, item->line, item->col,
                         "List element %lu type mismatch: expected %s, got %s", (unsigned long)(i + 1), es, ts);
                free(es); free(ts); cg->had_error = true; ok = false; break;
            }
        }
        if (ok) {
            Type *arr_t = fl_type_list(fl_type_clone(elem_type));
            mark_list_op(cg, arr_t, LIST_OP_OF);
            char *ek = type_key(elem_type), *ce = c_type_str(elem_type);
            sb_printf(out, "fl_lof_%s((size_t)%lu, (%s[]){", ek, (unsigned long)n, ce);
            free(ek); free(ce);
            for (size_t i = 0; i < n; i++) {
                if (i > 0) sb_append(out, ", ");
                emit_coerced_value(elem_type, types[i], &parts[i], out);
            }
            sb_append(out, "})");
            *out_type = arr_t;
        }
        fl_type_free(elem_type);
        for (size_t i = 0; i < n; i++) { sb_free(&parts[i]); fl_type_free(types[i]); }
        free(parts); free(types);
        return ok;
    }

    case EXPR_INDEX: {
        StrBuf tb = {0}, ib = {0}; Type *tt = NULL, *it = NULL;
        if (gen_lvalue_ptr_try_fixed(cg, e->as.index.target, &tb, &tt)) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "Array index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            int fidx = register_fixed_arr(cg, tt);
            cg->farrs[fidx].need_at = true;
            if (!cg->freestanding) cg->need_throw = true;
            if (cg->func_has_try || cg->td_depth > 0) {
                sb_printf(out, "(*fl_fa_at_%s((Fl_%s *)(uintptr_t)(%s), (int64_t)(%s)))",
                          cg->farrs[fidx].key, cg->farrs[fidx].key, tb.data, ib.data);
            } else {
                sb_printf(out, "(*fl_fa_at_%s(%s, (int64_t)(%s)))", cg->farrs[fidx].key, tb.data, ib.data);
            }
            *out_type = fl_type_clone(tt->elem);
            fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
            return true;
        }
        if (cg->had_error) return false;
        if (!gen_expr(cg, e->as.index.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
        if (tt->kind == TY_TPTR) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "Pointer index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            if (cg->freestanding) {
                sb_printf(out, "((%s)[(int64_t)(%s)])", tb.data, ib.data);
            } else {
                char *ct = c_type_str(tt);
                cg->need_chk_ptr = true; cg->need_throw = true;
                sb_printf(out, "(*(((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer indexing\")) + (int64_t)(%s)))",
                          ct, tb.data, ib.data);
                free(ct);
            }
            *out_type = fl_type_clone(tt->elem);
            fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
            return true;
        }
        if (fs_disallow(cg, e->file, e->line, e->col, "Dynamic indexing is")) {
            fl_type_free(tt); sb_free(&tb); return false;
        }
        if (tt->kind == TY_FIXED_ARR) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL) || !is_int_type(it)) {
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); return false;
            }
            sb_printf(out, "((%s).data[(size_t)(%s)])", tb.data, ib.data);
            *out_type = fl_type_clone(tt->elem);
        } else if (tt->kind == TY_LIST) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, NULL)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_int_type(it)) {
                fl_error(e->as.index.index->file, e->as.index.index->line, e->as.index.index->col,
                         "List index must be an integer");
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); cg->had_error = true; return false;
            }
            mark_list_op(cg, tt, LIST_OP_AT);
            char *ek = type_key(tt->elem);
            sb_printf(out, "(*fl_lat_%s(%s, (int64_t)(%s)))", ek, tb.data, ib.data); free(ek);
            *out_type = fl_type_clone(tt->elem);
        } else if (tt->kind == TY_MAP) {
            if (!gen_expr(cg, e->as.index.index, &ib, &it, false, tt->key)) {
                fl_type_free(tt); sb_free(&tb); sb_free(&ib); return false;
            }
            if (!is_assignable_expr(tt->key, it, e->as.index.index)) {
                error_type_mismatch(cg, e->as.index.index->file, e->as.index.index->line,
                                    e->as.index.index->col, "Map key type mismatch", tt->key, it);
                fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib); return false;
            }
            mark_map_op(cg, tt, MAP_OP_GET);
            char *mk = type_key(tt);
            sb_printf(out, "(*fl_mget_%s(%s, ", mk, tb.data);
            emit_coerced_value(tt->key, it, &ib, out);
            sb_append(out, "))"); free(mk);
            *out_type = fl_type_clone(tt->elem);
        } else {
            char *ts = fl_type_to_str(tt);
            fl_error(e->as.index.target->file, e->as.index.target->line, e->as.index.target->col,
                     "Cannot index value of type %s", ts);
            free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        fl_type_free(tt); fl_type_free(it); sb_free(&tb); sb_free(&ib);
        return true;
    }

    case EXPR_FIELD: {
        if (e->as.field.target->kind == EXPR_IDENT &&
            !lookup_var(cg, e->as.field.target->as.ident) &&
            find_global_idx(cg, e->as.field.target->as.ident) < 0 &&
            find_const_idx(cg, e->as.field.target->as.ident) < 0) {
            const EnumDecl *en = lookup_enum(cg, e->as.field.target->as.ident);
            if (en) {
                if (find_variant_idx(en, e->as.field.field) < 0) {
                    fl_error(e->file, e->line, e->col, "Enum '%s' has no variant '%s'", en->name, e->as.field.field);
                    cg->had_error = true; return false;
                }
                sb_printf(out, "_fl_e_%s_%s", en->name, e->as.field.field);
                *out_type = fl_type_named(TY_ENUM, en->name);
                return true;
            }
        }
        /* Handle ref-self raw struct directly with -> */
        if (e->as.field.target->kind == EXPR_IDENT) {
            VarSym *vs = lookup_var_mut(cg, e->as.field.target->as.ident);
            if (vs && vs->is_ref && vs->type->kind == TY_RAW_STRUCT) {
                vs->used = true;
                const StructDecl *st = lookup_struct(cg, vs->type->name);
                const FieldDecl *fd = lookup_field(st, e->as.field.field);
                if (!fd) {
                    fl_error(e->file, e->line, e->col, "Raw struct '%s' has no field '%s'", st->name, e->as.field.field);
                    cg->had_error = true; return false;
                }
                sb_printf(out, "(%s)->_fl_f_%s", vs->c_name, fd->name);
                *out_type = fl_type_clone(fd->type);
                return true;
            }
        }
        StrBuf tb = {0}; Type *tt = NULL;
        if (!gen_expr(cg, e->as.field.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
        size_t tidx = 0;
        bool is_tup_idx = is_tuple_index_field(e->as.field.field, &tidx);
        bool via_tptr = false;
        if (tt->kind == TY_TPTR &&
            (tt->elem->kind == TY_RAW_STRUCT || (is_tup_idx && tt->elem->kind == TY_TUPLE))) {
            char *ct = c_type_str(tt);
            StrBuf checked = {0};
            if (cg->freestanding) sb_printf(&checked, "(%s)", tb.data);
            else {
                cg->need_chk_ptr = true; cg->need_throw = true;
                sb_printf(&checked, "((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\"))", ct, tb.data);
            }
            free(ct); sb_free(&tb); tb = checked;
            Type *inner = fl_type_clone(tt->elem);
            fl_type_free(tt); tt = inner;
            via_tptr = true;
        }
        if (is_tup_idx) {
            if (tt->kind != TY_TUPLE) {
                char *ts = fl_type_to_str(tt);
                fl_error(e->file, e->line, e->col, "Cannot access tuple index .%lu on value of type %s", (unsigned long)tidx, ts);
                free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            if (tidx >= tt->param_count) {
                fl_error(e->file, e->line, e->col, "Tuple index .%lu out of bounds (tuple has %lu elements)",
                         (unsigned long)tidx, (unsigned long)tt->param_count);
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            sb_printf(out, "(%s)%s_fl_t_%lu", tb.data, via_tptr ? "->" : ".", (unsigned long)tidx);
            *out_type = fl_type_clone(tt->params[tidx]);
            fl_type_free(tt); sb_free(&tb);
            return true;
        }
        if (tt->kind != TY_STRUCT && tt->kind != TY_RAW_STRUCT) {
            char *ts = fl_type_to_str(tt);
            fl_error(e->file, e->line, e->col, "Cannot access field '%s' on value of type %s", e->as.field.field, ts);
            free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        const StructDecl *st = lookup_struct(cg, tt->name);
        const FieldDecl *fd = lookup_field(st, e->as.field.field);
        if (!fd) {
            fl_error(e->file, e->line, e->col, "%s '%s' has no field '%s'",
                     st->is_union ? "Raw union" : (st->is_raw ? "Raw struct" : "Struct"),
                     st->name, e->as.field.field);
            fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        if (tt->kind == TY_STRUCT && !cg->freestanding) {
            cg->need_chk_ptr = true; cg->need_throw = true;
            sb_printf(out, "((FlS_%s *)fl_chk_ptr((void *)(uintptr_t)(%s), \"null struct dereference\"))->_fl_f_%s",
                      st->name, tb.data, fd->name);
        } else {
            sb_printf(out, "(%s)%s_fl_f_%s", tb.data, (tt->kind == TY_RAW_STRUCT && !via_tptr) ? "." : "->", fd->name);
        }
        *out_type = fl_type_clone(fd->type);
        fl_type_free(tt); sb_free(&tb);
        return true;
    }

    case EXPR_IS: {
        if (fs_disallow(cg, e->file, e->line, e->col, "'is' type check is")) return false;
        Type *tt = fl_type_clone(e->as.is_expr.target_type);
        if (!resolve_type(cg, tt, e->file, e->line, e->col)) { fl_type_free(tt); return false; }
        if (tt->kind != TY_STRUCT) {
            char *ts = fl_type_to_str(tt);
            fl_error(e->file, e->line, e->col, "'is' target must be a heap struct type, got %s", ts);
            free(ts); fl_type_free(tt); cg->had_error = true; return false;
        }
        int tidx = find_struct_idx(cg, tt->name);
        StrBuf eb = {0}; Type *vt = NULL;
        if (!gen_expr(cg, e->as.is_expr.expr, &eb, &vt, false, NULL)) { fl_type_free(tt); sb_free(&eb); return false; }
        if (e->as.is_expr.expr->kind == EXPR_NULL) {
            sb_append(out, "false");
        } else if (vt->kind != TY_STRUCT) {
            char *vs = fl_type_to_str(vt);
            fl_error(e->file, e->line, e->col, "'is' left-hand operand must be a heap struct, got %s", vs);
            free(vs); fl_type_free(vt); fl_type_free(tt); sb_free(&eb); cg->had_error = true; return false;
        } else {
            int vidx = find_struct_idx(cg, vt->name);
            int vroot = struct_root_idx(cg, vidx);
            int troot = struct_root_idx(cg, tidx);
            if (vroot != troot) {
                sb_printf(out, "((void)(%s), false)", eb.data);
            } else if (struct_is_oop(cg, vroot)) {
                sb_printf(out, "_fl_isa_%s((const FlS_%s *)(%s), %uu)",
                          cg->structs[vroot].name, cg->structs[vroot].name, eb.data, (unsigned int)(tidx + 1));
            } else {
                sb_printf(out, "((%s) != NULL)", eb.data);
            }
        }
        sb_free(&eb); fl_type_free(vt); fl_type_free(tt);
        *out_type = fl_type_prim(TY_BOOL);
        return true;
    }

    case EXPR_METHOD_CALL: {
        /* v2.2 super.method(args) direct non-virtual base call */
        if (e->as.mcall.target->kind == EXPR_IDENT &&
            strcmp(e->as.mcall.target->as.ident, "super") == 0) {
            if (!cg->current_struct || !cg->current_struct->base_name) {
                fl_error(e->file, e->line, e->col, "'super' can only be used inside a method of a struct that extends another struct");
                cg->had_error = true; return false;
            }
            const StructDecl *base = lookup_struct(cg, cg->current_struct->base_name);
            const FuncDecl *bfn = lookup_method(base, e->as.mcall.method);
            if (!bfn) {
                fl_error(e->file, e->line, e->col, "Base struct '%s' has no method '%s'", base->name, e->as.mcall.method);
                cg->had_error = true; return false;
            }
            char *bname = fl_strdup_n(base->name, strlen(base->name));
            char *mname = fl_strdup_n(bfn->name, strlen(bfn->name));
            Type *ret = fl_type_clone(bfn->ret_type);
            size_t pc = bfn->param_count;
            Type **pts = pc > 0 ? (Type **)fl_calloc(pc, sizeof(Type *)) : NULL;
            for (size_t i = 0; i < pc; i++) pts[i] = fl_type_clone(bfn->params[i].type);
            if (ret->kind == TY_NONE && !allow_void) {
                fl_error(e->file, e->line, e->col, "Void method '%s.%s' does not return a value", bname, mname);
                free(bname); free(mname); fl_type_free(ret); for (size_t i = 0; i < pc; i++) fl_type_free(pts[i]); free(pts);
                cg->had_error = true; return false;
            }
            if (e->as.mcall.arg_count != pc) {
                fl_error(e->file, e->line, e->col, "Method '%s.%s' expects %lu argument(s), got %lu",
                         bname, mname, (unsigned long)pc, (unsigned long)e->as.mcall.arg_count);
                free(bname); free(mname); fl_type_free(ret); for (size_t i = 0; i < pc; i++) fl_type_free(pts[i]); free(pts);
                cg->had_error = true; return false;
            }
            sb_printf(out, "_fl_m_%s_%s((%s_%s *)_fl_v_self", bname, mname, base->is_raw ? "FlR" : "FlS", bname);
            for (size_t i = 0; i < pc; i++) {
                sb_append(out, ", ");
                StrBuf ab = {0}; Type *at = NULL;
                if (!gen_expr(cg, e->as.mcall.args[i], &ab, &at, false, pts[i])) {
                    sb_free(&ab); free(bname); free(mname); fl_type_free(ret); for (size_t k = 0; k < pc; k++) fl_type_free(pts[k]); free(pts);
                    return false;
                }
                if (!is_assignable_expr(pts[i], at, e->as.mcall.args[i])) {
                    error_type_mismatch(cg, e->as.mcall.args[i]->file, e->as.mcall.args[i]->line, e->as.mcall.args[i]->col,
                                        "super method argument mismatch", pts[i], at);
                    fl_type_free(at); sb_free(&ab); free(bname); free(mname); fl_type_free(ret); for (size_t k = 0; k < pc; k++) fl_type_free(pts[k]); free(pts);
                    return false;
                }
                emit_coerced_value(pts[i], at, &ab, out);
                fl_type_free(at); sb_free(&ab);
            }
            sb_append(out, ")");
            free(bname); free(mname);
            for (size_t i = 0; i < pc; i++) fl_type_free(pts[i]);
            free(pts);
            *out_type = ret;
            return true;
        }
        StrBuf tb = {0}; Type *tt = NULL;
        bool target_is_raw_ptr = false;
        /* Check if target is an lvalue raw struct so we pass pointer for self mutation */
        const Type *peek_mt = peek_lval_type(cg, e->as.mcall.target);
        if (peek_mt && peek_mt->kind == TY_RAW_STRUCT) {
            if (!gen_lvalue_ptr(cg, e->as.mcall.target, &tb, &tt, true, false)) { sb_free(&tb); return false; }
            target_is_raw_ptr = true;
        }
        if (!tt) {
            if (!gen_expr(cg, e->as.mcall.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
        }
        if (tt->kind == TY_TPTR && tt->elem->kind == TY_RAW_STRUCT) {
            char *ct = c_type_str(tt);
            StrBuf checked = {0};
            if (cg->freestanding) sb_printf(&checked, "(%s)", tb.data);
            else {
                cg->need_chk_ptr = true; cg->need_throw = true;
                sb_printf(&checked, "((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\"))", ct, tb.data);
            }
            free(ct); sb_free(&tb); tb = checked;
            Type *inner = fl_type_clone(tt->elem);
            fl_type_free(tt); tt = inner;
            target_is_raw_ptr = true;
        }
        if (tt->kind == TY_IFACE) {
            int ii = find_iface_idx(cg, tt->name);
            if (ii < 0) { fl_type_free(tt); sb_free(&tb); return false; }
            const FuncDecl *im = NULL;
            for (size_t k = 0; k < cg->prog->ifaces[ii].method_count; k++) {
                if (strcmp(cg->prog->ifaces[ii].methods[k].name, e->as.mcall.method) == 0) { im = &cg->prog->ifaces[ii].methods[k]; break; }
            }
            if (!im) {
                fl_error(e->file, e->line, e->col, "Interface '%s' has no method '%s'", tt->name, e->as.mcall.method);
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            if (im->ret_type->kind == TY_NONE && !allow_void) {
                fl_error(e->file, e->line, e->col, "Void interface method '%s.%s' does not return a value", tt->name, im->name);
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            if (e->as.mcall.arg_count != im->param_count) {
                fl_error(e->file, e->line, e->col, "Interface method '%s.%s' expects %lu argument(s), got %lu",
                         tt->name, im->name, (unsigned long)im->param_count, (unsigned long)e->as.mcall.arg_count);
                fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
            }
            cg->need_throw = true;
            sb_printf(out, "_fl_icall_%s_%s(%s", tt->name, im->name, tb.data);
            for (size_t i = 0; i < im->param_count; i++) {
                sb_append(out, ", ");
                StrBuf ab = {0}; Type *at = NULL;
                if (!gen_expr(cg, e->as.mcall.args[i], &ab, &at, false, im->params[i].type)) { sb_free(&ab); fl_type_free(tt); sb_free(&tb); return false; }
                if (!is_assignable_expr(im->params[i].type, at, e->as.mcall.args[i])) {
                    error_type_mismatch(cg, e->as.mcall.args[i]->file, e->as.mcall.args[i]->line, e->as.mcall.args[i]->col,
                                        "Interface method argument mismatch", im->params[i].type, at);
                    fl_type_free(at); sb_free(&ab); fl_type_free(tt); sb_free(&tb); return false;
                }
                emit_coerced_value(im->params[i].type, at, &ab, out);
                fl_type_free(at); sb_free(&ab);
            }
            sb_append(out, ")");
            *out_type = fl_type_clone(im->ret_type);
            fl_type_free(tt); sb_free(&tb);
            return true;
        }
        if (tt->kind != TY_STRUCT && tt->kind != TY_RAW_STRUCT) {
            char *ts = fl_type_to_str(tt);
            fl_error(e->file, e->line, e->col, "Cannot call method '%s' on value of type %s", e->as.mcall.method, ts);
            free(ts); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        const StructDecl *st = lookup_struct(cg, tt->name);
        const FuncDecl *fn = lookup_method(st, e->as.mcall.method);
        if (!fn) {
            /* Also allow calling a function-pointer field: dev.on_irq(code) */
            const FieldDecl *fd = lookup_field(st, e->as.mcall.method);
            if (fd && fd->type->kind == TY_FN) {
                Type *ft = fl_type_clone(fd->type);
                bool st_is_raw = st->is_raw;
                char *st_name = fl_strdup_n(st->name, strlen(st->name));
                char *fd_name = fl_strdup_n(fd->name, strlen(fd->name));
                if (ft->elem->kind == TY_NONE && !allow_void) {
                    fl_error(e->file, e->line, e->col, "Void callback '%s.%s' does not return a value", st_name, fd_name);
                    free(st_name); free(fd_name); fl_type_free(ft); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
                }
                if (e->as.mcall.arg_count != ft->param_count) {
                    fl_error(e->file, e->line, e->col, "Callback '%s.%s' expects %lu argument(s), got %lu",
                             st_name, fd_name, (unsigned long)ft->param_count, (unsigned long)e->as.mcall.arg_count);
                    free(st_name); free(fd_name); fl_type_free(ft); fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
                }
                int fti = register_fntype(cg, ft);
                const char *acc = (st_is_raw && !target_is_raw_ptr) ? "." : "->";
                if (cg->freestanding) {
                    sb_printf(out, "((%s)%s_fl_f_%s)(", tb.data, acc, fd_name);
                } else {
                    cg->fntypes[fti].need_chk = true; cg->need_throw = true;
                    sb_printf(out, "fl_chk_%s((%s)%s_fl_f_%s)(", cg->fntypes[fti].key, tb.data, acc, fd_name);
                }
                free(st_name); free(fd_name);
                for (size_t i = 0; i < e->as.mcall.arg_count; i++) {
                    if (i > 0) sb_append(out, ", ");
                    StrBuf ab = {0}; Type *at = NULL;
                    if (!gen_expr(cg, e->as.mcall.args[i], &ab, &at, false, ft->params[i])) {
                        sb_free(&ab); fl_type_free(ft); fl_type_free(tt); sb_free(&tb); return false;
                    }
                    if (!is_assignable_expr(ft->params[i], at, e->as.mcall.args[i])) {
                        error_type_mismatch(cg, e->as.mcall.args[i]->file, e->as.mcall.args[i]->line,
                                            e->as.mcall.args[i]->col, "Callback argument mismatch", ft->params[i], at);
                        fl_type_free(at); fl_type_free(ft); fl_type_free(tt); sb_free(&ab); sb_free(&tb); return false;
                    }
                    emit_coerced_value(ft->params[i], at, &ab, out);
                    fl_type_free(at); sb_free(&ab);
                }
                sb_append(out, ")");
                *out_type = fl_type_clone(ft->elem);
                fl_type_free(ft); fl_type_free(tt); sb_free(&tb);
                return true;
            }
            fl_error(e->file, e->line, e->col, "Struct '%s' has no method '%s'", st->name, e->as.mcall.method);
            fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
        }
        bool st_is_raw = st->is_raw;
        char *st_name = fl_strdup_n(st->name, strlen(st->name));
        char *fn_name = fl_strdup_n(fn->name, strlen(fn->name));
        Type *fn_ret = fl_type_clone(fn->ret_type);
        size_t fn_pcount = fn->param_count;
        Type **fn_ptypes = fn_pcount > 0 ? (Type **)fl_calloc(fn_pcount, sizeof(Type *)) : NULL;
        for (size_t i = 0; i < fn_pcount; i++) fn_ptypes[i] = fl_type_clone(fn->params[i].type);

        if (fn_ret->kind == TY_NONE && !allow_void) {
            fl_error(e->file, e->line, e->col, "Void method '%s.%s' does not return a value", st_name, fn_name);
            goto mcall_fail;
        }
        if (e->as.mcall.arg_count != fn_pcount) {
            fl_error(e->file, e->line, e->col, "Method '%s.%s' expects %lu argument(s), got %lu",
                     st_name, fn_name, (unsigned long)fn_pcount, (unsigned long)e->as.mcall.arg_count);
            goto mcall_fail;
        }

        int mc_sidx = find_struct_idx(cg, st_name);
        int mc_ridx = (!st_is_raw && struct_is_oop(cg, mc_sidx)) ? struct_root_idx(cg, mc_sidx) : -1;
        bool use_vcall = (mc_ridx >= 0 && !cg->freestanding && find_method_idx(&cg->structs[mc_ridx], fn_name) >= 0);
        if (use_vcall) {
            const char *rname = cg->structs[mc_ridx].name;
            cg->need_throw = true;
            sb_printf(out, "_fl_vcall_%s_%s((FlS_%s *)(%s)", rname, fn_name, rname, tb.data);
        } else if (st_is_raw && !target_is_raw_ptr) {
            sb_printf(out, "_fl_m_%s_%s(&((FlR_%s[]){ %s }[0])", st_name, fn_name, st_name, tb.data);
        } else if (st_is_raw && (cg->func_has_try || cg->td_depth > 0)) {
            sb_printf(out, "_fl_m_%s_%s((FlR_%s *)(uintptr_t)(%s)", st_name, fn_name, st_name, tb.data);
        } else if (!st_is_raw && !cg->freestanding) {
            cg->need_chk_ptr = true; cg->need_throw = true;
            sb_printf(out, "_fl_m_%s_%s((FlS_%s *)fl_chk_ptr((void *)(uintptr_t)(%s), \"null struct dereference\")",
                      st_name, fn_name, st_name, tb.data);
        } else {
            sb_printf(out, "_fl_m_%s_%s(%s", st_name, fn_name, tb.data);
        }
        for (size_t i = 0; i < e->as.mcall.arg_count; i++) {
            sb_append(out, ", ");
            StrBuf ab = {0}; Type *at = NULL;
            if (!gen_expr(cg, e->as.mcall.args[i], &ab, &at, false, fn_ptypes[i])) {
                sb_free(&ab); goto mcall_fail;
            }
            if (!is_assignable_expr(fn_ptypes[i], at, e->as.mcall.args[i])) {
                char *es = fl_type_to_str(fn_ptypes[i]), *as = fl_type_to_str(at);
                fl_error(e->as.mcall.args[i]->file, e->as.mcall.args[i]->line, e->as.mcall.args[i]->col,
                         "Argument %lu of '%s.%s' expects %s, got %s", (unsigned long)(i + 1), st_name, fn_name, es, as);
                free(es); free(as); fl_type_free(at); sb_free(&ab); goto mcall_fail;
            }
            emit_coerced_value(fn_ptypes[i], at, &ab, out);
            fl_type_free(at); sb_free(&ab);
        }
        sb_append(out, ")");
        *out_type = fn_ret;
        free(st_name); free(fn_name);
        for (size_t i = 0; i < fn_pcount; i++) fl_type_free(fn_ptypes[i]);
        free(fn_ptypes);
        fl_type_free(tt); sb_free(&tb);
        return true;
    mcall_fail:
        cg->had_error = true;
        free(st_name); free(fn_name); fl_type_free(fn_ret);
        for (size_t i = 0; i < fn_pcount; i++) fl_type_free(fn_ptypes[i]);
        free(fn_ptypes);
        fl_type_free(tt); sb_free(&tb);
        return false;
    }

    case EXPR_UNARY: {
        StrBuf opnd = {0}; Type *ot = NULL;
        if (!gen_expr(cg, e->as.unary.operand, &opnd, &ot, false, NULL)) { sb_free(&opnd); return false; }
        if (e->as.unary.op == TOK_STAR) {
            if (ot->kind != TY_TPTR) {
                char *os = fl_type_to_str(ot);
                fl_error(e->file, e->line, e->col, "Cannot dereference value of type %s", os);
                free(os); fl_type_free(ot); sb_free(&opnd); cg->had_error = true; return false;
            }
            if (cg->freestanding) {
                sb_printf(out, "(*(%s))", opnd.data);
            } else {
                char *ct = c_type_str(ot);
                cg->need_chk_ptr = true; cg->need_throw = true;
                sb_printf(out, "(*((%s)fl_chk_ptr((void *)(uintptr_t)(%s), \"null pointer dereference\")))", ct, opnd.data);
                free(ct);
            }
            *out_type = fl_type_clone(ot->elem);
            fl_type_free(ot);
        } else if (e->as.unary.op == TOK_MINUS) {
            if (!is_numeric(ot)) {
                char *os = fl_type_to_str(ot);
                fl_error(e->file, e->line, e->col, "Unary '-' requires numeric type, got %s", os);
                free(os); fl_type_free(ot); sb_free(&opnd); cg->had_error = true; return false;
            }
            if (is_int_type(ot) && ot->kind != TY_INT && ot->kind != TY_U64)
                sb_printf(out, "((%s)(-(%s)))", c_int_kind_str(ot->kind), opnd.data);
            else sb_printf(out, "(-(%s))", opnd.data);
            *out_type = ot;
        } else if (e->as.unary.op == TOK_TILDE) {
            if (!is_int_type(ot)) {
                char *os = fl_type_to_str(ot);
                fl_error(e->file, e->line, e->col, "Bitwise '~' requires an integer type, got %s", os);
                free(os); fl_type_free(ot); sb_free(&opnd); cg->had_error = true; return false;
            }
            sb_printf(out, "((%s)(~((%s)(%s))))", c_int_kind_str(ot->kind), c_int_kind_str(ot->kind), opnd.data);
            *out_type = ot;
        } else if (e->as.unary.op == TOK_KW_NOT) {
            if (ot->kind != TY_BOOL) {
                char *os = fl_type_to_str(ot);
                fl_error(e->file, e->line, e->col, "Operator 'not' requires bool, got %s", os);
                free(os); fl_type_free(ot); sb_free(&opnd); cg->had_error = true; return false;
            }
            sb_printf(out, "(!(%s))", opnd.data);
            *out_type = ot;
        }
        sb_free(&opnd);
        return true;
    }

    case EXPR_BINARY: {
        StrBuf lhs = {0}, rhs = {0}; Type *lt = NULL, *rt = NULL;
        if (!gen_expr(cg, e->as.binary.left, &lhs, &lt, false, NULL) ||
            !gen_expr(cg, e->as.binary.right, &rhs, &rt, false, NULL)) {
            fl_type_free(lt); fl_type_free(rt); sb_free(&lhs); sb_free(&rhs); return false;
        }
        bool ok = gen_bin_op_typed(cg, e->file, e->line, e->col, e->as.binary.op,
                                   e->as.binary.left, &lhs, lt,
                                   e->as.binary.right, &rhs, rt, out, out_type);
        fl_type_free(lt); fl_type_free(rt); sb_free(&lhs); sb_free(&rhs);
        return ok;
    }

    case EXPR_CALL_EXPR: {
        StrBuf cb = {0}; Type *ct = NULL;
        if (!gen_expr(cg, e->as.call_expr.callee, &cb, &ct, false, NULL)) { sb_free(&cb); return false; }
        if (ct->kind != TY_FN) {
            char *cs = fl_type_to_str(ct);
            fl_error(e->file, e->line, e->col, "Value of type %s is not callable", cs);
            free(cs); fl_type_free(ct); sb_free(&cb); cg->had_error = true; return false;
        }
        if (ct->elem->kind == TY_NONE && !allow_void) {
            fl_error(e->file, e->line, e->col, "Void function call does not return a value");
            fl_type_free(ct); sb_free(&cb); cg->had_error = true; return false;
        }
        if (e->as.call_expr.arg_count != ct->param_count) {
            fl_error(e->file, e->line, e->col, "Function value expects %lu argument(s), got %lu",
                     (unsigned long)ct->param_count, (unsigned long)e->as.call_expr.arg_count);
            fl_type_free(ct); sb_free(&cb); cg->had_error = true; return false;
        }
        int fti = register_fntype(cg, ct);
        if (cg->freestanding) sb_printf(out, "(%s)(", cb.data);
        else {
            cg->fntypes[fti].need_chk = true; cg->need_throw = true;
            sb_printf(out, "fl_chk_%s(%s)(", cg->fntypes[fti].key, cb.data);
        }
        for (size_t i = 0; i < e->as.call_expr.arg_count; i++) {
            if (i > 0) sb_append(out, ", ");
            StrBuf ab = {0}; Type *at = NULL;
            if (!gen_expr(cg, e->as.call_expr.args[i], &ab, &at, false, ct->params[i])) {
                sb_free(&ab); fl_type_free(ct); sb_free(&cb); return false;
            }
            if (!is_assignable_expr(ct->params[i], at, e->as.call_expr.args[i])) {
                error_type_mismatch(cg, e->as.call_expr.args[i]->file, e->as.call_expr.args[i]->line,
                                    e->as.call_expr.args[i]->col, "Argument type mismatch", ct->params[i], at);
                fl_type_free(at); fl_type_free(ct); sb_free(&ab); sb_free(&cb); return false;
            }
            emit_coerced_value(ct->params[i], at, &ab, out);
            fl_type_free(at); sb_free(&ab);
        }
        sb_append(out, ")");
        *out_type = fl_type_clone(ct->elem);
        fl_type_free(ct); sb_free(&cb);
        return true;
    }

    case EXPR_CALL: {
        const char *cname = e->as.call.name;
        VarSym *vs = lookup_var_mut(cg, cname);
        int gi = vs ? -1 : find_global_idx(cg, cname);
        int ci = (vs || gi >= 0) ? -1 : find_const_idx(cg, cname);
        if (vs && !(e->as.call.type_arg_count > 0)) vs->used = true;

        /* Disambiguate arr[i](args) parsed speculatively as EXPR_CALL with type_args */
        if (e->as.call.type_arg_count > 0 && (vs || gi >= 0 || ci >= 0)) {
            if (e->as.call.type_arg_count == 1 &&
                e->as.call.type_args[0]->kind == TY_STRUCT &&
                e->as.call.type_args[0]->type_arg_count == 0) {
                Expr id_arr = {0}, id_idx = {0}, idx_e = {0}, call_e = {0};
                id_arr.kind = EXPR_IDENT; id_arr.file = e->file; id_arr.line = e->line; id_arr.col = e->col;
                id_arr.as.ident = e->as.call.name;
                id_idx.kind = EXPR_IDENT; id_idx.file = e->file; id_idx.line = e->line; id_idx.col = e->col;
                id_idx.as.ident = e->as.call.type_args[0]->name;
                idx_e.kind = EXPR_INDEX; idx_e.file = e->file; idx_e.line = e->line; idx_e.col = e->col;
                idx_e.as.index.target = &id_arr; idx_e.as.index.index = &id_idx;
                call_e.kind = EXPR_CALL_EXPR; call_e.file = e->file; call_e.line = e->line; call_e.col = e->col;
                call_e.as.call_expr.callee = &idx_e;
                call_e.as.call_expr.args = e->as.call.args;
                call_e.as.call_expr.arg_count = e->as.call.arg_count;
                return gen_expr(cg, &call_e, out, out_type, allow_void, expected_type);
            }
            fl_error(e->file, e->line, e->col, "Variable '%s' does not take type arguments", cname);
            cg->had_error = true; return false;
        }

        if (e->as.call.type_arg_count == 0 && is_builtin_name(cname)) {
            return gen_builtin_call(cg, e, out, out_type, allow_void);
        }

        /* Indirect call via local, global, or const function pointer */
        if (vs || gi >= 0 || ci >= 0) {
            Type *ft = fl_type_clone(vs ? vs->type : (gi >= 0 ? cg->prog->globals[gi].ann_type : cg->const_vals[ci].type));
            if (ft->kind != TY_FN) {
                char *ts = fl_type_to_str(ft);
                fl_error(e->file, e->line, e->col, "Variable '%s' of type %s is not callable", cname, ts);
                free(ts); fl_type_free(ft); cg->had_error = true; return false;
            }
            if (ft->elem->kind == TY_NONE && !allow_void) {
                fl_error(e->file, e->line, e->col, "Void function pointer '%s' does not return a value", cname);
                fl_type_free(ft); cg->had_error = true; return false;
            }
            if (e->as.call.arg_count != ft->param_count) {
                fl_error(e->file, e->line, e->col, "Function pointer '%s' expects %lu argument(s), got %lu",
                         cname, (unsigned long)ft->param_count, (unsigned long)e->as.call.arg_count);
                fl_type_free(ft); cg->had_error = true; return false;
            }
            int fti = register_fntype(cg, ft);
            StrBuf cb = {0};
            if (vs) sb_append(&cb, vs->c_name);
            else if (gi >= 0) emit_global_cname(&cg->prog->globals[gi], &cb);
            else sb_printf(&cb, "_fl_c_%s", cg->prog->consts[ci].name);
            if (cg->freestanding) sb_printf(out, "(%s)(", cb.data);
            else {
                cg->fntypes[fti].need_chk = true; cg->need_throw = true;
                sb_printf(out, "fl_chk_%s(%s)(", cg->fntypes[fti].key, cb.data);
            }
            sb_free(&cb);
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                if (i > 0) sb_append(out, ", ");
                StrBuf ab = {0};
                if (!gen_typed_arg(cg, e, i, ft->params[i], &ab, NULL, cname)) { sb_free(&ab); fl_type_free(ft); return false; }
                sb_append_n(out, ab.data, ab.len); sb_free(&ab);
            }
            sb_append(out, ")");
            *out_type = fl_type_clone(ft->elem);
            fl_type_free(ft);
            return true;
        }

        /* Generic struct constructor: Pair[int, u8](10, 2) or inferred Pair(10, 2) */
        int gsi = find_gen_struct_idx(cg, cname);
        int sidx = -1;
        if (gsi >= 0) {
            const StructDecl *tmpl = cg->gen_structs[gsi];
            if (tmpl->is_union) {
                fl_error(e->file, e->line, e->col,
                         "Cannot construct raw union '%s' with positional arguments; declare a variable and assign a field", tmpl->name);
                cg->had_error = true; return false;
            }
            if (!tmpl->is_raw && fs_disallow(cg, e->file, e->line, e->col, "Heap structs are")) return false;
            if (e->as.call.arg_count != tmpl->field_count) {
                fl_error(e->file, e->line, e->col, "Struct '%s' constructor expects %lu argument(s), got %lu",
                         tmpl->name, (unsigned long)tmpl->field_count, (unsigned long)e->as.call.arg_count);
                cg->had_error = true; return false;
            }
            if (e->as.call.type_arg_count > 0) {
                if (e->as.call.type_arg_count != tmpl->type_param_count) {
                    fl_error(e->file, e->line, e->col, "Generic struct '%s' expects %lu type argument(s), got %lu",
                             tmpl->name, (unsigned long)tmpl->type_param_count, (unsigned long)e->as.call.type_arg_count);
                    cg->had_error = true; return false;
                }
                Type **targs = (Type **)fl_calloc(e->as.call.type_arg_count, sizeof(Type *));
                for (size_t i = 0; i < e->as.call.type_arg_count; i++) {
                    targs[i] = fl_type_clone(e->as.call.type_args[i]);
                    if (!resolve_type(cg, targs[i], e->file, e->line, e->col)) {
                        for (size_t j = 0; j <= i; j++) fl_type_free(targs[j]);
                        free(targs); return false;
                    }
                    if (targs[i]->kind == TY_NONE) {
                        fl_error(e->file, e->line, e->col, "Generic type argument cannot be void");
                        for (size_t j = 0; j <= i; j++) fl_type_free(targs[j]);
                        free(targs); cg->had_error = true; return false;
                    }
                }
                sidx = instantiate_struct(cg, gsi, targs, e->file, e->line, e->col);
                for (size_t i = 0; i < e->as.call.type_arg_count; i++) fl_type_free(targs[i]);
                free(targs);
                if (sidx < 0) return false;
            } else {
                size_t argc = e->as.call.arg_count;
                size_t tpc = tmpl->type_param_count;
                StrBuf *abufs = argc > 0 ? (StrBuf *)fl_calloc(argc, sizeof(StrBuf)) : NULL;
                Type **atypes = argc > 0 ? (Type **)fl_calloc(argc, sizeof(Type *)) : NULL;
                bool *deferred = argc > 0 ? (bool *)fl_calloc(argc, sizeof(bool)) : NULL;
                Type **inf = (Type **)fl_calloc(tpc, sizeof(Type *));
                bool *from_lit = (bool *)fl_calloc(tpc, sizeof(bool));
                uint64_t *lval = (uint64_t *)fl_calloc(tpc, sizeof(uint64_t));
                bool *lneg = (bool *)fl_calloc(tpc, sizeof(bool));
                bool ok = true;
                for (size_t i = 0; i < argc; i++) {
                    if (e->as.call.args[i]->kind == EXPR_LIST && e->as.call.args[i]->as.list.item_count == 0) {
                        deferred[i] = true; continue;
                    }
                    if (!gen_expr(cg, e->as.call.args[i], &abufs[i], &atypes[i], false, NULL)) { ok = false; break; }
                    if (!unify_type_pattern(cg, tmpl->fields[i].type, atypes[i], tmpl->type_params, tpc,
                                            inf, from_lit, lval, lneg, e->as.call.args[i], tmpl->name,
                                            e->file, e->line, e->col)) { ok = false; break; }
                }
                if (ok) {
                    for (size_t i = 0; i < tpc; i++) {
                        if (!inf[i]) {
                            fl_error(e->file, e->line, e->col,
                                     "Cannot infer type parameter '%s' for '%s'; specify explicit type arguments like %s[...](...)",
                                     tmpl->type_params[i], tmpl->name, tmpl->name);
                            cg->had_error = true; ok = false; break;
                        }
                    }
                }
                if (ok) {
                    sidx = instantiate_struct(cg, gsi, inf, e->file, e->line, e->col);
                    if (sidx < 0) ok = false;
                }
                if (ok) {
                    bool st_is_raw = cg->structs[sidx].is_raw;
                    char *st_name = fl_strdup_n(cg->structs[sidx].name, strlen(cg->structs[sidx].name));
                    Type **ftypes = argc > 0 ? (Type **)fl_calloc(argc, sizeof(Type *)) : NULL;
                    char **fnames = argc > 0 ? (char **)fl_calloc(argc, sizeof(char *)) : NULL;
                    for (size_t i = 0; i < argc; i++) {
                        ftypes[i] = fl_type_clone(cg->structs[sidx].fields[i].type);
                        fnames[i] = fl_strdup_n(cg->structs[sidx].fields[i].name, strlen(cg->structs[sidx].fields[i].name));
                    }
                    if (!st_is_raw) cg->struct_need_cons[sidx] = true;
                    if (st_is_raw) sb_printf(out, "((FlR_%s){", st_name);
                    else sb_printf(out, "fl_scons_%s(", st_name);
                    for (size_t i = 0; i < argc; i++) {
                        if (deferred[i]) {
                            if (!gen_expr(cg, e->as.call.args[i], &abufs[i], &atypes[i], false, ftypes[i])) { ok = false; break; }
                        }
                        if (!is_assignable_expr(ftypes[i], atypes[i], e->as.call.args[i])) {
                            error_type_mismatch(cg, e->as.call.args[i]->file, e->as.call.args[i]->line,
                                                e->as.call.args[i]->col,
                                                st_is_raw ? "Raw struct field mismatch" : "Struct field mismatch",
                                                ftypes[i], atypes[i]);
                            ok = false; break;
                        }
                        if (i > 0) sb_append(out, ", ");
                        if (st_is_raw) sb_printf(out, "._fl_f_%s = ", fnames[i]);
                        emit_coerced_value(ftypes[i], atypes[i], &abufs[i], out);
                    }
                    sb_append(out, st_is_raw ? "})" : ")");
                    if (ok) *out_type = fl_type_named(st_is_raw ? TY_RAW_STRUCT : TY_STRUCT, st_name);
                    free(st_name);
                    for (size_t i = 0; i < argc; i++) { fl_type_free(ftypes[i]); free(fnames[i]); }
                    free(ftypes); free(fnames);
                }
                for (size_t i = 0; i < argc; i++) { sb_free(&abufs[i]); fl_type_free(atypes[i]); }
                free(abufs); free(atypes); free(deferred);
                for (size_t i = 0; i < tpc; i++) fl_type_free(inf[i]);
                free(inf); free(from_lit); free(lval); free(lneg);
                return ok;
            }
        }

        /* Generic function call: clamp[int](15, 0, 10) or inferred clamp(15, 0, 10) */
        int gfi = (sidx < 0) ? find_gen_func_idx(cg, cname) : -1;
        if (gfi >= 0) {
            const FuncDecl *tmpl = cg->gen_funcs[gfi];
            if (e->as.call.arg_count != tmpl->param_count) {
                fl_error(e->file, e->line, e->col, "Function '%s' expects %lu argument(s), got %lu",
                         tmpl->name, (unsigned long)tmpl->param_count, (unsigned long)e->as.call.arg_count);
                cg->had_error = true; return false;
            }
            if (e->as.call.type_arg_count > 0) {
                if (e->as.call.type_arg_count != tmpl->type_param_count) {
                    fl_error(e->file, e->line, e->col, "Generic function '%s' expects %lu type argument(s), got %lu",
                             tmpl->name, (unsigned long)tmpl->type_param_count, (unsigned long)e->as.call.type_arg_count);
                    cg->had_error = true; return false;
                }
                Type **targs = (Type **)fl_calloc(e->as.call.type_arg_count, sizeof(Type *));
                for (size_t i = 0; i < e->as.call.type_arg_count; i++) {
                    targs[i] = fl_type_clone(e->as.call.type_args[i]);
                    if (!resolve_type(cg, targs[i], e->file, e->line, e->col)) {
                        for (size_t j = 0; j <= i; j++) fl_type_free(targs[j]);
                        free(targs); return false;
                    }
                    if (targs[i]->kind == TY_NONE) {
                        fl_error(e->file, e->line, e->col, "Generic type argument cannot be void");
                        for (size_t j = 0; j <= i; j++) fl_type_free(targs[j]);
                        free(targs); cg->had_error = true; return false;
                    }
                }
                int fidx = instantiate_func(cg, gfi, targs, e->file, e->line, e->col);
                for (size_t i = 0; i < e->as.call.type_arg_count; i++) fl_type_free(targs[i]);
                free(targs);
                if (fidx < 0) return false;
                Type *ret_t = fl_type_clone(cg->funcs[fidx].ret_type);
                size_t pcount = cg->funcs[fidx].param_count;
                Type **ptypes = pcount > 0 ? (Type **)fl_calloc(pcount, sizeof(Type *)) : NULL;
                for (size_t i = 0; i < pcount; i++) ptypes[i] = fl_type_clone(cg->funcs[fidx].params[i].type);
                if (ret_t->kind == TY_NONE && !allow_void) {
                    fl_error(e->file, e->line, e->col, "Void function '%s' does not return a value", tmpl->name);
                    fl_type_free(ret_t);
                    for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
                    free(ptypes); cg->had_error = true; return false;
                }
                emit_func_cname(cg, &cg->funcs[fidx], out);
                sb_append_char(out, '(');
                bool ok = true;
                for (size_t i = 0; i < e->as.call.arg_count; i++) {
                    if (i > 0) sb_append(out, ", ");
                    StrBuf ab = {0};
                    if (!gen_typed_arg(cg, e, i, ptypes[i], &ab, NULL, tmpl->name)) { sb_free(&ab); ok = false; break; }
                    sb_append_n(out, ab.data, ab.len); sb_free(&ab);
                }
                sb_append(out, ")");
                for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
                free(ptypes);
                if (!ok) { fl_type_free(ret_t); return false; }
                *out_type = ret_t;
                return true;
            }
            /* Type inference for generic function call */
            size_t argc = e->as.call.arg_count;
            size_t tpc = tmpl->type_param_count;
            StrBuf *abufs = argc > 0 ? (StrBuf *)fl_calloc(argc, sizeof(StrBuf)) : NULL;
            Type **atypes = argc > 0 ? (Type **)fl_calloc(argc, sizeof(Type *)) : NULL;
            bool *deferred = argc > 0 ? (bool *)fl_calloc(argc, sizeof(bool)) : NULL;
            Type **inf = (Type **)fl_calloc(tpc, sizeof(Type *));
            bool *from_lit = (bool *)fl_calloc(tpc, sizeof(bool));
            uint64_t *lval = (uint64_t *)fl_calloc(tpc, sizeof(uint64_t));
            bool *lneg = (bool *)fl_calloc(tpc, sizeof(bool));
            bool ok = true;
            for (size_t i = 0; i < argc; i++) {
                if (e->as.call.args[i]->kind == EXPR_LIST && e->as.call.args[i]->as.list.item_count == 0) {
                    deferred[i] = true; continue;
                }
                if (!gen_expr(cg, e->as.call.args[i], &abufs[i], &atypes[i], false, NULL)) { ok = false; break; }
                if (!unify_type_pattern(cg, tmpl->params[i].type, atypes[i], tmpl->type_params, tpc,
                                        inf, from_lit, lval, lneg, e->as.call.args[i], tmpl->name,
                                        e->file, e->line, e->col)) { ok = false; break; }
            }
            if (ok) {
                for (size_t i = 0; i < tpc; i++) {
                    if (!inf[i]) {
                        fl_error(e->file, e->line, e->col,
                                 "Cannot infer type parameter '%s' for '%s'; specify explicit type arguments like %s[...](...)",
                                 tmpl->type_params[i], tmpl->name, tmpl->name);
                        cg->had_error = true; ok = false; break;
                    }
                }
            }
            int fidx = -1;
            if (ok) {
                fidx = instantiate_func(cg, gfi, inf, e->file, e->line, e->col);
                if (fidx < 0) ok = false;
            }
            if (ok) {
                Type *ret_t = fl_type_clone(cg->funcs[fidx].ret_type);
                size_t pcount = cg->funcs[fidx].param_count;
                Type **ptypes = pcount > 0 ? (Type **)fl_calloc(pcount, sizeof(Type *)) : NULL;
                for (size_t i = 0; i < pcount; i++) ptypes[i] = fl_type_clone(cg->funcs[fidx].params[i].type);
                if (ret_t->kind == TY_NONE && !allow_void) {
                    fl_error(e->file, e->line, e->col, "Void function '%s' does not return a value", tmpl->name);
                    cg->had_error = true; ok = false;
                } else {
                    emit_func_cname(cg, &cg->funcs[fidx], out);
                    sb_append_char(out, '(');
                    for (size_t i = 0; i < argc; i++) {
                        if (deferred[i]) {
                            if (!gen_expr(cg, e->as.call.args[i], &abufs[i], &atypes[i], false, ptypes[i])) { ok = false; break; }
                        }
                        if (!is_assignable_expr(ptypes[i], atypes[i], e->as.call.args[i])) {
                            char *es = fl_type_to_str(ptypes[i]), *as = fl_type_to_str(atypes[i]);
                            fl_error(e->as.call.args[i]->file, e->as.call.args[i]->line, e->as.call.args[i]->col,
                                     "Argument %lu of '%s' expects %s, got %s", (unsigned long)(i + 1), tmpl->name, es, as);
                            free(es); free(as); cg->had_error = true; ok = false; break;
                        }
                        if (i > 0) sb_append(out, ", ");
                        emit_coerced_value(ptypes[i], atypes[i], &abufs[i], out);
                    }
                    sb_append(out, ")");
                }
                for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
                free(ptypes);
                if (ok) *out_type = ret_t;
                else fl_type_free(ret_t);
            }
            for (size_t i = 0; i < argc; i++) { sb_free(&abufs[i]); fl_type_free(atypes[i]); }
            free(abufs); free(atypes); free(deferred);
            for (size_t i = 0; i < tpc; i++) fl_type_free(inf[i]);
            free(inf); free(from_lit); free(lval); free(lneg);
            return ok;
        }

        if (e->as.call.type_arg_count > 0 && sidx < 0) {
            if (is_outer_local(cg, cname)) {
                fl_error(e->file, e->line, e->col, "Lambda cannot capture outer local variable '%s'", cname);
            } else {
                fl_error(e->file, e->line, e->col, "'%s' is not a generic function or struct", cname);
            }
            cg->had_error = true; return false;
        }

        int exi = (sidx < 0) ? find_extern_idx(cg, cname) : -1;
        if (exi >= 0) {
            const ExternDecl *ex = &cg->prog->externs[exi];
            if (ex->ret_type->kind == TY_NONE && !allow_void) {
                fl_error(e->file, e->line, e->col, "Void extern function '%s' does not return a value", ex->name);
                cg->had_error = true; return false;
            }
            if (e->as.call.arg_count != ex->param_count) {
                fl_error(e->file, e->line, e->col, "Extern function '%s' expects %lu argument(s), got %lu",
                         ex->name, (unsigned long)ex->param_count, (unsigned long)e->as.call.arg_count);
                cg->had_error = true; return false;
            }
            bool wrap_str_ret = (!cg->freestanding && ex->ret_type->kind == TY_STR);
            if (wrap_str_ret) sb_append(out, "fl_str_wrap(");
            emit_extern_cname(ex, out);
            sb_append_char(out, '(');
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                if (i > 0) sb_append(out, ", ");
                StrBuf ab = {0};
                if (!gen_typed_arg(cg, e, i, ex->params[i].type, &ab, NULL, ex->name)) { sb_free(&ab); return false; }
                if (!cg->freestanding && ex->params[i].type->kind == TY_STR)
                    sb_printf(out, "(%s).data", ab.data);
                else
                    sb_append_n(out, ab.data, ab.len);
                sb_free(&ab);
            }
            sb_append(out, ")");
            if (wrap_str_ret) sb_append(out, ")");
            *out_type = fl_type_clone(ex->ret_type);
            return true;
        }

        if (sidx < 0) sidx = find_struct_idx(cg, cname);
        if (sidx < 0) {
            int aidx = find_alias_idx(cg, cname);
            if (aidx >= 0 && cg->alias_resolved[aidx]) {
                const Type *at = cg->prog->aliases[aidx].target;
                if (at->kind == TY_STRUCT || at->kind == TY_RAW_STRUCT) sidx = find_struct_idx(cg, at->name);
            }
        }
        if (sidx >= 0) {
            bool st_is_raw = cg->structs[sidx].is_raw;
            bool st_is_union = cg->structs[sidx].is_union;
            size_t fcount = cg->structs[sidx].field_count;
            char *st_name = fl_strdup_n(cg->structs[sidx].name, strlen(cg->structs[sidx].name));
            if (st_is_union) {
                fl_error(e->file, e->line, e->col,
                         "Cannot construct raw union '%s' with positional arguments; declare a variable and assign a field", st_name);
                free(st_name); cg->had_error = true; return false;
            }
            if (!st_is_raw && fs_disallow(cg, e->file, e->line, e->col, "Heap structs are")) {
                free(st_name); return false;
            }
            if (e->as.call.arg_count != fcount) {
                fl_error(e->file, e->line, e->col, "Struct '%s' constructor expects %lu argument(s), got %lu",
                         st_name, (unsigned long)fcount, (unsigned long)e->as.call.arg_count);
                free(st_name); cg->had_error = true; return false;
            }
            Type **ftypes = fcount > 0 ? (Type **)fl_calloc(fcount, sizeof(Type *)) : NULL;
            char **fnames = fcount > 0 ? (char **)fl_calloc(fcount, sizeof(char *)) : NULL;
            for (size_t i = 0; i < fcount; i++) {
                ftypes[i] = fl_type_clone(cg->structs[sidx].fields[i].type);
                fnames[i] = fl_strdup_n(cg->structs[sidx].fields[i].name, strlen(cg->structs[sidx].fields[i].name));
            }
            if (!st_is_raw) cg->struct_need_cons[sidx] = true;
            if (st_is_raw) sb_printf(out, "((FlR_%s){", st_name);
            else sb_printf(out, "fl_scons_%s(", st_name);
            bool ok = true;
            for (size_t i = 0; i < e->as.call.arg_count; i++) {
                if (i > 0) sb_append(out, ", ");
                StrBuf ab = {0}; Type *at = NULL;
                if (!gen_expr(cg, e->as.call.args[i], &ab, &at, false, ftypes[i])) { sb_free(&ab); ok = false; break; }
                if (!is_assignable_expr(ftypes[i], at, e->as.call.args[i])) {
                    error_type_mismatch(cg, e->as.call.args[i]->file, e->as.call.args[i]->line,
                                        e->as.call.args[i]->col,
                                        st_is_raw ? "Raw struct field mismatch" : "Struct field mismatch",
                                        ftypes[i], at);
                    fl_type_free(at); sb_free(&ab); ok = false; break;
                }
                if (st_is_raw) sb_printf(out, "._fl_f_%s = ", fnames[i]);
                emit_coerced_value(ftypes[i], at, &ab, out);
                fl_type_free(at); sb_free(&ab);
            }
            sb_append(out, st_is_raw ? "})" : ")");
            if (ok) *out_type = fl_type_named(st_is_raw ? TY_RAW_STRUCT : TY_STRUCT, st_name);
            free(st_name);
            for (size_t i = 0; i < fcount; i++) { fl_type_free(ftypes[i]); free(fnames[i]); }
            free(ftypes); free(fnames);
            return ok;
        }

        int fidx = find_func_idx(cg, cname);
        if (fidx < 0) {
            if (is_outer_local(cg, cname)) {
                fl_error(e->file, e->line, e->col, "Lambda cannot capture outer local variable '%s'", cname);
            } else {
                fl_error(e->file, e->line, e->col, "Undefined function '%s'", cname);
            }
            cg->had_error = true; return false;
        }
        Type *fn_ret = fl_type_clone(cg->funcs[fidx].ret_type);
        size_t pcount = cg->funcs[fidx].param_count;
        char *fn_name = fl_strdup_n(cg->funcs[fidx].name, strlen(cg->funcs[fidx].name));
        Type **ptypes = pcount > 0 ? (Type **)fl_calloc(pcount, sizeof(Type *)) : NULL;
        for (size_t i = 0; i < pcount; i++) ptypes[i] = fl_type_clone(cg->funcs[fidx].params[i].type);

        if (fn_ret->kind == TY_NONE && !allow_void) {
            fl_error(e->file, e->line, e->col, "Void function '%s' does not return a value", fn_name);
            cg->had_error = true;
            fl_type_free(fn_ret); free(fn_name);
            for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
            free(ptypes); return false;
        }
        if (e->as.call.arg_count != pcount) {
            fl_error(e->file, e->line, e->col, "Function '%s' expects %lu argument(s), got %lu",
                     fn_name, (unsigned long)pcount, (unsigned long)e->as.call.arg_count);
            cg->had_error = true;
            fl_type_free(fn_ret); free(fn_name);
            for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
            free(ptypes); return false;
        }
        emit_func_cname(cg, &cg->funcs[fidx], out);
        sb_append_char(out, '(');
        bool ok = true;
        for (size_t i = 0; i < e->as.call.arg_count; i++) {
            if (i > 0) sb_append(out, ", ");
            StrBuf ab = {0};
            if (!gen_typed_arg(cg, e, i, ptypes[i], &ab, NULL, fn_name)) { sb_free(&ab); ok = false; break; }
            sb_append_n(out, ab.data, ab.len); sb_free(&ab);
        }
        sb_append(out, ")");
        free(fn_name);
        for (size_t i = 0; i < pcount; i++) fl_type_free(ptypes[i]);
        free(ptypes);
        if (!ok) { fl_type_free(fn_ret); return false; }
        *out_type = fn_ret;
        return true;
    }
    }
    return false;
}

/* ---- Local Declaration Helper (supports hoisting for defer+try) ---- */

static void emit_local_decl(CodeGen *cg, const VarSym *vs, const Type *dt,
                            const StrBuf *rhs_opt, const Type *rhs_type_opt, StrBuf *out) {
    bool managed = type_needs_arc(cg, dt);
    StrBuf val_b = {0};
    if (rhs_opt) emit_coerced_value(dt, rhs_type_opt, rhs_opt, &val_b);
    else emit_default_value(cg, dt, &val_b, NULL, 0);

    StrBuf tz_b = {0};
    emit_zone_expr_str(cg, vs->zone_depth, &tz_b);

    if (cg->td_depth > 0) {
        TryDeferCtx *td = cg->td_stack[cg->td_depth - 1];
        sb_append(&td->hoist, "    ");
        emit_var_decl_prefix_c(cg, dt, vs->c_name, &td->hoist);
        sb_append(&td->hoist, " = ");
        if (managed) emit_arc_zero_val(cg, dt, &td->hoist);
        else emit_default_value(cg, dt, &td->hoist, NULL, 0);
        sb_append(&td->hoist, ";\n");
        if (managed && vs->zone_depth <= td->entry_zone_depth) td_add_hvar(td, vs->c_name, dt);
        if (rhs_opt || managed) {
            emit_indent(cg, out);
            sb_printf(out, "%s = ", vs->c_name);
            if (managed) {
                StrBuf zero_b = {0};
                emit_arc_zero_val(cg, dt, &zero_b);
                emit_arc_assign_expr(cg, dt, zero_b.data, val_b.data, tz_b.data, out);
                sb_free(&zero_b);
            } else {
                sb_append_n(out, val_b.data, val_b.len);
            }
            sb_append(out, ";\n");
        }
    } else {
        emit_indent(cg, out);
        emit_var_decl_prefix_c(cg, dt, vs->c_name, out);
        sb_append(out, " = ");
        if (managed) {
            StrBuf zero_b = {0};
            emit_arc_zero_val(cg, dt, &zero_b);
            emit_arc_assign_expr(cg, dt, zero_b.data, val_b.data, tz_b.data, out);
            sb_free(&zero_b);
        } else {
            sb_append_n(out, val_b.data, val_b.len);
        }
        sb_append(out, ";\n");
    }
    sb_free(&val_b);
    sb_free(&tz_b);
}

static void emit_arc_tmp_push_new_val(const CodeGen *cg, const Type *t, const char *val, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    if (t->kind == TY_STR) sb_printf(out, "fl_tmp_push_str_new(%s);\n", val);
    else if (t->kind == TY_IFACE) sb_printf(out, "fl_tmp_push_new((%s).obj);\n", val);
    else if (is_managed_obj_kind(t->kind)) sb_printf(out, "fl_tmp_push_new((FlObj *)(%s));\n", val);
    else {
        char *k = type_key(t);
        sb_printf(out, "fl_tmp_push_new_%s(%s);\n", k, val);
        free(k);
    }
}

static void emit_stmt_tm_drain(const CodeGen *cg, StrBuf *out) {
    if (!cg->freestanding && cg->stmt_tm_active) {
        emit_indent(cg, out);
        sb_printf(out, "fl_tmp_drain(_fl_tm_%u);\n", cg->stmt_tm_id);
    }
}

static void infer_lval_root_zone(const CodeGen *cg, const Expr *e, StrBuf *out) {
    if (cg->freestanding) { sb_append(out, "NULL"); return; }
    while (e) {
        if (e->kind == EXPR_FIELD) e = e->as.field.target;
        else if (e->kind == EXPR_INDEX) e = e->as.index.target;
        else break;
    }
    if (e && e->kind == EXPR_IDENT) {
        const VarSym *sym = lookup_var(cg, e->as.ident);
        if (sym) { emit_zone_expr_str(cg, sym->zone_depth, out); return; }
    }
    sb_append(out, "NULL");
}

static void emit_managed_assign_stmt(CodeGen *cg, const Type *t, const char *dst,
                                     const char *old_expr, const char *new_expr,
                                     const char *tz_expr, StrBuf *out) {
    emit_indent(cg, out);
    sb_printf(out, "%s = ", dst);
    emit_arc_assign_expr(cg, t, old_expr, new_expr, tz_expr, out);
    sb_append(out, ";\n");
}

/* ---- Statement Generation ---- */

static bool gen_stmt_with_pre(CodeGen *cg, const Stmt *s, StrBuf *out);

static bool gen_cond_with_pre(CodeGen *cg, const Expr *cond, const char *err_ctx,
                              StrBuf *pre_out, StrBuf *cond_val_out, unsigned int *out_tm_id) {
    StrBuf *saved_pre = cg->pre_stmts;
    StrBuf my_pre = {0};
    cg->pre_stmts = &my_pre;
    Type *ct = NULL;
    StrBuf cb = {0};
    bool ok = gen_expr(cg, cond, &cb, &ct, false, NULL);
    cg->pre_stmts = saved_pre;
    if (!ok) { sb_free(&cb); sb_free(&my_pre); return false; }
    if (ct->kind != TY_BOOL) {
        char *cs = fl_type_to_str(ct);
        fl_error(cond->file, cond->line, cond->col, "'%s' condition must be bool, got %s", err_ctx, cs);
        free(cs); fl_type_free(ct); sb_free(&cb); sb_free(&my_pre); cg->had_error = true; return false;
    }
    fl_type_free(ct);
    if (!cg->freestanding) {
        *out_tm_id = ++cg->tmp_id;
        sb_append_n(pre_out, my_pre.data, my_pre.len);
        sb_append_n(cond_val_out, cb.data, cb.len);
    } else {
        size_t clen = 0;
        const char *cstr = strip_outer_parens(&cb, &clen);
        sb_append_n(cond_val_out, cstr, clen);
    }
    sb_free(&my_pre);
    sb_free(&cb);
    return true;
}

static bool gen_stmt(CodeGen *cg, const Stmt *s, StrBuf *out) {
    if (cg->freestanding) return gen_stmt_with_pre(cg, s, out);
    switch (s->kind) {
    case STMT_LABEL:
    case STMT_GOTO:
    case STMT_BREAK:
    case STMT_CONTINUE:
    case STMT_STOP:
    case STMT_ASM:
    case STMT_STATIC_ASSERT:
    case STMT_DEFER:
    case STMT_ZONE:
    case STMT_TRY:
    case STMT_IF:
    case STMT_WHILE:
        return gen_stmt_with_pre(cg, s, out);
    default:
        break;
    }
    bool saved_tm_active = cg->stmt_tm_active;
    unsigned int saved_tm_id = cg->stmt_tm_id;
    StrBuf *saved_pre = cg->pre_stmts;
    StrBuf my_pre = {0}, body = {0};
    unsigned int tm_id = ++cg->tmp_id;
    cg->pre_stmts = &my_pre;
    cg->stmt_tm_active = true;
    cg->stmt_tm_id = tm_id;
    bool ok = gen_stmt_with_pre(cg, s, &body);
    cg->pre_stmts = saved_pre;
    cg->stmt_tm_active = saved_tm_active;
    cg->stmt_tm_id = saved_tm_id;
    if (!ok) { sb_free(&my_pre); sb_free(&body); return false; }

    emit_indent(cg, out);
    sb_printf(out, "size_t _fl_tm_%u = _fl_tmp_len;\n", tm_id);
    if (my_pre.len > 0) sb_append_n(out, my_pre.data, my_pre.len);
    if (body.len > 0) sb_append_n(out, body.data, body.len);
    if (s->kind != STMT_RETURN && s->kind != STMT_KEEP) {
        emit_indent(cg, out);
        sb_printf(out, "fl_tmp_drain(_fl_tm_%u);\n", tm_id);
    }
    sb_free(&my_pre);
    sb_free(&body);
    return true;
}

static bool gen_stmt_with_pre(CodeGen *cg, const Stmt *s, StrBuf *out) {
    switch (s->kind) {
    case STMT_VAR_DECL: {
        Type *dt = s->as.var_decl.ann_type;
        if (!resolve_type(cg, dt, s->file, s->line, s->col)) return false;
        StrBuf rhs = {0};
        if (s->as.var_decl.init) {
            Type *rt = NULL;
            if (!gen_expr(cg, s->as.var_decl.init, &rhs, &rt, false, dt)) { sb_free(&rhs); return false; }
            if (!is_assignable_expr(dt, rt, s->as.var_decl.init)) {
                error_type_mismatch(cg, s->as.var_decl.init->file, s->as.var_decl.init->line,
                                    s->as.var_decl.init->col, "Variable initializer type mismatch", dt, rt);
                fl_type_free(rt); sb_free(&rhs); return false;
            }
            char cn[256];
            if (cg->td_depth > 0) snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, s->as.var_decl.name);
            else snprintf(cn, sizeof(cn), "_fl_v_%s", s->as.var_decl.name);
            const VarSym *vs = declare_var_ex(cg, s->as.var_decl.name, cn, dt, false, s->file, s->line, s->col);
            if (!vs) { fl_type_free(rt); sb_free(&rhs); return false; }
            emit_local_decl(cg, vs, dt, &rhs, rt, out);
            fl_type_free(rt); sb_free(&rhs);
        } else {
            char cn[256];
            if (cg->td_depth > 0) snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, s->as.var_decl.name);
            else snprintf(cn, sizeof(cn), "_fl_v_%s", s->as.var_decl.name);
            const VarSym *vs = declare_var_ex(cg, s->as.var_decl.name, cn, dt, false, s->file, s->line, s->col);
            if (!vs) return false;
            emit_local_decl(cg, vs, dt, NULL, NULL, out);
        }
        return true;
    }

    case STMT_ASSIGN: {
        if (strcmp(s->as.assign.name, "_") == 0) {
            StrBuf rhs = {0}; Type *rt = NULL;
            if (!gen_expr(cg, s->as.assign.value, &rhs, &rt, false, NULL)) { sb_free(&rhs); return false; }
            if (rt->kind == TY_NONE) {
                fl_error(s->as.assign.value->file, s->as.assign.value->line, s->as.assign.value->col,
                         "Cannot assign void expression to '_'");
                fl_type_free(rt); sb_free(&rhs); cg->had_error = true; return false;
            }
            emit_indent(cg, out);
            sb_printf(out, "(void)(%s);\n", rhs.data);
            fl_type_free(rt); sb_free(&rhs);
            return true;
        }
        const VarSym *sym = lookup_var(cg, s->as.assign.name);
        int gi = sym ? -1 : find_global_idx(cg, s->as.assign.name);
        if (!sym && gi < 0 && find_const_idx(cg, s->as.assign.name) >= 0) {
            fl_error(s->file, s->line, s->col, "Cannot reassign constant '%s'", s->as.assign.name);
            cg->had_error = true; return false;
        }
        const Type *expected = sym ? sym->type : (gi >= 0 ? cg->prog->globals[gi].ann_type : NULL);
        StrBuf rhs = {0}; Type *rt = NULL;
        if (!gen_expr(cg, s->as.assign.value, &rhs, &rt, false, expected)) { sb_free(&rhs); return false; }
        if (sym) {
            if (!is_assignable_expr(sym->type, rt, s->as.assign.value)) {
                error_type_mismatch(cg, s->as.assign.value->file, s->as.assign.value->line,
                                    s->as.assign.value->col, "Assignment type mismatch", sym->type, rt);
                fl_type_free(rt); sb_free(&rhs); return false;
            }
            StrBuf cv = {0};
            emit_coerced_value(sym->type, rt, &rhs, &cv);
            if (type_needs_arc(cg, sym->type)) {
                StrBuf tz = {0};
                emit_zone_expr_str(cg, sym->zone_depth, &tz);
                emit_managed_assign_stmt(cg, sym->type, sym->c_name, sym->c_name, cv.data, tz.data, out);
                sb_free(&tz);
            } else {
                emit_indent(cg, out);
                if (sym->is_ref && sym->type->kind == TY_RAW_STRUCT) sb_printf(out, "(*%s) = ", sym->c_name);
                else sb_printf(out, "%s = ", sym->c_name);
                sb_append_n(out, cv.data, cv.len);
                sb_append(out, ";\n");
            }
            sb_free(&cv);
        } else if (gi >= 0) {
            const GlobalDecl *gd = &cg->prog->globals[gi];
            if (!is_assignable_expr(gd->ann_type, rt, s->as.assign.value)) {
                error_type_mismatch(cg, s->as.assign.value->file, s->as.assign.value->line,
                                    s->as.assign.value->col, "Global assignment type mismatch", gd->ann_type, rt);
                fl_type_free(rt); sb_free(&rhs); return false;
            }
            StrBuf cv = {0}, gname = {0};
            emit_coerced_value(gd->ann_type, rt, &rhs, &cv);
            emit_global_cname(gd, &gname);
            if (type_needs_arc(cg, gd->ann_type)) {
                emit_managed_assign_stmt(cg, gd->ann_type, gname.data, gname.data, cv.data, "NULL", out);
            } else {
                emit_indent(cg, out);
                sb_printf(out, "%s = %s;\n", gname.data, cv.data);
            }
            sb_free(&cv); sb_free(&gname);
        } else {
            char cn[256];
            if (cg->td_depth > 0) snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, s->as.assign.name);
            else snprintf(cn, sizeof(cn), "_fl_v_%s", s->as.assign.name);
            const VarSym *vs = declare_var_ex(cg, s->as.assign.name, cn, rt, false, s->file, s->line, s->col);
            if (!vs) { fl_type_free(rt); sb_free(&rhs); return false; }
            emit_local_decl(cg, vs, rt, &rhs, rt, out);
        }
        fl_type_free(rt); sb_free(&rhs);
        return true;
    }

    case STMT_COMPOUND_ASSIGN: {
        StrBuf ptr_b = {0}, rhs_b = {0}, lhs_deref = {0}, res_b = {0};
        Type *lt = NULL, *rt = NULL, *out_t = NULL;
        if (!gen_lvalue_ptr(cg, s->as.compound.target, &ptr_b, &lt, true, false)) { sb_free(&ptr_b); return false; }
        if (!gen_expr(cg, s->as.compound.value, &rhs_b, &rt, false, lt)) {
            fl_type_free(lt); sb_free(&ptr_b); sb_free(&rhs_b); return false;
        }
        unsigned int id = cg->tmp_id++;
        char *ct = c_type_str(lt);
        sb_printf(&lhs_deref, "(*_fl_lp_%u)", id);
        bool ok = gen_bin_op_typed(cg, s->file, s->line, s->col, s->as.compound.op,
                                   s->as.compound.target, &lhs_deref, lt,
                                   s->as.compound.value, &rhs_b, rt, &res_b, &out_t);
        if (ok && !is_assignable_expr(lt, out_t, s->as.compound.value)) {
            if (!(is_int_type(lt) && is_int_type(out_t) && s->as.compound.op != TOK_PLUS)) {
                error_type_mismatch(cg, s->file, s->line, s->col, "Compound assignment type mismatch", lt, out_t);
                ok = false;
            }
        }
        if (ok) {
            StrBuf cv = {0};
            emit_coerced_value(lt, out_t, &res_b, &cv);
            emit_indent(cg, out);
            if (type_needs_arc(cg, lt)) {
                StrBuf tz = {0};
                infer_lval_root_zone(cg, s->as.compound.target, &tz);
                sb_printf(out, "{ %s *_fl_lp_%u = (%s *)(uintptr_t)(%s); *_fl_lp_%u = ", ct, id, ct, ptr_b.data, id);
                emit_arc_assign_expr(cg, lt, lhs_deref.data, cv.data, tz.data, out);
                sb_append(out, "; }\n");
                sb_free(&tz);
            } else if (cg->func_has_try || cg->td_depth > 0) {
                sb_printf(out, "{ %s volatile *_fl_lp_%u = %s; *_fl_lp_%u = %s; }\n", ct, id, ptr_b.data, id, cv.data);
            } else {
                sb_printf(out, "{ %s *_fl_lp_%u = %s; *_fl_lp_%u = %s; }\n", ct, id, ptr_b.data, id, cv.data);
            }
            sb_free(&cv);
        }
        free(ct); fl_type_free(lt); fl_type_free(rt); fl_type_free(out_t);
        sb_free(&ptr_b); sb_free(&rhs_b); sb_free(&lhs_deref); sb_free(&res_b);
        return ok;
    }

    case STMT_TUPLE_UNPACK: {
        StrBuf rhs = {0}; Type *rt = NULL;
        if (!gen_expr(cg, s->as.unpack.value, &rhs, &rt, false, NULL)) { sb_free(&rhs); return false; }
        if (rt->kind != TY_TUPLE) {
            char *rs = fl_type_to_str(rt);
            fl_error(s->as.unpack.value->file, s->as.unpack.value->line, s->as.unpack.value->col,
                     "Tuple unpack expects a tuple value, got %s", rs);
            free(rs); fl_type_free(rt); sb_free(&rhs); cg->had_error = true; return false;
        }
        if (rt->param_count != s->as.unpack.name_count) {
            fl_error(s->file, s->line, s->col,
                     "Tuple unpack mismatch: %lu target(s) for tuple of %lu element(s)",
                     (unsigned long)s->as.unpack.name_count, (unsigned long)rt->param_count);
            fl_type_free(rt); sb_free(&rhs); cg->had_error = true; return false;
        }
        unsigned int id = cg->tmp_id++;
        char *ct = c_type_str(rt);
        StrBuf assigns = {0};
        cg->indent++;
        bool ok = true;
        for (size_t i = 0; i < s->as.unpack.name_count; i++) {
            const char *name = s->as.unpack.names[i];
            if (strcmp(name, "_") == 0) continue;
            const Type *et = rt->params[i];
            const Expr *elem_expr = (s->as.unpack.value->kind == EXPR_TUPLE &&
                                     i < s->as.unpack.value->as.tuple.item_count)
                                    ? s->as.unpack.value->as.tuple.items[i] : NULL;
            StrBuf eb = {0};
            sb_printf(&eb, "_fl_tv_%u._fl_t_%lu", id, (unsigned long)i);
            const VarSym *sym = lookup_var(cg, name);
            int gi = sym ? -1 : find_global_idx(cg, name);
            if (!sym && gi < 0 && find_const_idx(cg, name) >= 0) {
                fl_error(s->file, s->as.unpack.name_lines[i], s->as.unpack.name_cols[i],
                         "Cannot reassign constant '%s'", name);
                cg->had_error = true; sb_free(&eb); ok = false; break;
            }
            if (sym) {
                if (!is_assignable_expr(sym->type, et, elem_expr)) {
                    error_type_mismatch(cg, s->file, s->as.unpack.name_lines[i], s->as.unpack.name_cols[i],
                                        "Tuple unpack assignment type mismatch", sym->type, et);
                    sb_free(&eb); ok = false; break;
                }
                StrBuf cv = {0};
                emit_coerced_value(sym->type, et, &eb, &cv);
                if (type_needs_arc(cg, sym->type)) {
                    StrBuf tz = {0};
                    emit_zone_expr_str(cg, sym->zone_depth, &tz);
                    emit_managed_assign_stmt(cg, sym->type, sym->c_name, sym->c_name, cv.data, tz.data, &assigns);
                    sb_free(&tz);
                } else {
                    emit_indent(cg, &assigns);
                    if (sym->is_ref && sym->type->kind == TY_RAW_STRUCT) sb_printf(&assigns, "(*%s) = ", sym->c_name);
                    else sb_printf(&assigns, "%s = ", sym->c_name);
                    sb_append_n(&assigns, cv.data, cv.len);
                    sb_append(&assigns, ";\n");
                }
                sb_free(&cv);
            } else if (gi >= 0) {
                const GlobalDecl *gd = &cg->prog->globals[gi];
                if (!is_assignable_expr(gd->ann_type, et, elem_expr)) {
                    error_type_mismatch(cg, s->file, s->as.unpack.name_lines[i], s->as.unpack.name_cols[i],
                                        "Tuple unpack global type mismatch", gd->ann_type, et);
                    sb_free(&eb); ok = false; break;
                }
                StrBuf cv = {0}, gname = {0};
                emit_coerced_value(gd->ann_type, et, &eb, &cv);
                emit_global_cname(gd, &gname);
                if (type_needs_arc(cg, gd->ann_type)) {
                    emit_managed_assign_stmt(cg, gd->ann_type, gname.data, gname.data, cv.data, "NULL", &assigns);
                } else {
                    emit_indent(cg, &assigns);
                    sb_printf(&assigns, "%s = %s;\n", gname.data, cv.data);
                }
                sb_free(&cv); sb_free(&gname);
            } else {
                char cn[256];
                if (cg->td_depth > 0) snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, name);
                else snprintf(cn, sizeof(cn), "_fl_v_%s", name);
                const VarSym *vs = declare_var_ex(cg, name, cn, et, false,
                                                  s->file, s->as.unpack.name_lines[i], s->as.unpack.name_cols[i]);
                if (!vs) { sb_free(&eb); ok = false; break; }
                cg->indent--;
                if (cg->td_depth > 0) {
                    TryDeferCtx *td = cg->td_stack[cg->td_depth - 1];
                    sb_append(&td->hoist, "    ");
                    emit_var_decl_prefix_c(cg, et, vs->c_name, &td->hoist);
                    sb_append(&td->hoist, " = ");
                    if (type_needs_arc(cg, et)) emit_arc_zero_val(cg, et, &td->hoist);
                    else emit_default_value(cg, et, &td->hoist, NULL, 0);
                    sb_append(&td->hoist, ";\n");
                    if (!cg->freestanding && type_needs_arc(cg, et) && vs->zone_depth <= td->entry_zone_depth)
                        td_add_hvar(td, vs->c_name, et);
                } else {
                    emit_indent(cg, out);
                    emit_var_decl_prefix_c(cg, et, vs->c_name, out);
                    sb_append(out, " = ");
                    if (type_needs_arc(cg, et)) emit_arc_zero_val(cg, et, out);
                    else emit_default_value(cg, et, out, NULL, 0);
                    sb_append(out, ";\n");
                }
                cg->indent++;
                if (type_needs_arc(cg, et)) {
                    StrBuf tz = {0}, zero_b = {0};
                    emit_zone_expr_str(cg, vs->zone_depth, &tz);
                    emit_arc_zero_val(cg, et, &zero_b);
                    emit_managed_assign_stmt(cg, et, vs->c_name, zero_b.data, eb.data, tz.data, &assigns);
                    sb_free(&tz); sb_free(&zero_b);
                } else {
                    emit_indent(cg, &assigns);
                    sb_printf(&assigns, "%s = %s;\n", vs->c_name, eb.data);
                }
            }
            sb_free(&eb);
        }
        cg->indent--;
        if (ok) {
            emit_indent(cg, out);
            sb_printf(out, "{ %s _fl_tv_%u = %s;\n", ct, id, rhs.data);
            if (assigns.len > 0) sb_append_n(out, assigns.data, assigns.len);
            emit_indent(cg, out); sb_append(out, "}\n");
        }
        free(ct); sb_free(&rhs); sb_free(&assigns);
        fl_type_free(rt);
        return ok;
    }

    case STMT_LVALUE_ASSIGN: {
        const Expr *tgt = s->as.lvalue_assign.target;
        /* Special-case map insertion/update */
        if (tgt->kind == EXPR_INDEX) {
            const Type *idx_t = peek_lval_type(cg, tgt->as.index.target);
            if (!(idx_t && (idx_t->kind == TY_FIXED_ARR || idx_t->kind == TY_TPTR))) {
                if (fs_disallow(cg, s->file, s->line, s->col, "Dynamic index assignment is")) return false;
                StrBuf tb = {0}, ib = {0}, vb = {0}; Type *tt = NULL, *it = NULL, *vt = NULL;
                if (!gen_expr(cg, tgt->as.index.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
                if (tt->kind == TY_MAP) {
                    if (!gen_expr(cg, tgt->as.index.index, &ib, &it, false, tt->key) ||
                        !gen_expr(cg, s->as.lvalue_assign.value, &vb, &vt, false, tt->elem)) {
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); return false;
                    }
                    if (!is_assignable_expr(tt->key, it, tgt->as.index.index)) {
                        error_type_mismatch(cg, tgt->as.index.index->file, tgt->as.index.index->line,
                                            tgt->as.index.index->col, "Map key type mismatch", tt->key, it);
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); return false;
                    }
                    if (!is_assignable_expr(tt->elem, vt, s->as.lvalue_assign.value)) {
                        error_type_mismatch(cg, s->as.lvalue_assign.value->file, s->as.lvalue_assign.value->line,
                                            s->as.lvalue_assign.value->col, "Map value type mismatch", tt->elem, vt);
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); return false;
                    }
                    mark_map_op(cg, tt, MAP_OP_SET);
                    char *mk = type_key(tt);
                    emit_indent(cg, out);
                    sb_printf(out, "fl_mset_%s(%s, ", mk, tb.data);
                    emit_coerced_value(tt->key, it, &ib, out);
                    sb_append(out, ", ");
                    emit_coerced_value(tt->elem, vt, &vb, out);
                    sb_append(out, ");\n"); free(mk);
                    fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb);
                    return true;
                }
                if (!cg->freestanding && tt->kind == TY_LIST && type_needs_arc(cg, tt->elem)) {
                    if (!gen_expr(cg, tgt->as.index.index, &ib, &it, false, NULL) ||
                        !gen_expr(cg, s->as.lvalue_assign.value, &vb, &vt, false, tt->elem)) {
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); return false;
                    }
                    if (!is_int_type(it)) {
                        fl_error(tgt->as.index.index->file, tgt->as.index.index->line, tgt->as.index.index->col, "List index must be an integer");
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); cg->had_error = true; return false;
                    }
                    if (!is_assignable_expr(tt->elem, vt, s->as.lvalue_assign.value)) {
                        error_type_mismatch(cg, s->as.lvalue_assign.value->file, s->as.lvalue_assign.value->line,
                                            s->as.lvalue_assign.value->col, "Assignment type mismatch", tt->elem, vt);
                        fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb); return false;
                    }
                    mark_list_op(cg, tt, LIST_OP_AT);
                    char *ek = type_key(tt->elem), *ce = c_type_str(tt->elem);
                    unsigned int id = ++cg->tmp_id;
                    StrBuf cv = {0};
                    emit_coerced_value(tt->elem, vt, &vb, &cv);
                    emit_indent(cg, out);
                    sb_printf(out, "{ FlL_%s *_fl_lo_%u = %s; %s *_fl_lp_%u = fl_lat_%s(_fl_lo_%u, (int64_t)(%s)); *_fl_lp_%u = ",
                              ek, id, tb.data, ce, id, ek, id, ib.data, id);
                    char slot[64];
                    snprintf(slot, sizeof(slot), "*_fl_lp_%u", id);
                    emit_arc_assign_expr(cg, tt->elem, slot, cv.data, "((FlObj *)_fl_lo_Z)->zone", out);
                    /* Patch zone placeholder with real id */
                    sb_free(&cv); free(ek); free(ce);
                    fl_type_free(tt); fl_type_free(it); fl_type_free(vt); sb_free(&tb); sb_free(&ib); sb_free(&vb);
                    /* Wait — replace marker cleanly right below */
                    size_t pos = out->len;
                    const char *needle = "_fl_lo_Z";
                    char repl[32];
                    snprintf(repl, sizeof(repl), "_fl_lo_%u", id);
                    char *found = strstr(out->data + (pos > 256 ? pos - 256 : 0), needle);
                    if (found) {
                        size_t off = (size_t)(found - out->data);
                        StrBuf patched = {0};
                        sb_append_n(&patched, out->data, off);
                        sb_append(&patched, repl);
                        sb_append_n(&patched, out->data + off + strlen(needle), out->len - off - strlen(needle));
                        sb_free(out);
                        *out = patched;
                    }
                    sb_append(out, "; }\n");
                    return true;
                }
                fl_type_free(tt); sb_free(&tb);
            }
        }
        /* Special-case heap struct field write (weak or managed auto-promote into owner's zone) */
        if (!cg->freestanding && tgt->kind == EXPR_FIELD) {
            const Type *pt = peek_lval_type(cg, tgt->as.field.target);
            if (pt && pt->kind == TY_STRUCT) {
                StrBuf tb = {0}, vb = {0}; Type *tt = NULL, *vt = NULL;
                if (!gen_expr(cg, tgt->as.field.target, &tb, &tt, false, NULL)) { sb_free(&tb); return false; }
                const StructDecl *st = lookup_struct(cg, tt->name);
                const FieldDecl *fd = lookup_field(st, tgt->as.field.field);
                if (!fd) {
                    fl_error(tgt->file, tgt->line, tgt->col, "Struct '%s' has no field '%s'", st->name, tgt->as.field.field);
                    fl_type_free(tt); sb_free(&tb); cg->had_error = true; return false;
                }
                if (!gen_expr(cg, s->as.lvalue_assign.value, &vb, &vt, false, fd->type)) {
                    fl_type_free(tt); sb_free(&tb); sb_free(&vb); return false;
                }
                if (!is_assignable_expr(fd->type, vt, s->as.lvalue_assign.value)) {
                    error_type_mismatch(cg, s->as.lvalue_assign.value->file, s->as.lvalue_assign.value->line,
                                        s->as.lvalue_assign.value->col, "Assignment type mismatch", fd->type, vt);
                    fl_type_free(tt); fl_type_free(vt); sb_free(&tb); sb_free(&vb); return false;
                }
                unsigned int id = ++cg->tmp_id;
                cg->need_chk_ptr = true; cg->need_throw = true;
                StrBuf cv = {0};
                emit_coerced_value(fd->type, vt, &vb, &cv);
                emit_indent(cg, out);
                sb_printf(out, "{ FlS_%s *_fl_so_%u = (FlS_%s *)fl_chk_ptr((void *)(uintptr_t)(%s), \"null struct dereference\"); ",
                          st->name, id, st->name, tb.data);
                if (fd->is_weak) {
                    sb_printf(out, "fl_weak_set((FlObj *)_fl_so_%u, &_fl_so_%u->_fl_wn_%s, (void **)&_fl_so_%u->_fl_f_%s, (FlObj *)(%s)); }\n",
                              id, id, fd->name, id, fd->name, cv.data);
                } else if (type_needs_arc(cg, fd->type)) {
                    char slot[192], tz[64];
                    snprintf(slot, sizeof(slot), "_fl_so_%u->_fl_f_%s", id, fd->name);
                    snprintf(tz, sizeof(tz), "((FlObj *)_fl_so_%u)->zone", id);
                    sb_printf(out, "%s = ", slot);
                    emit_arc_assign_expr(cg, fd->type, slot, cv.data, tz, out);
                    sb_append(out, "; }\n");
                } else {
                    sb_printf(out, "_fl_so_%u->_fl_f_%s = %s; }\n", id, fd->name, cv.data);
                }
                sb_free(&cv); fl_type_free(tt); fl_type_free(vt); sb_free(&tb); sb_free(&vb);
                return true;
            }
        }
        /* Unified path for fields (raw struct / tuple) and array elements (fixed / scalar list) */
        StrBuf pb = {0}, vb = {0}; Type *lt = NULL, *vt = NULL;
        if (!gen_lvalue_ptr(cg, tgt, &pb, &lt, false, false)) { sb_free(&pb); return false; }
        if (!gen_expr(cg, s->as.lvalue_assign.value, &vb, &vt, false, lt)) {
            fl_type_free(lt); sb_free(&pb); sb_free(&vb); return false;
        }
        if (!is_assignable_expr(lt, vt, s->as.lvalue_assign.value)) {
            error_type_mismatch(cg, s->as.lvalue_assign.value->file, s->as.lvalue_assign.value->line,
                                s->as.lvalue_assign.value->col, "Assignment type mismatch", lt, vt);
            fl_type_free(lt); fl_type_free(vt); sb_free(&pb); sb_free(&vb); return false;
        }
        StrBuf cv = {0};
        emit_coerced_value(lt, vt, &vb, &cv);
        emit_indent(cg, out);
        if (type_needs_arc(cg, lt)) {
            unsigned int id = ++cg->tmp_id;
            char *ct = c_type_str(lt);
            StrBuf tz = {0};
            infer_lval_root_zone(cg, tgt, &tz);
            char slot[64];
            snprintf(slot, sizeof(slot), "*_fl_lp_%u", id);
            sb_printf(out, "{ %s *_fl_lp_%u = (%s *)(uintptr_t)(%s); *_fl_lp_%u = ", ct, id, ct, pb.data, id);
            emit_arc_assign_expr(cg, lt, slot, cv.data, tz.data, out);
            sb_append(out, "; }\n");
            free(ct); sb_free(&tz);
        } else {
            sb_printf(out, "(*%s) = %s;\n", pb.data, cv.data);
        }
        sb_free(&cv);
        fl_type_free(lt); fl_type_free(vt); sb_free(&pb); sb_free(&vb);
        return true;
    }

    case STMT_DEFER: {
        StrBuf db = {0};
        int saved_indent = cg->indent;
        cg->indent = 0;
        bool ok = gen_stmt(cg, s->as.defer_stmt.stmt, &db);
        cg->indent = saved_indent;
        if (!ok) { sb_free(&db); return false; }
        /* Trim trailing newline so inline flag wrapper stays tidy */
        while (db.len > 0 && (db.data[db.len - 1] == '\n' || db.data[db.len - 1] == '\r')) db.data[--db.len] = '\0';

        DeferEntry ent = {0};
        ent.code = db.data;
        if (cg->td_depth > 0) {
            TryDeferCtx *td = cg->td_stack[cg->td_depth - 1];
            ent.has_flag = true;
            ent.flag_id = ++cg->defer_id;
            sb_printf(&td->hoist, "    bool volatile _fl_df_%u = false;\n", ent.flag_id);
            emit_indent(cg, out);
            sb_printf(out, "_fl_df_%u = true;\n", ent.flag_id);
            DeferEntry td_copy = ent;
            td_copy.code = fl_strdup_n(ent.code, strlen(ent.code));
            defer_list_push(&td->defers, &td->defer_count, &td->defer_cap, td_copy);
        }
        Scope *sc = &cg->scopes[cg->scope_count - 1];
        defer_list_push(&sc->defers, &sc->defer_count, &sc->defer_cap, ent);
        cg->active_defer_count++;
        return true;
    }

    case STMT_ASM: {
        if (!s->as.asm_stmt.extended) {
            emit_indent(cg, out);
            sb_append(out, "__asm__ volatile(\"");
            sb_append_cstr_body(out, s->as.asm_stmt.instr, strlen(s->as.asm_stmt.instr), false);
            sb_append(out, "\");\n");
            return true;
        }
        StrBuf outs = {0}, ins = {0};
        size_t out_n = 0, in_n = 0;
        for (size_t i = 0; i < s->as.asm_stmt.operand_count; i++) {
            const AsmOperand *op = &s->as.asm_stmt.operands[i];
            if (op->kind == ASM_OP_OUT || op->kind == ASM_OP_INOUT) {
                char need = (op->kind == ASM_OP_OUT) ? '=' : '+';
                if (op->constraint[0] != need) {
                    fl_error(s->file, op->expr->line, op->expr->col,
                             "asm %s(...) constraint must start with '%c', got \"%s\"",
                             op->kind == ASM_OP_OUT ? "out" : "inout", need, op->constraint);
                    sb_free(&outs); sb_free(&ins); cg->had_error = true; return false;
                }
                StrBuf pb = {0}; Type *lt = NULL;
                if (!gen_lvalue_ptr(cg, op->expr, &pb, &lt, false, false)) {
                    sb_free(&pb); sb_free(&outs); sb_free(&ins); return false;
                }
                if (!(is_numeric(lt) || lt->kind == TY_BOOL || lt->kind == TY_ENUM ||
                      lt->kind == TY_PTR || lt->kind == TY_TPTR || lt->kind == TY_FN)) {
                    char *ls = fl_type_to_str(lt);
                    fl_error(op->expr->file, op->expr->line, op->expr->col,
                             "asm %s(...) operand must be scalar or pointer, got %s",
                             op->kind == ASM_OP_OUT ? "out" : "inout", ls);
                    free(ls); fl_type_free(lt); sb_free(&pb); sb_free(&outs); sb_free(&ins);
                    cg->had_error = true; return false;
                }
                if (out_n++ > 0) sb_append(&outs, ", ");
                sb_append_char(&outs, '"');
                sb_append_cstr_body(&outs, op->constraint, strlen(op->constraint), false);
                sb_printf(&outs, "\" (*(%s))", pb.data);
                fl_type_free(lt); sb_free(&pb);
            } else {
                StrBuf eb = {0}; Type *et = NULL;
                if (!gen_expr(cg, op->expr, &eb, &et, false, NULL)) {
                    sb_free(&eb); sb_free(&outs); sb_free(&ins); return false;
                }
                if (!(is_numeric(et) || et->kind == TY_BOOL || et->kind == TY_ENUM ||
                      et->kind == TY_PTR || et->kind == TY_TPTR || et->kind == TY_FN)) {
                    char *es = fl_type_to_str(et);
                    fl_error(op->expr->file, op->expr->line, op->expr->col,
                             "asm in(...) operand must be scalar or pointer, got %s", es);
                    free(es); fl_type_free(et); sb_free(&eb); sb_free(&outs); sb_free(&ins);
                    cg->had_error = true; return false;
                }
                if (in_n++ > 0) sb_append(&ins, ", ");
                sb_append_char(&ins, '"');
                sb_append_cstr_body(&ins, op->constraint, strlen(op->constraint), false);
                sb_printf(&ins, "\" (%s)", eb.data);
                fl_type_free(et); sb_free(&eb);
            }
        }
        emit_indent(cg, out);
        sb_append(out, "__asm__ volatile(\"");
        sb_append_cstr_body(out, s->as.asm_stmt.instr, strlen(s->as.asm_stmt.instr), false);
        sb_append(out, "\" : ");
        if (outs.len > 0) sb_append_n(out, outs.data, outs.len);
        sb_append(out, " : ");
        if (ins.len > 0) sb_append_n(out, ins.data, ins.len);
        sb_append(out, " : ");
        for (size_t i = 0; i < s->as.asm_stmt.clobber_count; i++) {
            if (i > 0) sb_append(out, ", ");
            sb_append_char(out, '"');
            sb_append_cstr_body(out, s->as.asm_stmt.clobbers[i], strlen(s->as.asm_stmt.clobbers[i]), false);
            sb_append_char(out, '"');
        }
        sb_append(out, ");\n");
        sb_free(&outs); sb_free(&ins);
        return true;
    }

    case STMT_STATIC_ASSERT:
        return check_static_assert(cg, s->as.static_assert_stmt.cond, s->as.static_assert_stmt.msg,
                                   s->file, s->line, s->col, cg->prog->const_count, out, false);

    case STMT_ASSERT: {
        StrBuf cb = {0}, mb = {0}; Type *ct = NULL, *mt = NULL;
        if (!gen_expr(cg, s->as.assert_stmt.cond, &cb, &ct, false, NULL)) { sb_free(&cb); return false; }
        if (ct->kind != TY_BOOL) {
            char *cs = fl_type_to_str(ct);
            fl_error(s->as.assert_stmt.cond->file, s->as.assert_stmt.cond->line, s->as.assert_stmt.cond->col,
                     "'assert' condition must be bool, got %s", cs);
            free(cs); fl_type_free(ct); sb_free(&cb); cg->had_error = true; return false;
        }
        fl_type_free(ct);
        if (s->as.assert_stmt.msg) {
            if (!gen_expr(cg, s->as.assert_stmt.msg, &mb, &mt, false, NULL)) { sb_free(&cb); sb_free(&mb); return false; }
            if (mt->kind != TY_STR) {
                char *ms = fl_type_to_str(mt);
                fl_error(s->as.assert_stmt.msg->file, s->as.assert_stmt.msg->line, s->as.assert_stmt.msg->col,
                         "'assert' message must be str, got %s", ms);
                free(ms); fl_type_free(mt); sb_free(&cb); sb_free(&mb); cg->had_error = true; return false;
            }
            fl_type_free(mt);
        }
        size_t clen = 0; const char *cstr = strip_outer_parens(&cb, &clen);
        emit_indent(cg, out);
        sb_append(out, "if (!("); sb_append_n(out, cstr, clen); sb_append(out, ")) ");
        if (cg->freestanding) {
            sb_append(out, "__builtin_trap();\n");
        } else {
            cg->need_throw = true;
            if (s->as.assert_stmt.msg) {
                sb_append(out, "fl_throw_fmt(\"assertion failed at %s:%d: %s\", \"");
                sb_append_cstr_body(out, s->file ? s->file : "<input>", strlen(s->file ? s->file : "<input>"), false);
                sb_printf(out, "\", %d, (%s).data);\n", s->line, mb.data);
            } else {
                sb_append(out, "fl_throw(FL_STR(\"assertion failed at ");
                sb_append_cstr_body(out, s->file ? s->file : "<input>", strlen(s->file ? s->file : "<input>"), false);
                sb_printf(out, ":%d\"));\n", s->line);
            }
        }
        sb_free(&cb); sb_free(&mb);
        return true;
    }

    case STMT_SHOW: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'show' is")) return false;
        const Expr *val = s->as.show.value;
        if (val->kind == EXPR_STRING) {
            StrBuf cb = {0};
            if (!emit_formatted_call(cg, "printf", val, true, &cb)) { sb_free(&cb); return false; }
            emit_indent(cg, out); sb_append_n(out, cb.data, cb.len); sb_append(out, ";\n");
            sb_free(&cb); return true;
        }
        StrBuf eb = {0}; Type *et = NULL;
        if (!gen_expr(cg, val, &eb, &et, false, NULL)) { sb_free(&eb); return false; }
        emit_indent(cg, out);
        if (is_int_type(et) || et->kind == TY_FLOAT) sb_printf(out, "printf(\"%s\\n\", %s);\n", printf_spec_for(et->kind), eb.data);
        else if (et->kind == TY_BOOL) sb_printf(out, "printf(\"%%s\\n\", ((%s) ? \"true\" : \"false\"));\n", eb.data);
        else if (et->kind == TY_STR) sb_printf(out, "printf(\"%%s\\n\", (%s).data);\n", eb.data);
        else if (et->kind == TY_PTR || et->kind == TY_TPTR) sb_printf(out, "printf(\"%%p\\n\", (void *)(%s));\n", eb.data);
        else if (et->kind == TY_ENUM) {
            int eidx = find_enum_idx(cg, et->name);
            if (eidx >= 0) cg->enum_need_name[eidx] = true;
            sb_printf(out, "printf(\"%%s\\n\", fl_ename_%s(%s));\n", et->name, eb.data);
        } else {
            char *ts = fl_type_to_str(et);
            fl_error(val->file, val->line, val->col, "Cannot display value of type %s", ts);
            free(ts); fl_type_free(et); sb_free(&eb); cg->had_error = true; return false;
        }
        fl_type_free(et); sb_free(&eb);
        return true;
    }

    case STMT_ASK: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'ask' is")) return false;
        const VarSym *sym = lookup_var(cg, s->as.ask.name);
        int gi = sym ? -1 : find_global_idx(cg, s->as.ask.name);
        if (!sym && gi < 0 && find_const_idx(cg, s->as.ask.name) >= 0) {
            fl_error(s->file, s->line, s->col, "Cannot read into constant '%s' with 'ask'", s->as.ask.name);
            cg->had_error = true; return false;
        }
        if (!sym && gi < 0) {
            if (is_outer_local(cg, s->as.ask.name)) {
                fl_error(s->file, s->line, s->col, "Lambda cannot capture outer local variable '%s'", s->as.ask.name);
            } else {
                fl_error(s->file, s->line, s->col, "Undefined variable '%s' in 'ask'", s->as.ask.name);
            }
            cg->had_error = true; return false;
        }
        const Type *at = sym ? sym->type : cg->prog->globals[gi].ann_type;
        StrBuf dst = {0};
        if (sym) sb_append(&dst, sym->c_name);
        else emit_global_cname(&cg->prog->globals[gi], &dst);
        emit_indent(cg, out);
        switch (at->kind) {
        case TY_INT:   cg->need_parse_int = true; cg->need_ask_int = true;     sb_printf(out, "%s = fl_ask_int();\n", dst.data); break;
        case TY_FLOAT: cg->need_parse_float = true; cg->need_ask_float = true; sb_printf(out, "%s = fl_ask_float();\n", dst.data); break;
        case TY_BOOL:  cg->need_ask_bool = true;                               sb_printf(out, "%s = fl_ask_bool();\n", dst.data); break;
        case TY_STR: {
            cg->need_ask_str = true;
            StrBuf tz = {0};
            if (sym) emit_zone_expr_str(cg, sym->zone_depth, &tz);
            else sb_append(&tz, "NULL");
            sb_printf(out, "%s = fl_assign_str_val(%s, fl_ask_str(), %s);\n", dst.data, dst.data, tz.data);
            sb_free(&tz);
            break;
        }
        default: {
            char *ts = fl_type_to_str(at);
            fl_error(s->file, s->line, s->col, "Cannot read into variable '%s' of type %s with 'ask'", s->as.ask.name, ts);
            free(ts); sb_free(&dst); cg->had_error = true; return false;
        }
        }
        sb_free(&dst);
        return true;
    }

    case STMT_LABEL:
        emit_indent(cg, out);
        sb_printf(out, "_fl_lbl_%s: ;\n", s->as.label.name);
        return true;

    case STMT_GOTO: {
        const LabelSym *lbl = lookup_label(cg, s->as.goto_stmt.name);
        if (!lbl) {
            fl_error(s->file, s->line, s->col, "Undefined label '%s'", s->as.goto_stmt.name);
            cg->had_error = true; return false;
        }
        if (lbl->zone_depth != cg->zone_depth) {
            fl_error(s->file, s->line, s->col, "Cannot 'goto' across a 'zone' boundary");
            cg->had_error = true; return false;
        }
        if (lbl->defer_count != cg->active_defer_count) {
            fl_error(s->file, s->line, s->col, "Cannot 'goto' across a 'defer' statement");
            cg->had_error = true; return false;
        }
        if (lbl->try_depth > cg->try_depth) {
            fl_error(s->file, s->line, s->col, "Cannot 'goto' into a 'try' block");
            cg->had_error = true; return false;
        }
        if (lbl->try_depth > 0 && cg->try_id_stack[lbl->try_depth] != lbl->try_id) {
            fl_error(s->file, s->line, s->col, "Cannot 'goto' across different 'try' blocks");
            cg->had_error = true; return false;
        }
        if (cg->try_depth > lbl->try_depth) emit_unwind_try(cg, cg->try_depth - lbl->try_depth, out);
        emit_indent(cg, out);
        sb_printf(out, "goto _fl_lbl_%s;\n", s->as.goto_stmt.name);
        return true;
    }

    case STMT_STOP:
        if (fs_disallow(cg, s->file, s->line, s->col, "'stop' is")) return false;
        emit_indent(cg, out); sb_append(out, "exit(0);\n");
        return true;

    case STMT_BREAK:
    case STMT_CONTINUE: {
        bool is_brk = (s->kind == STMT_BREAK);
        if (cg->loop_depth == 0) {
            fl_error(s->file, s->line, s->col, "'%s' can only be used inside a loop", is_brk ? "break" : "continue");
            cg->had_error = true; return false;
        }
        if (!cg->in_finally && cg->finally_depth > cg->loop_finally_stack[cg->loop_depth - 1]) {
            cg->in_finally = true;
            for (int fi = cg->finally_depth - 1; fi >= cg->loop_finally_stack[cg->loop_depth - 1]; fi--) {
                push_scope(cg);
                bool fok = gen_stmt_list(cg, cg->finally_stack[fi], out);
                if (fok) emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out);
                pop_scope(cg);
                if (!fok) { cg->in_finally = false; return false; }
            }
            cg->in_finally = false;
        }
        emit_cleanup_down_to(cg, cg->loop_scope_stack[cg->loop_depth - 1], true, out);
        int unwind = cg->try_depth - cg->loop_try_stack[cg->loop_depth - 1];
        if (unwind > 0) emit_unwind_try(cg, unwind, out);
        emit_indent(cg, out);
        sb_append(out, is_brk ? "break;\n" : "continue;\n");
        return true;
    }

    case STMT_THROW: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'throw' is")) return false;
        StrBuf eb = {0}; Type *et = NULL;
        if (!gen_expr(cg, s->as.throw_stmt.value, &eb, &et, false, NULL)) { sb_free(&eb); return false; }
        if (et->kind != TY_STR) {
            char *es = fl_type_to_str(et);
            fl_error(s->as.throw_stmt.value->file, s->as.throw_stmt.value->line,
                     s->as.throw_stmt.value->col, "'throw' expects str, got %s", es);
            free(es); fl_type_free(et); sb_free(&eb); cg->had_error = true; return false;
        }
        cg->need_throw = true;
        emit_indent(cg, out); sb_printf(out, "fl_throw(%s);\n", eb.data);
        fl_type_free(et); sb_free(&eb);
        return true;
    }

    case STMT_ZONE: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'zone' is")) return false;
        if (cg->zone_depth >= 63) {
            fl_error(s->file, s->line, s->col, "Too many nested 'zone' blocks");
            cg->had_error = true; return false;
        }
        unsigned int zid = ++cg->tmp_id;
        cg->zone_id_stack[++cg->zone_depth] = zid;
        emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
        emit_indent(cg, out); sb_printf(out, "FlZone _fl_z_%u; fl_zone_enter(&_fl_z_%u);\n", zid, zid);
        push_scope(cg);
        size_t zscope_idx = cg->scope_count - 1;
        cg->scopes[zscope_idx].is_zone = true;
        cg->scopes[zscope_idx].is_zone_expr = false;
        cg->scopes[zscope_idx].zone_id = zid;
        cg->scopes[zscope_idx].zone_entry_try_depth = cg->try_depth;
        bool ok = gen_stmt_list(cg, &s->as.zone_stmt.body, out);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[zscope_idx]); emit_scope_cleanup(cg, &cg->scopes[zscope_idx], out); }
        pop_scope(cg);
        cg->zone_depth--;
        cg->indent--;
        emit_indent(cg, out); sb_append(out, "}\n");
        return ok;
    }

    case STMT_KEEP: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'keep' is")) return false;
        size_t zscope_idx = (size_t)-1;
        for (size_t i = cg->scope_count; i > 0; i--) {
            if (cg->scopes[i - 1].is_zone_expr) { zscope_idx = i - 1; break; }
        }
        if (zscope_idx == (size_t)-1) {
            fl_error(s->file, s->line, s->col, "'keep' can only be used inside a 'zone' expression");
            cg->had_error = true; return false;
        }
        Scope *zsc = &cg->scopes[zscope_idx];
        unsigned int zid = zsc->zone_id;
        StrBuf vb = {0}; Type *vt = NULL;
        if (!gen_expr(cg, s->as.keep_stmt.value, &vb, &vt, false, zsc->zone_ret_type)) { sb_free(&vb); return false; }
        if (vt->kind == TY_NONE) {
            fl_error(s->as.keep_stmt.value->file, s->as.keep_stmt.value->line, s->as.keep_stmt.value->col,
                     "'keep' value cannot be void");
            fl_type_free(vt); sb_free(&vb); cg->had_error = true; return false;
        }
        if (!zsc->zone_ret_type) {
            zsc->zone_ret_type = fl_type_clone(vt);
        } else if (!is_assignable_expr(zsc->zone_ret_type, vt, s->as.keep_stmt.value)) {
            error_type_mismatch(cg, s->as.keep_stmt.value->file, s->as.keep_stmt.value->line,
                                s->as.keep_stmt.value->col, "'keep' type mismatch in zone expression", zsc->zone_ret_type, vt);
            fl_type_free(vt); sb_free(&vb); return false;
        }
        StrBuf cv = {0};
        emit_coerced_value(zsc->zone_ret_type, vt, &vb, &cv);
        char zr[64], tz[64];
        snprintf(zr, sizeof(zr), "_fl_zr_%u", zid);
        snprintf(tz, sizeof(tz), "_fl_z_%u.prev", zid);
        if (type_needs_arc(cg, zsc->zone_ret_type)) {
            emit_managed_assign_stmt(cg, zsc->zone_ret_type, zr, zr, cv.data, tz, out);
        } else {
            emit_indent(cg, out);
            sb_printf(out, "%s = %s;\n", zr, cv.data);
        }
        emit_stmt_tm_drain(cg, out);
        emit_cleanup_down_to(cg, zscope_idx, false, out);
        int unwind = cg->try_depth - zsc->zone_entry_try_depth;
        if (unwind > 0) emit_unwind_try(cg, unwind, out);
        emit_indent(cg, out);
        sb_printf(out, "goto _fl_z_end_%u;\n", zid);
        sb_free(&cv); fl_type_free(vt); sb_free(&vb);
        return true;
    }

    case STMT_RETURN:
        if (!cg->in_func) {
            fl_error(s->file, s->line, s->col, "'return' is only valid inside a function (use 'stop' to exit the program)");
            cg->had_error = true; return false;
        }
        if (cg->current_ret->kind == TY_NONE) {
            if (s->as.ret.value != NULL) {
                fl_error(s->file, s->line, s->col, "Cannot return a value from a void function");
                cg->had_error = true; return false;
            }
            emit_stmt_tm_drain(cg, out);
            if (!cg->in_finally && cg->finally_depth > 0) {
                cg->in_finally = true;
                for (int fi = cg->finally_depth - 1; fi >= 0; fi--) {
                    push_scope(cg);
                    bool fok = gen_stmt_list(cg, cg->finally_stack[fi], out);
                    if (fok) emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out);
                    pop_scope(cg);
                    if (!fok) { cg->in_finally = false; return false; }
                }
                cg->in_finally = false;
            }
            emit_cleanup_down_to(cg, 0, true, out);
            if (cg->try_depth > 0) emit_unwind_try(cg, cg->try_depth, out);
            emit_indent(cg, out); sb_append(out, "return;\n");
            return true;
        }
        if (s->as.ret.value == NULL) {
            char *rs = fl_type_to_str(cg->current_ret);
            fl_error(s->file, s->line, s->col, "Function must return a value of type %s", rs);
            free(rs); cg->had_error = true; return false;
        }
        {
            StrBuf eb = {0}; Type *rt = NULL;
            if (!gen_expr(cg, s->as.ret.value, &eb, &rt, false, cg->current_ret)) { sb_free(&eb); return false; }
            if (!is_assignable_expr(cg->current_ret, rt, s->as.ret.value)) {
                error_type_mismatch(cg, s->as.ret.value->file, s->as.ret.value->line,
                                    s->as.ret.value->col, "Return type mismatch", cg->current_ret, rt);
                fl_type_free(rt); sb_free(&eb); return false;
            }
            if (!cg->freestanding) {
                unsigned int id = cg->tmp_id++;
                char *ct = c_type_str(cg->current_ret);
                StrBuf cv = {0};
                emit_coerced_value(cg->current_ret, rt, &eb, &cv);
                emit_indent(cg, out);
                sb_printf(out, "%s%s_fl_rv_%u = ", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", id);
                if (type_needs_arc(cg, cg->current_ret)) {
                    StrBuf zero_b = {0};
                    emit_arc_zero_val(cg, cg->current_ret, &zero_b);
                    emit_arc_assign_expr(cg, cg->current_ret, zero_b.data, cv.data, "_fl_fz", out);
                    sb_free(&zero_b);
                } else {
                    sb_append_n(out, cv.data, cv.len);
                }
                sb_append(out, ";\n");
                sb_free(&cv); free(ct);
                emit_stmt_tm_drain(cg, out);
                if (!cg->in_finally && cg->finally_depth > 0) {
                    cg->in_finally = true;
                    for (int fi = cg->finally_depth - 1; fi >= 0; fi--) {
                        push_scope(cg);
                        bool fok = gen_stmt_list(cg, cg->finally_stack[fi], out);
                        if (fok) emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out);
                        pop_scope(cg);
                        if (!fok) { cg->in_finally = false; fl_type_free(rt); sb_free(&eb); return false; }
                    }
                    cg->in_finally = false;
                }
                emit_cleanup_down_to(cg, 0, true, out);
                if (cg->try_depth > 0) emit_unwind_try(cg, cg->try_depth, out);
                if (type_needs_arc(cg, cg->current_ret)) {
                    char rv[64];
                    snprintf(rv, sizeof(rv), "_fl_rv_%u", id);
                    emit_indent(cg, out);
                    emit_arc_tmp_push_new_val(cg, cg->current_ret, rv, out);
                }
                emit_indent(cg, out); sb_printf(out, "return _fl_rv_%u;\n", id);
            } else if (cg->try_depth > 0 || cg->active_defer_count > 0) {
                unsigned int id = cg->tmp_id++;
                char *ct = c_type_str(cg->current_ret);
                emit_indent(cg, out); sb_printf(out, "%s _fl_rv_%u = ", ct, id);
                emit_coerced_value(cg->current_ret, rt, &eb, out);
                sb_append(out, ";\n"); free(ct);
                emit_defers_down_to(cg, 0, out);
                if (cg->try_depth > 0) emit_unwind_try(cg, cg->try_depth, out);
                emit_indent(cg, out); sb_printf(out, "return _fl_rv_%u;\n", id);
            } else {
                emit_indent(cg, out); sb_append(out, "return ");
                emit_coerced_value(cg->current_ret, rt, &eb, out);
                sb_append(out, ";\n");
            }
            fl_type_free(rt); sb_free(&eb);
        }
        return true;

    case STMT_IF: {
        int extra_braces = 0;
        for (size_t b = 0; b < s->as.if_stmt.branch_count; b++) {
            const IfBranch *br = &s->as.if_stmt.branches[b];
            StrBuf cpre = {0}, cval = {0};
            unsigned int ctm = 0;
            if (!gen_cond_with_pre(cg, br->cond, b == 0 ? "if" : "else if", &cpre, &cval, &ctm)) {
                sb_free(&cpre); sb_free(&cval); return false;
            }
            if (!cg->freestanding) {
                if (b > 0) { emit_indent(cg, out); sb_append(out, "else {\n"); cg->indent++; extra_braces++; }
                emit_indent(cg, out); sb_printf(out, "size_t _fl_tm_%u = _fl_tmp_len;\n", ctm);
                if (cpre.len > 0) sb_append_n(out, cpre.data, cpre.len);
                emit_indent(cg, out); sb_printf(out, "bool _fl_ic_%u = (%s);\n", ctm, cval.data);
                emit_indent(cg, out); sb_printf(out, "fl_tmp_drain(_fl_tm_%u);\n", ctm);
                emit_indent(cg, out); sb_printf(out, "if (_fl_ic_%u) {\n", ctm);
            } else {
                if (b == 0) { emit_indent(cg, out); sb_append(out, "if ("); }
                else sb_append(out, " else if (");
                sb_append_n(out, cval.data, cval.len); sb_append(out, ") {\n");
            }
            sb_free(&cpre); sb_free(&cval);
            cg->indent++; push_scope(cg);
            bool ok = gen_stmt_list(cg, &br->body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg); cg->indent--;
            if (!ok) return false;
            emit_indent(cg, out); sb_append(out, cg->freestanding ? "}" : "}\n");
        }
        if (s->as.if_stmt.has_else) {
            if (!cg->freestanding) { emit_indent(cg, out); sb_append(out, "else {\n"); }
            else sb_append(out, " else {\n");
            cg->indent++; push_scope(cg);
            bool ok = gen_stmt_list(cg, &s->as.if_stmt.else_body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg); cg->indent--;
            if (!ok) return false;
            emit_indent(cg, out); sb_append(out, cg->freestanding ? "}" : "}\n");
        }
        if (cg->freestanding) sb_append(out, "\n");
        while (extra_braces-- > 0) { cg->indent--; emit_indent(cg, out); sb_append(out, "}\n"); }
        return true;
    }

    case STMT_MATCH: {
        StrBuf sb_subj = {0}; Type *st = NULL;
        if (!gen_expr(cg, s->as.match_stmt.subject, &sb_subj, &st, false, NULL)) { sb_free(&sb_subj); return false; }
        if (!is_int_type(st) && st->kind != TY_STR && st->kind != TY_BOOL && st->kind != TY_ENUM) {
            char *ss = fl_type_to_str(st);
            fl_error(s->as.match_stmt.subject->file, s->as.match_stmt.subject->line,
                     s->as.match_stmt.subject->col, "'match' supports integer, str, bool, and enum, got %s", ss);
            free(ss); fl_type_free(st); sb_free(&sb_subj); cg->had_error = true; return false;
        }
        if (st->kind == TY_STR && fs_disallow(cg, s->file, s->line, s->col, "'match' on str is")) {
            fl_type_free(st); sb_free(&sb_subj); return false;
        }
        unsigned int id = cg->tmp_id++;
        emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
        push_scope(cg);
        char mv_name[64];
        snprintf(mv_name, sizeof(mv_name), "_fl_mv_%u", id);
        if (!cg->freestanding && type_needs_arc(cg, st)) {
            char hidden[64];
            snprintf(hidden, sizeof(hidden), "<match_%u>", id);
            const VarSym *mvs = declare_var_ex(cg, hidden, mv_name, st, false, s->file, s->line, s->col);
            emit_local_decl(cg, mvs, st, &sb_subj, st, out);
            emit_stmt_tm_drain(cg, out);
        } else {
            char *ct = c_type_str(st);
            emit_indent(cg, out); sb_printf(out, "%s %s = %s;\n", ct, mv_name, sb_subj.data);
            free(ct);
        }
        sb_free(&sb_subj);

        bool ok = true;
        int extra_braces = 0;
        for (size_t c = 0; c < s->as.match_stmt.case_count; c++) {
            const MatchCase *mc = &s->as.match_stmt.cases[c];
            StrBuf *saved_pre = cg->pre_stmts;
            StrBuf ppre = {0}, pb = {0}; Type *pt = NULL;
            cg->pre_stmts = &ppre;
            ok = gen_expr(cg, mc->pattern, &pb, &pt, false, st);
            cg->pre_stmts = saved_pre;
            if (!ok) { sb_free(&ppre); sb_free(&pb); break; }
            if (!is_assignable_expr(st, pt, mc->pattern)) {
                error_type_mismatch(cg, mc->pattern->file, mc->pattern->line, mc->pattern->col,
                                    "Match case pattern type mismatch", st, pt);
                fl_type_free(pt); sb_free(&ppre); sb_free(&pb); ok = false; break;
            }
            if (!cg->freestanding) {
                unsigned int ptm = ++cg->tmp_id;
                if (c > 0) { emit_indent(cg, out); sb_append(out, "else {\n"); cg->indent++; extra_braces++; }
                emit_indent(cg, out); sb_printf(out, "size_t _fl_tm_%u = _fl_tmp_len;\n", ptm);
                if (ppre.len > 0) sb_append_n(out, ppre.data, ppre.len);
                emit_indent(cg, out); sb_printf(out, "bool _fl_mc_%u = (", ptm);
                if (st->kind == TY_STR) sb_printf(out, "strcmp((%s).data, (%s).data) == 0", mv_name, pb.data);
                else { sb_printf(out, "%s == ", mv_name); emit_coerced_value(st, pt, &pb, out); }
                sb_append(out, ");\n");
                emit_indent(cg, out); sb_printf(out, "fl_tmp_drain(_fl_tm_%u);\n", ptm);
                emit_indent(cg, out); sb_printf(out, "if (_fl_mc_%u) {\n", ptm);
            } else {
                if (c == 0) { emit_indent(cg, out); sb_append(out, "if ("); }
                else sb_append(out, " else if (");
                if (st->kind == TY_STR) sb_printf(out, "strcmp(%s, %s) == 0", mv_name, pb.data);
                else { sb_printf(out, "%s == ", mv_name); emit_coerced_value(st, pt, &pb, out); }
                sb_append(out, ") {\n");
            }
            fl_type_free(pt); sb_free(&ppre); sb_free(&pb);
            cg->indent++; push_scope(cg);
            ok = gen_stmt_list(cg, &mc->body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg); cg->indent--;
            if (!ok) break;
            emit_indent(cg, out); sb_append(out, cg->freestanding ? "}" : "}\n");
        }
        if (ok && s->as.match_stmt.has_else) {
            if (s->as.match_stmt.case_count == 0) { emit_indent(cg, out); sb_append(out, "{\n"); }
            else if (!cg->freestanding) { emit_indent(cg, out); sb_append(out, "else {\n"); }
            else sb_append(out, " else {\n");
            cg->indent++; push_scope(cg);
            ok = gen_stmt_list(cg, &s->as.match_stmt.else_body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg); cg->indent--;
            emit_indent(cg, out); sb_append(out, cg->freestanding ? "}" : "}\n");
        }
        if (ok && cg->freestanding && (s->as.match_stmt.case_count > 0 || s->as.match_stmt.has_else)) sb_append(out, "\n");
        while (extra_braces-- > 0) { cg->indent--; emit_indent(cg, out); sb_append(out, "}\n"); }
        if (ok) emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out);
        pop_scope(cg);
        cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
        fl_type_free(st);
        return ok;
    }

    case STMT_TRY: {
        if (fs_disallow(cg, s->file, s->line, s->col, "'try/catch' is")) return false;
        cg->has_any_try = true; cg->need_throw = true;
        unsigned int id = cg->tmp_id++;
        int tid = ++cg->next_try_id;
        bool has_cat = s->as.try_stmt.has_catch;
        bool has_fin = s->as.try_stmt.has_finally;
        if (!has_cat && has_fin) {
            /* try ... finally ... end (no catch) */
            if (cg->finally_depth >= 64) { fl_error(s->file, s->line, s->col, "Too many nested 'finally' blocks"); cg->had_error = true; return false; }
            cg->finally_stack[cg->finally_depth++] = &s->as.try_stmt.finally_body;
            cg->try_depth++;
            TryDeferCtx td = {0}; td.frame_id = id; td.entry_zone_depth = cg->zone_depth;
            if (cg->td_depth >= 64) { cg->finally_depth--; cg->try_depth--; fl_error(s->file, s->line, s->col, "Too many nested defer/try blocks"); cg->had_error = true; return false; }
            cg->td_stack[cg->td_depth++] = &td;
            StrBuf tbuf = {0};
            cg->indent += 2;
            push_scope(cg);
            bool ok = gen_stmt_list(cg, &s->as.try_stmt.try_body, &tbuf);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], &tbuf); }
            pop_scope(cg);
            cg->indent -= 2;
            cg->td_depth--;
            cg->finally_depth--;
            cg->try_depth--;
            if (!ok) { sb_free(&tbuf); td_free(&td); return false; }
            emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
            if (td.hoist.len > 0) sb_append_n(out, td.hoist.data, td.hoist.len);
            emit_indent(cg, out); sb_printf(out, "volatile bool _fl_fth_%u = false;\n", id);
            emit_indent(cg, out); sb_printf(out, "const char *volatile _fl_ferd_%u = \"\";\n", id);
            emit_indent(cg, out); sb_printf(out, "FlStrBuf *volatile _fl_fero_%u = NULL;\n", id);
            emit_indent(cg, out); sb_printf(out, "FlTryFrame _fl_ff_%u;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.prev = _fl_try_top;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.saved_zone = _fl_cur_zone;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.saved_tmp = _fl_tmp_len;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_try_top = &_fl_ff_%u;\n", id);
            emit_indent(cg, out); sb_printf(out, "if (setjmp(_fl_ff_%u.env) == 0) {\n", id);
            if (tbuf.len > 0) sb_append_n(out, tbuf.data, tbuf.len);
            sb_free(&tbuf);
            cg->indent++; emit_indent(cg, out); sb_printf(out, "_fl_try_top = _fl_ff_%u.prev;\n", id); cg->indent--;
            emit_indent(cg, out); sb_append(out, "} else {\n"); cg->indent++;
            emit_indent(cg, out); sb_printf(out, "_fl_fth_%u = true;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ferd_%u = _fl_err_msg.data;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_fero_%u = _fl_err_msg.owner;\n", id);
            emit_indent(cg, out); sb_append(out, "_fl_err_msg = FL_STR(\"\");\n");
            emit_td_defers(cg, &td, out);
            emit_td_releases(cg, &td, out);
            td_free(&td);
            cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
            bool saved_in_fin = cg->in_finally; cg->in_finally = true;
            push_scope(cg);
            ok = gen_stmt_list(cg, &s->as.try_stmt.finally_body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg);
            cg->in_finally = saved_in_fin;
            if (!ok) return false;
            emit_indent(cg, out); sb_printf(out, "if (_fl_fth_%u) { FlStr _fl_fre_%u = { _fl_ferd_%u, _fl_fero_%u }; fl_throw(_fl_fre_%u); }\n", id, id, id, id, id);
            cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
            return true;
        }
        bool use_td = true;
        if (has_fin) {
            if (cg->finally_depth >= 64) { fl_error(s->file, s->line, s->col, "Too many nested 'finally' blocks"); cg->had_error = true; return false; }
            cg->finally_stack[cg->finally_depth++] = &s->as.try_stmt.finally_body;
            cg->try_depth++; /* account for outer _fl_ff_ frame */
        }

        TryDeferCtx td = {0};
        td.frame_id = id;
        td.entry_zone_depth = cg->zone_depth;
        StrBuf try_body_buf = {0};

        if (use_td) {
            if (cg->td_depth >= 64) { if (has_fin) { cg->finally_depth--; cg->try_depth--; } fl_error(s->file, s->line, s->col, "Too many nested defer/try blocks"); cg->had_error = true; return false; }
            cg->td_stack[cg->td_depth++] = &td;
        }
        cg->indent += 2;
        cg->try_depth++;
        if (cg->try_depth >= 64) {
            if (use_td) { cg->td_depth--; td_free(&td); }
            if (has_fin) { cg->finally_depth--; cg->try_depth--; }
            fl_error(s->file, s->line, s->col, "Too many nested 'try' blocks"); cg->had_error = true; return false;
        }
        cg->try_id_stack[cg->try_depth] = tid;
        push_scope(cg);
        bool ok = gen_stmt_list(cg, &s->as.try_stmt.try_body, &try_body_buf);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], &try_body_buf); }
        pop_scope(cg);
        cg->try_depth--;
        cg->indent -= 2;
        if (use_td) cg->td_depth--;
        if (!ok) { if (has_fin) { cg->finally_depth--; cg->try_depth--; } sb_free(&try_body_buf); td_free(&td); return false; }

        emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
        if (has_fin) {
            emit_indent(cg, out); sb_printf(out, "volatile bool _fl_fth_%u = false;\n", id);
            emit_indent(cg, out); sb_printf(out, "const char *volatile _fl_ferd_%u = \"\";\n", id);
            emit_indent(cg, out); sb_printf(out, "FlStrBuf *volatile _fl_fero_%u = NULL;\n", id);
            emit_indent(cg, out); sb_printf(out, "FlTryFrame _fl_ff_%u;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.prev = _fl_try_top;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.saved_zone = _fl_cur_zone;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ff_%u.saved_tmp = _fl_tmp_len;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_try_top = &_fl_ff_%u;\n", id);
            emit_indent(cg, out); sb_printf(out, "if (setjmp(_fl_ff_%u.env) == 0) {\n", id);
            cg->indent++;
        }
        if (td.hoist.len > 0) sb_append_n(out, td.hoist.data, td.hoist.len);
        emit_indent(cg, out); sb_printf(out, "FlTryFrame _fl_tf_%u;\n", id);
        emit_indent(cg, out); sb_printf(out, "_fl_tf_%u.prev = _fl_try_top;\n", id);
        emit_indent(cg, out); sb_printf(out, "_fl_tf_%u.saved_zone = _fl_cur_zone;\n", id);
        emit_indent(cg, out); sb_printf(out, "_fl_tf_%u.saved_tmp = _fl_tmp_len;\n", id);
        emit_indent(cg, out); sb_printf(out, "_fl_try_top = &_fl_tf_%u;\n", id);
        emit_indent(cg, out); sb_printf(out, "if (setjmp(_fl_tf_%u.env) == 0) {\n", id);
        if (try_body_buf.len > 0) sb_append_n(out, try_body_buf.data, try_body_buf.len);
        sb_free(&try_body_buf);
        cg->indent++;
        emit_indent(cg, out); sb_printf(out, "_fl_try_top = _fl_tf_%u.prev;\n", id);
        cg->indent--;
        emit_indent(cg, out); sb_append(out, "} else {\n");
        cg->indent++;
        emit_indent(cg, out); sb_printf(out, "FlStr _fl_se_%u = _fl_err_msg;\n", id);
        emit_indent(cg, out); sb_append(out, "_fl_err_msg = FL_STR(\"\");\n");
        emit_td_defers(cg, &td, out);
        emit_td_releases(cg, &td, out);
        td_free(&td);
        push_scope(cg);
        Type *t_err = fl_type_prim(TY_STR);
        char ecn[256];
        if (cg->td_depth > 0) snprintf(ecn, sizeof(ecn), "_fl_hv_%u_%s", ++cg->var_id, s->as.try_stmt.err_var);
        else snprintf(ecn, sizeof(ecn), "_fl_v_%s", s->as.try_stmt.err_var);
        const VarSym *evs = declare_var_ex(cg, s->as.try_stmt.err_var, ecn, t_err, false,
                                           s->file, s->as.try_stmt.err_line, s->as.try_stmt.err_col);
        if (!evs) { if (has_fin) { cg->finally_depth--; cg->try_depth--; } fl_type_free(t_err); pop_scope(cg); return false; }
        StrBuf err_rhs = {0};
        sb_printf(&err_rhs, "_fl_se_%u", id);
        emit_local_decl(cg, evs, t_err, &err_rhs, t_err, out);
        emit_indent(cg, out); sb_printf(out, "fl_str_release(_fl_se_%u);\n", id);
        sb_free(&err_rhs); fl_type_free(t_err);
        ok = gen_stmt_list(cg, &s->as.try_stmt.catch_body, out);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
        pop_scope(cg); cg->indent--;
        if (!ok) { if (has_fin) { cg->finally_depth--; cg->try_depth--; } return false; }
        emit_indent(cg, out); sb_append(out, "}\n");
        if (has_fin) {
            emit_indent(cg, out); sb_printf(out, "_fl_try_top = _fl_ff_%u.prev;\n", id);
            cg->indent--;
            emit_indent(cg, out); sb_append(out, "} else {\n");
            cg->indent++;
            emit_indent(cg, out); sb_printf(out, "_fl_fth_%u = true;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_ferd_%u = _fl_err_msg.data;\n", id);
            emit_indent(cg, out); sb_printf(out, "_fl_fero_%u = _fl_err_msg.owner;\n", id);
            emit_indent(cg, out); sb_append(out, "_fl_err_msg = FL_STR(\"\");\n");
            cg->indent--;
            emit_indent(cg, out); sb_append(out, "}\n");
            cg->finally_depth--;
            cg->try_depth--;
            bool saved_in_fin = cg->in_finally;
            cg->in_finally = true;
            push_scope(cg);
            ok = gen_stmt_list(cg, &s->as.try_stmt.finally_body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg);
            cg->in_finally = saved_in_fin;
            if (!ok) return false;
            emit_indent(cg, out); sb_printf(out, "if (_fl_fth_%u) { FlStr _fl_fre_%u = { _fl_ferd_%u, _fl_fero_%u }; fl_throw(_fl_fre_%u); }\n", id, id, id, id, id);
        }
        cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
        return true;
    }

    case STMT_REPEAT: {
        StrBuf cb = {0}; Type *ct = NULL;
        if (!gen_expr(cg, s->as.repeat_stmt.count, &cb, &ct, false, NULL)) { sb_free(&cb); return false; }
        if (!is_int_type(ct)) {
            char *cs = fl_type_to_str(ct);
            fl_error(s->as.repeat_stmt.count->file, s->as.repeat_stmt.count->line,
                     s->as.repeat_stmt.count->col, "'repeat' count must be an integer, got %s", cs);
            free(cs); fl_type_free(ct); sb_free(&cb); cg->had_error = true; return false;
        }
        fl_type_free(ct);
        unsigned int id = cg->tmp_id++;
        emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
        emit_indent(cg, out); sb_printf(out, "int64_t _fl_rn_%u = (int64_t)(%s);\n", id, cb.data); sb_free(&cb);
        emit_stmt_tm_drain(cg, out);
        emit_indent(cg, out); sb_printf(out, "for (int64_t _fl_ri_%u = 0; _fl_ri_%u < _fl_rn_%u; _fl_ri_%u++) {\n", id, id, id, id);
        cg->indent++;
        if (cg->loop_depth >= 64) { fl_error(s->file, s->line, s->col, "Too many nested loops"); cg->had_error = true; return false; }
        cg->loop_try_stack[cg->loop_depth] = cg->try_depth;
        cg->loop_finally_stack[cg->loop_depth] = cg->finally_depth;
        cg->loop_scope_stack[cg->loop_depth] = cg->scope_count;
        cg->loop_depth++;
        push_scope(cg);
        bool ok = gen_stmt_list(cg, &s->as.repeat_stmt.body, out);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
        pop_scope(cg); cg->loop_depth--; cg->indent--;
        if (!ok) return false;
        emit_indent(cg, out); sb_append(out, "}\n");
        cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
        return true;
    }

    case STMT_FOR: {
        if (cg->loop_depth >= 64) { fl_error(s->file, s->line, s->col, "Too many nested loops"); cg->had_error = true; return false; }
        if (s->as.for_stmt.is_each) {
            StrBuf ab = {0}; Type *at = NULL;
            bool fixed_by_ptr = false;
            const Type *pt = peek_lval_type(cg, s->as.for_stmt.start);
            if (pt && pt->kind == TY_FIXED_ARR) {
                if (!gen_lvalue_ptr_try_fixed(cg, s->as.for_stmt.start, &ab, &at)) { sb_free(&ab); return false; }
                fixed_by_ptr = true;
            } else {
                if (!gen_expr(cg, s->as.for_stmt.start, &ab, &at, false, NULL)) { sb_free(&ab); return false; }
            }
            if (at->kind != TY_LIST && at->kind != TY_FIXED_ARR) {
                char *as = fl_type_to_str(at);
                fl_error(s->as.for_stmt.start->file, s->as.for_stmt.start->line, s->as.for_stmt.start->col,
                         "'for ... in' expects a list or fixed array (or 'start..end' range), got %s", as);
                free(as); fl_type_free(at); sb_free(&ab); cg->had_error = true; return false;
            }
            if (at->kind == TY_LIST && fs_disallow(cg, s->file, s->line, s->col, "'for ... in list' is")) {
                fl_type_free(at); sb_free(&ab); return false;
            }
            unsigned int id = cg->tmp_id++;
            emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
            push_scope(cg); /* outer scope owns hidden iterable ref */
            if (at->kind == TY_LIST) {
                char fa_name[64];
                snprintf(fa_name, sizeof(fa_name), "_fl_fa_%u", id);
                if (!cg->freestanding) {
                    char hidden[64];
                    snprintf(hidden, sizeof(hidden), "<for_iter_%u>", id);
                    const VarSym *fvs = declare_var_ex(cg, hidden, fa_name, at, false, s->file, s->line, s->col);
                    emit_local_decl(cg, fvs, at, &ab, at, out);
                    emit_stmt_tm_drain(cg, out);
                } else {
                    char *ek = type_key(at->elem);
                    emit_indent(cg, out); sb_printf(out, "FlL_%s *%s = %s;\n", ek, fa_name, ab.data);
                    free(ek);
                }
                sb_free(&ab);
                emit_indent(cg, out); sb_printf(out, "for (size_t _fl_fi_%u = 0; _fl_fi_%u < %s->len; _fl_fi_%u++) {\n", id, id, fa_name, id);
            } else {
                int fidx = register_fixed_arr(cg, at);
                const char *fk = cg->farrs[fidx].key;
                if (fixed_by_ptr) {
                    emit_indent(cg, out);
                    if (cg->func_has_try || cg->td_depth > 0)
                        sb_printf(out, "Fl_%s *_fl_fa_%u = (Fl_%s *)(uintptr_t)(%s);\n", fk, id, fk, ab.data);
                    else
                        sb_printf(out, "Fl_%s *_fl_fa_%u = %s;\n", fk, id, ab.data);
                } else {
                    char fa_name[64];
                    snprintf(fa_name, sizeof(fa_name), "_fl_fa_%u", id);
                    if (!cg->freestanding && type_needs_arc(cg, at)) {
                        char hidden[64];
                        snprintf(hidden, sizeof(hidden), "<for_iter_%u>", id);
                        const VarSym *fvs = declare_var_ex(cg, hidden, fa_name, at, false, s->file, s->line, s->col);
                        emit_local_decl(cg, fvs, at, &ab, at, out);
                    } else {
                        emit_indent(cg, out); sb_printf(out, "Fl_%s %s = %s;\n", fk, fa_name, ab.data);
                    }
                }
                emit_stmt_tm_drain(cg, out);
                sb_free(&ab);
                emit_indent(cg, out); sb_printf(out, "for (size_t _fl_fi_%u = 0; _fl_fi_%u < (size_t)%lu; _fl_fi_%u++) {\n",
                                                id, id, (unsigned long)at->arr_len, id);
                if (strcmp(s->as.for_stmt.var, "_") == 0) {
                    cg->indent++; emit_indent(cg, out); sb_printf(out, "(void)_fl_fa_%u;\n", id); cg->indent--;
                }
            }
            cg->indent++;
            cg->loop_try_stack[cg->loop_depth] = cg->try_depth;
            cg->loop_scope_stack[cg->loop_depth] = cg->scope_count;
            cg->loop_depth++;
            push_scope(cg);
            if (s->as.for_stmt.idx_var && strcmp(s->as.for_stmt.idx_var, "_") != 0) {
                Type *t_idx = fl_type_prim(TY_INT);
                char icn[256];
                if (cg->td_depth > 0) snprintf(icn, sizeof(icn), "_fl_hv_%u_%s", ++cg->var_id, s->as.for_stmt.idx_var);
                else snprintf(icn, sizeof(icn), "_fl_v_%s", s->as.for_stmt.idx_var);
                const VarSym *ivs = declare_var_ex(cg, s->as.for_stmt.idx_var, icn, t_idx, false,
                                                   s->file, s->as.for_stmt.idx_line, s->as.for_stmt.idx_col);
                if (!ivs) { fl_type_free(t_idx); fl_type_free(at); pop_scope(cg); pop_scope(cg); cg->loop_depth--; cg->indent--; return false; }
                StrBuf idx_rhs = {0};
                sb_printf(&idx_rhs, "(int64_t)_fl_fi_%u", id);
                emit_local_decl(cg, ivs, t_idx, &idx_rhs, t_idx, out);
                sb_free(&idx_rhs); fl_type_free(t_idx);
            }
            if (strcmp(s->as.for_stmt.var, "_") != 0) {
                char cn[256];
                if (cg->td_depth > 0) snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, s->as.for_stmt.var);
                else snprintf(cn, sizeof(cn), "_fl_v_%s", s->as.for_stmt.var);
                const VarSym *vs = declare_var_ex(cg, s->as.for_stmt.var, cn, at->elem, false,
                                                  s->file, s->as.for_stmt.var_line, s->as.for_stmt.var_col);
                if (!vs) { fl_type_free(at); pop_scope(cg); pop_scope(cg); cg->loop_depth--; cg->indent--; return false; }
                StrBuf item_rhs = {0};
                if (at->kind == TY_LIST || fixed_by_ptr) sb_printf(&item_rhs, "_fl_fa_%u->data[_fl_fi_%u]", id, id);
                else sb_printf(&item_rhs, "_fl_fa_%u.data[_fl_fi_%u]", id, id);
                emit_local_decl(cg, vs, at->elem, &item_rhs, at->elem, out);
                sb_free(&item_rhs);
            }
            fl_type_free(at);
            bool ok = gen_stmt_list(cg, &s->as.for_stmt.body, out);
            if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
            pop_scope(cg); cg->loop_depth--; cg->indent--;
            if (!ok) { pop_scope(cg); return false; }
            emit_indent(cg, out); sb_append(out, "}\n");
            emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out);
            pop_scope(cg);
            cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
            return true;
        }

        StrBuf sb_start = {0}, sb_end = {0}, sb_step = {0}; Type *st = NULL, *et = NULL, *stept = NULL;
        if (!gen_expr(cg, s->as.for_stmt.start, &sb_start, &st, false, NULL) ||
            !gen_expr(cg, s->as.for_stmt.end, &sb_end, &et, false, NULL) ||
            (s->as.for_stmt.step && !gen_expr(cg, s->as.for_stmt.step, &sb_step, &stept, false, NULL))) {
            fl_type_free(st); fl_type_free(et); fl_type_free(stept);
            sb_free(&sb_start); sb_free(&sb_end); sb_free(&sb_step); return false;
        }
        if (!is_int_type(st) || !is_int_type(et) || (stept && !is_int_type(stept))) {
            fl_error(s->file, s->line, s->col, "'for' range bounds and step must be integers");
            fl_type_free(st); fl_type_free(et); fl_type_free(stept);
            sb_free(&sb_start); sb_free(&sb_end); sb_free(&sb_step); cg->had_error = true; return false;
        }
        fl_type_free(st); fl_type_free(et); fl_type_free(stept);

        unsigned int id = cg->tmp_id++;
        emit_indent(cg, out); sb_append(out, "{\n"); cg->indent++;
        emit_indent(cg, out); sb_printf(out, "int64_t _fl_fs_%u = (int64_t)(%s);\n", id, sb_start.data);
        emit_indent(cg, out); sb_printf(out, "int64_t _fl_fe_%u = (int64_t)(%s);\n", id, sb_end.data);
        char loop_cv[256];
        bool hoist_iter = (cg->td_depth > 0);
        if (hoist_iter) snprintf(loop_cv, sizeof(loop_cv), "_fl_fi_%u", id);
        else snprintf(loop_cv, sizeof(loop_cv), "_fl_v_%s", s->as.for_stmt.var);
        if (s->as.for_stmt.step) {
            emit_indent(cg, out); sb_printf(out, "int64_t _fl_fst_%u = (int64_t)(%s);\n", id, sb_step.data);
            emit_stmt_tm_drain(cg, out);
            if (!cg->freestanding) {
                cg->need_throw = true;
                emit_indent(cg, out); sb_printf(out, "if (_fl_fst_%u == 0) fl_throw(FL_STR(\"for loop step cannot be zero\"));\n", id);
            }
            emit_indent(cg, out);
            sb_printf(out, "for (int64_t %s = _fl_fs_%u; _fl_fst_%u > 0 ? (%s <= _fl_fe_%u) : (_fl_fst_%u < 0 ? (%s >= _fl_fe_%u) : false); %s += _fl_fst_%u) {\n",
                      loop_cv, id, id, loop_cv, id, id, loop_cv, id, loop_cv, id);
        } else {
            emit_stmt_tm_drain(cg, out);
            emit_indent(cg, out);
            sb_printf(out, "for (int64_t %s = _fl_fs_%u; %s <= _fl_fe_%u; %s++) {\n",
                      loop_cv, id, loop_cv, id, loop_cv);
        }
        sb_free(&sb_start); sb_free(&sb_end); sb_free(&sb_step);
        cg->indent++;
        cg->loop_try_stack[cg->loop_depth] = cg->try_depth;
        cg->loop_finally_stack[cg->loop_depth] = cg->finally_depth;
        cg->loop_scope_stack[cg->loop_depth] = cg->scope_count;
        cg->loop_depth++;
        push_scope(cg);
        Type *t_i = fl_type_prim(TY_INT);
        if (hoist_iter) {
            char cn[256];
            snprintf(cn, sizeof(cn), "_fl_hv_%u_%s", ++cg->var_id, s->as.for_stmt.var);
            const VarSym *vs = declare_var_ex(cg, s->as.for_stmt.var, cn, t_i, false,
                                              s->file, s->as.for_stmt.var_line, s->as.for_stmt.var_col);
            StrBuf iter_rhs = {0};
            sb_append(&iter_rhs, loop_cv);
            emit_local_decl(cg, vs, t_i, &iter_rhs, t_i, out);
            sb_free(&iter_rhs);
        } else {
            declare_var(cg, s->as.for_stmt.var, t_i, s->file, s->as.for_stmt.var_line, s->as.for_stmt.var_col);
        }
        fl_type_free(t_i);
        bool ok = gen_stmt_list(cg, &s->as.for_stmt.body, out);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
        pop_scope(cg); cg->loop_depth--; cg->indent--;
        if (!ok) return false;
        emit_indent(cg, out); sb_append(out, "}\n");
        cg->indent--; emit_indent(cg, out); sb_append(out, "}\n");
        return true;
    }

    case STMT_WHILE: {
        StrBuf cpre = {0}, cval = {0};
        unsigned int ctm = 0;
        if (!gen_cond_with_pre(cg, s->as.while_stmt.cond, "while", &cpre, &cval, &ctm)) {
            sb_free(&cpre); sb_free(&cval); return false;
        }
        if (!cg->freestanding) {
            emit_indent(cg, out); sb_append(out, "for (;;) {\n");
            cg->indent++;
            emit_indent(cg, out); sb_printf(out, "size_t _fl_tm_%u = _fl_tmp_len;\n", ctm);
            if (cpre.len > 0) sb_append_n(out, cpre.data, cpre.len);
            emit_indent(cg, out); sb_printf(out, "bool _fl_wc_%u = (%s);\n", ctm, cval.data);
            emit_indent(cg, out); sb_printf(out, "fl_tmp_drain(_fl_tm_%u);\n", ctm);
            emit_indent(cg, out); sb_printf(out, "if (!_fl_wc_%u) break;\n", ctm);
        } else {
            emit_indent(cg, out); sb_append(out, "while ("); sb_append_n(out, cval.data, cval.len); sb_append(out, ") {\n");
            cg->indent++;
        }
        sb_free(&cpre); sb_free(&cval);
        if (cg->loop_depth >= 64) { fl_error(s->file, s->line, s->col, "Too many nested loops"); cg->had_error = true; return false; }
        cg->loop_try_stack[cg->loop_depth] = cg->try_depth;
        cg->loop_finally_stack[cg->loop_depth] = cg->finally_depth;
        cg->loop_scope_stack[cg->loop_depth] = cg->scope_count;
        cg->loop_depth++;
        push_scope(cg);
        bool ok = gen_stmt_list(cg, &s->as.while_stmt.body, out);
        if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], out); }
        pop_scope(cg); cg->loop_depth--; cg->indent--;
        if (!ok) return false;
        emit_indent(cg, out); sb_append(out, "}\n");
        return true;
    }

    case STMT_EXPR: {
        StrBuf eb = {0}; Type *et = NULL;
        if (!gen_expr(cg, s->as.expr_stmt.expr, &eb, &et, true, NULL)) { sb_free(&eb); return false; }
        fl_type_free(et);
        emit_indent(cg, out); sb_printf(out, "%s;\n", eb.data); sb_free(&eb);
        return true;
    }
    }
    return false;
}

static bool stmt_is_terminator(const CodeGen *cg, const Stmt *s) {
    if (!s) return false;
    switch (s->kind) {
    case STMT_RETURN:
    case STMT_BREAK:
    case STMT_CONTINUE:
    case STMT_THROW:
    case STMT_STOP:
    case STMT_GOTO:
        return true;
    case STMT_EXPR:
        if (s->as.expr_stmt.expr && s->as.expr_stmt.expr->kind == EXPR_CALL &&
            s->as.expr_stmt.expr->as.call.type_arg_count == 0) {
            const char *cname = s->as.expr_stmt.expr->as.call.name;
            if (!lookup_var(cg, cname)) {
                const FuncDecl *fn = lookup_func(cg, cname);
                if (fn && fn->attrs.noreturn) return true;
                int ei = find_extern_idx(cg, cname);
                if (ei >= 0 && cg->prog->externs[ei].attrs.noreturn) return true;
            }
        }
        return false;
    default:
        return false;
    }
}

static bool gen_stmt_list(CodeGen *cg, const StmtList *list, StrBuf *out) {
    bool terminated = false;
    bool warned_unreach = false;
    for (size_t i = 0; i < list->count; i++) {
        const Stmt *s = list->items[i];
        if (s->kind == STMT_LABEL) {
            terminated = false;
            warned_unreach = false;
        } else if (terminated && !warned_unreach && s->kind != STMT_STATIC_ASSERT) {
            fl_warn(s->file, s->line, s->col, "Unreachable code");
            warned_unreach = true;
        }
        if (!gen_stmt(cg, s, out)) return false;
        if (!terminated && stmt_is_terminator(cg, s)) {
            terminated = true;
            warned_unreach = false;
        }
    }
    return true;
}

/* ---- Value Type Topological Emission (raw struct & fixed arrays [T; N]) ---- */

static void emit_value_type_deps(CodeGen *cg, const Type *t, StrBuf *out);

static bool expr_has_sizeof(const Expr *e) {
    if (!e) return false;
    switch (e->kind) {
    case EXPR_SIZEOF: return true;
    case EXPR_UNARY:  return expr_has_sizeof(e->as.unary.operand);
    case EXPR_BINARY: return expr_has_sizeof(e->as.binary.left) || expr_has_sizeof(e->as.binary.right);
    case EXPR_CAST:   return expr_has_sizeof(e->as.cast.expr);
    case EXPR_IS:     return expr_has_sizeof(e->as.is_expr.expr);
    default:          return false;
    }
}

static bool gen_const_c_expr(CodeGen *cg, const Expr *e, size_t max_const_idx, StrBuf *out, Type **out_type) {
    switch (e->kind) {
    case EXPR_INT: {
        uint64_t v = e->as.int_lit.val;
        if (e->as.int_lit.is_char) {
            sb_printf(out, "((uint8_t)%" PRIu64 "u)", v);
            *out_type = fl_type_prim(TY_U8);
        } else if (e->as.int_lit.is_u64) {
            sb_printf(out, "UINT64_C(%" PRIu64 ")", v);
            *out_type = fl_type_prim(TY_U64);
        } else {
            sb_printf(out, "INT64_C(%" PRId64 ")", (int64_t)v);
            *out_type = fl_type_prim(TY_INT);
        }
        return true;
    }
    case EXPR_BOOL:
        sb_append(out, e->as.bool_val ? "1" : "0");
        *out_type = fl_type_prim(TY_BOOL);
        return true;
    case EXPR_NULL:
        sb_append(out, "((void *)0)");
        *out_type = fl_type_prim(TY_PTR);
        return true;
    case EXPR_SIZEOF: {
        Type *tt = e->as.sizeof_expr.target_type;
        if (tt->kind == TY_NONE) {
            fl_error(e->file, e->line, e->col, "Cannot take sizeof(void)");
            cg->had_error = true; return false;
        }
        if (!resolve_type(cg, tt, e->file, e->line, e->col)) return false;
        if (tt->kind == TY_NONE) {
            fl_error(e->file, e->line, e->col, "Cannot take sizeof(void)");
            cg->had_error = true; return false;
        }
        char *ct = c_type_str(tt);
        sb_printf(out, "((int64_t)sizeof(%s))", ct);
        free(ct);
        *out_type = fl_type_prim(TY_INT);
        return true;
    }
    case EXPR_IDENT: {
        int ci = find_const_idx(cg, e->as.ident);
        if (ci < 0 || (size_t)ci >= max_const_idx) {
            fl_error(e->file, e->line, e->col, "static_assert expression must be a compile-time constant ('%s')", e->as.ident);
            cg->had_error = true; return false;
        }
        emit_const_val(cg, &cg->const_vals[ci], out);
        *out_type = fl_type_clone(cg->const_vals[ci].type);
        return true;
    }
    case EXPR_UNARY: {
        StrBuf ib = {0}; Type *it = NULL;
        if (!gen_const_c_expr(cg, e->as.unary.operand, max_const_idx, &ib, &it)) { sb_free(&ib); return false; }
        if (e->as.unary.op == TOK_MINUS && is_int_type(it)) sb_printf(out, "(-(%s))", ib.data);
        else if (e->as.unary.op == TOK_TILDE && is_int_type(it)) sb_printf(out, "(~(%s))", ib.data);
        else if (e->as.unary.op == TOK_KW_NOT && it->kind == TY_BOOL) sb_printf(out, "(!(%s))", ib.data);
        else {
            fl_error(e->file, e->line, e->col, "Invalid unary operator in static_assert");
            fl_type_free(it); sb_free(&ib); cg->had_error = true; return false;
        }
        sb_free(&ib); *out_type = it; return true;
    }
    case EXPR_CAST: {
        StrBuf ib = {0}; Type *it = NULL;
        if (!gen_const_c_expr(cg, e->as.cast.expr, max_const_idx, &ib, &it)) { sb_free(&ib); return false; }
        Type *tt = e->as.cast.target_type;
        if (!resolve_type(cg, tt, e->file, e->line, e->col) || !is_int_type(tt)) {
            fl_error(e->file, e->line, e->col, "Invalid cast in static_assert");
            fl_type_free(it); sb_free(&ib); cg->had_error = true; return false;
        }
        char *ct = c_type_str(tt);
        sb_printf(out, "((%s)(%s))", ct, ib.data);
        free(ct); fl_type_free(it); sb_free(&ib);
        *out_type = fl_type_clone(tt);
        return true;
    }
    case EXPR_BINARY: {
        StrBuf lb = {0}, rb = {0}; Type *lt = NULL, *rt = NULL;
        if (!gen_const_c_expr(cg, e->as.binary.left, max_const_idx, &lb, &lt) ||
            !gen_const_c_expr(cg, e->as.binary.right, max_const_idx, &rb, &rt)) {
            fl_type_free(lt); fl_type_free(rt); sb_free(&lb); sb_free(&rb); return false;
        }
        TokKind op = e->as.binary.op;
        if (op == TOK_KW_AND || op == TOK_KW_OR) {
            if (lt->kind != TY_BOOL || rt->kind != TY_BOOL) goto sa_bad;
            sb_printf(out, "((%s) %s (%s))", lb.data, op == TOK_KW_AND ? "&&" : "||", rb.data);
            *out_type = fl_type_prim(TY_BOOL);
        } else if (op == TOK_EQEQ || op == TOK_NEQ || op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
            if (!(is_int_type(lt) && is_int_type(rt)) && !(lt->kind == TY_BOOL && rt->kind == TY_BOOL && (op == TOK_EQEQ || op == TOK_NEQ)))
                goto sa_bad;
            const char *os = op == TOK_EQEQ ? "==" : op == TOK_NEQ ? "!=" : op == TOK_LT ? "<" : op == TOK_LE ? "<=" : op == TOK_GT ? ">" : ">=";
            sb_printf(out, "((%s) %s (%s))", lb.data, os, rb.data);
            *out_type = fl_type_prim(TY_BOOL);
        } else if (op == TOK_PLUS || op == TOK_MINUS || op == TOK_STAR || op == TOK_SLASH || op == TOK_PERCENT ||
                   op == TOK_AMP || op == TOK_PIPE || op == TOK_CARET || op == TOK_SHL || op == TOK_SHR) {
            if (!is_int_type(lt) || !is_int_type(rt)) goto sa_bad;
            const char *os = op == TOK_PLUS ? "+" : op == TOK_MINUS ? "-" : op == TOK_STAR ? "*"
                           : op == TOK_SLASH ? "/" : op == TOK_PERCENT ? "%"
                           : op == TOK_AMP ? "&" : op == TOK_PIPE ? "|" : op == TOK_CARET ? "^"
                           : op == TOK_SHL ? "<<" : ">>";
            sb_printf(out, "((%s) %s (%s))", lb.data, os, rb.data);
            TypeKind tk = (op == TOK_SHL || op == TOK_SHR) ? lt->kind : common_int_kind(lt, e->as.binary.left, rt, e->as.binary.right);
            *out_type = fl_type_prim(tk);
        } else {
        sa_bad:
            fl_error(e->file, e->line, e->col, "Invalid constant binary expression in static_assert");
            fl_type_free(lt); fl_type_free(rt); sb_free(&lb); sb_free(&rb);
            cg->had_error = true; return false;
        }
        fl_type_free(lt); fl_type_free(rt); sb_free(&lb); sb_free(&rb);
        return true;
    }
    default:
        fl_error(e->file, e->line, e->col, "Unsupported expression in static_assert");
        cg->had_error = true; return false;
    }
}

static bool check_static_assert(CodeGen *cg, const Expr *cond, const char *msg,
                                const char *file, int line, int col, size_t max_const_idx,
                                StrBuf *c_out, bool is_top_level) {
    if (!expr_has_sizeof(cond)) {
        ConstVal cv = {0};
        if (!eval_const_expr(cg, cond, max_const_idx, &cv)) return false;
        if (cv.type->kind != TY_BOOL) {
            char *cs = fl_type_to_str(cv.type);
            fl_error(file, line, col, "static_assert condition must be bool, got %s", cs);
            free(cs); fl_type_free(cv.type); free(cv.sval); cg->had_error = true; return false;
        }
        bool pass = cv.bval;
        fl_type_free(cv.type); free(cv.sval);
        if (!pass) {
            fl_error(file, line, col, "static_assert failed%s%s", (msg && msg[0]) ? ": " : "", (msg && msg[0]) ? msg : "");
            cg->had_error = true; return false;
        }
        return true;
    }
    StrBuf eb = {0}; Type *et = NULL;
    if (!gen_const_c_expr(cg, cond, max_const_idx, &eb, &et)) { sb_free(&eb); return false; }
    if (et->kind != TY_BOOL) {
        char *es = fl_type_to_str(et);
        fl_error(file, line, col, "static_assert condition must be bool, got %s", es);
        free(es); fl_type_free(et); sb_free(&eb); cg->had_error = true; return false;
    }
    fl_type_free(et);
    StrBuf *dst = is_top_level ? &cg->static_assert_buf : c_out;
    if (!is_top_level) emit_indent(cg, dst);
    if (msg && msg[0]) {
        sb_append(dst, "/* static_assert: ");
        for (const char *p = msg; *p; p++) sb_append_char(dst, (*p == '*' && p[1] == '/') ? ' ' : *p);
        sb_append(dst, " */ ");
    }
    sb_printf(dst, "typedef char _fl_sa_%u[(%s) ? 1 : -1] __attribute__((unused));\n", ++cg->sa_id, eb.data);
    sb_free(&eb);
    return true;
}

static bool validate_and_resolve_attrs(CodeGen *cg, FlAttrs *a, const char *decl_kind,
                                       bool is_method, bool is_generic, const Type *ret_type,
                                       size_t param_count, size_t max_const_idx) {
    bool is_fn = strcmp(decl_kind, "fn") == 0;
    bool is_ext = strcmp(decl_kind, "extern") == 0;
    bool is_glob = strcmp(decl_kind, "global") == 0;
    bool is_raw = strcmp(decl_kind, "raw struct") == 0 || strcmp(decl_kind, "raw union") == 0;
    if (a->abi != FL_ABI_DEFAULT) {
        if (!is_fn && !is_ext) {
            fl_error(a->file, a->line, a->col, "'@abi' is only allowed on 'fn', 'extern fn', and function types (not %s)", decl_kind);
            cg->had_error = true; return false;
        }
        cg->need_abi_macros = true;
    }
    if (a->has_align) {
        if (!is_fn && !is_glob && !is_raw) {
            fl_error(a->file, a->line, a->col, "'@align' is not allowed on %s", decl_kind);
            cg->had_error = true; return false;
        }
        ConstVal cv = {0};
        if (!eval_const_expr(cg, a->align_expr, max_const_idx, &cv)) return false;
        if (!is_int_type(cv.type)) {
            fl_error(a->file, a->line, a->col, "'@align' argument must be an integer constant");
            fl_type_free(cv.type); free(cv.sval); cg->had_error = true; return false;
        }
        bool neg = !is_unsigned_kind(cv.type->kind) && !cv.is_u64 && cv.ival < 0;
        uint64_t val = cv_to_u64(&cv);
        fl_type_free(cv.type); free(cv.sval);
        if (neg || val == 0 || (val & (val - 1u)) != 0) {
            fl_error(a->file, a->line, a->col, "'@align' value must be a positive power of 2");
            cg->had_error = true; return false;
        }
        a->align = val;
    }
    if (a->section) {
        if (!is_fn && !is_glob) {
            fl_error(a->file, a->line, a->col, "'@section' is only allowed on 'fn' and 'global' (not %s)", decl_kind);
            cg->had_error = true; return false;
        }
    }
    if (a->export_name) {
        if ((!is_fn && !is_glob && !is_ext) || is_method || is_generic) {
            fl_error(a->file, a->line, a->col, "'@export' is not allowed on %s%s%s",
                     is_generic ? "generic " : "", is_method ? "method " : "", decl_kind);
            cg->had_error = true; return false;
        }
    }
    if (a->noreturn) {
        if (!is_fn && !is_ext) {
            fl_error(a->file, a->line, a->col, "'@noreturn' is only allowed on 'fn' and 'extern fn' (not %s)", decl_kind);
            cg->had_error = true; return false;
        }
        if (ret_type && ret_type->kind != TY_NONE) {
            fl_error(a->file, a->line, a->col, "'@noreturn' function cannot have a return type");
            cg->had_error = true; return false;
        }
    }
    if (a->used) {
        if (!is_fn && !is_glob) {
            fl_error(a->file, a->line, a->col, "'@used' is only allowed on 'fn' and 'global' (not %s)", decl_kind);
            cg->had_error = true; return false;
        }
    }
    if (a->is_test) {
        if (cg->freestanding) {
            fl_error(a->file, a->line, a->col, "'@test' is not available in freestanding mode");
            cg->had_error = true; return false;
        }
        if (!is_fn || is_method || is_generic) {
            fl_error(a->file, a->line, a->col, "'@test' is only allowed on non-generic top-level 'fn' declarations");
            cg->had_error = true; return false;
        }
        if (param_count != 0) {
            fl_error(a->file, a->line, a->col, "'@test' function cannot take parameters");
            cg->had_error = true; return false;
        }
        if (ret_type && ret_type->kind != TY_NONE) {
            fl_error(a->file, a->line, a->col, "'@test' function cannot have a return type");
            cg->had_error = true; return false;
        }
    }
    return true;
}

static void emit_abi_macros(const CodeGen *cg, StrBuf *out) {
    if (!cg->need_abi_macros) return;
    if (cg->target_kind == FL_TARGET_UEFI_X64 || cg->target_kind == FL_TARGET_ELF_X64) {
        sb_append(out,
            "#define FL_ABI_MS __attribute__((ms_abi))\n"
            "#define FL_ABI_SYSV __attribute__((sysv_abi))\n\n");
    } else {
        sb_append(out,
            "#if defined(__x86_64__) || defined(_M_X64)\n"
            "#define FL_ABI_MS __attribute__((ms_abi))\n"
            "#define FL_ABI_SYSV __attribute__((sysv_abi))\n"
            "#else\n"
            "#define FL_ABI_MS\n"
            "#define FL_ABI_SYSV\n"
            "#endif\n\n");
    }
}

static void emit_u16_lits(const CodeGen *cg, StrBuf *out) {
    for (size_t i = 0; i < cg->u16_lit_count; i++) {
        sb_printf(out, "static const uint16_t _fl_u16_%lu[] = { ", (unsigned long)i);
        for (size_t j = 0; j < cg->u16_lits[i].unit_count; j++) {
            sb_printf(out, "0x%04Xu, ", (unsigned)cg->u16_lits[i].units[j]);
        }
        sb_append(out, "0u };\n");
    }
    if (cg->u16_lit_count > 0) sb_append(out, "\n");
}

static void emit_bit_intrinsics(const CodeGen *cg, StrBuf *out) {
    if (cg->need_clz64) sb_append(out,
        "static uint32_t fl_clz64(uint64_t x) {\n"
        "    if (x == 0) return 64u;\n"
        "    uint32_t n = 0;\n"
        "    if ((x >> 32) == 0) { n += 32u; x <<= 32; }\n"
        "    if ((x >> 48) == 0) { n += 16u; x <<= 16; }\n"
        "    if ((x >> 56) == 0) { n += 8u;  x <<= 8;  }\n"
        "    if ((x >> 60) == 0) { n += 4u;  x <<= 4;  }\n"
        "    if ((x >> 62) == 0) { n += 2u;  x <<= 2;  }\n"
        "    if ((x >> 63) == 0) { n += 1u; }\n"
        "    return n;\n}\n");
    if (cg->need_ctz64) sb_append(out,
        "static uint32_t fl_ctz64(uint64_t x) {\n"
        "    if (x == 0) return 64u;\n"
        "    uint32_t n = 0;\n"
        "    if ((x & UINT64_C(0xFFFFFFFF)) == 0) { n += 32u; x >>= 32; }\n"
        "    if ((x & UINT64_C(0xFFFF)) == 0)     { n += 16u; x >>= 16; }\n"
        "    if ((x & UINT64_C(0xFF)) == 0)       { n += 8u;  x >>= 8;  }\n"
        "    if ((x & UINT64_C(0xF)) == 0)        { n += 4u;  x >>= 4;  }\n"
        "    if ((x & UINT64_C(0x3)) == 0)        { n += 2u;  x >>= 2;  }\n"
        "    if ((x & UINT64_C(0x1)) == 0)        { n += 1u; }\n"
        "    return n;\n}\n");
    if (cg->need_popcnt64) sb_append(out,
        "static uint32_t fl_popcnt64(uint64_t x) { uint32_t c = 0; while (x) { x &= x - 1u; c++; } return c; }\n");
    if (cg->need_bswap16) sb_append(out,
        "static uint16_t fl_bswap16(uint16_t x) { return (uint16_t)(((uint16_t)(x << 8)) | ((uint16_t)(x >> 8))); }\n");
    if (cg->need_bswap32) sb_append(out,
        "static uint32_t fl_bswap32(uint32_t x) { return ((x & UINT32_C(0x000000FF)) << 24) | ((x & UINT32_C(0x0000FF00)) << 8) | ((x & UINT32_C(0x00FF0000)) >> 8) | ((x & UINT32_C(0xFF000000)) >> 24); }\n");
    if (cg->need_bswap64) sb_append(out,
        "static uint64_t fl_bswap64(uint64_t x) { return ((x & UINT64_C(0x00000000000000FF)) << 56) | ((x & UINT64_C(0x000000000000FF00)) << 40) | ((x & UINT64_C(0x0000000000FF0000)) << 24) | ((x & UINT64_C(0x00000000FF000000)) << 8) | ((x & UINT64_C(0x000000FF00000000)) >> 8) | ((x & UINT64_C(0x0000FF0000000000)) >> 24) | ((x & UINT64_C(0x00FF000000000000)) >> 40) | ((x & UINT64_C(0xFF00000000000000)) >> 56); }\n");
    if (cg->need_u16_len) {
        if (cg->freestanding)
            sb_append(out, "static int64_t fl_u16_len(const uint16_t *s) { int64_t n = 0; while (s[n] != 0) n++; return n; }\n");
        else
            sb_append(out, "static int64_t fl_u16_len(const uint16_t *s) { s = (const uint16_t *)fl_chk_ptr((void *)(uintptr_t)s, \"null pointer in u16_len\"); int64_t n = 0; while (s[n] != 0) n++; return n; }\n");
    }
}

static void emit_raw_struct_def(CodeGen *cg, int sidx, StrBuf *out) {
    if (sidx < 0 || cg->struct_emitted[sidx]) return;
    const StructDecl *st = &cg->structs[sidx];
    if (!st->is_raw) return;
    cg->struct_emitted[sidx] = true;
    for (size_t f = 0; f < st->field_count; f++) emit_value_type_deps(cg, st->fields[f].type, out);
    sb_append(out, st->is_union ? "union" : "struct");
    if (st->is_packed || st->attrs.has_align) {
        sb_append(out, " __attribute__((");
        if (st->is_packed) sb_append(out, "packed");
        if (st->is_packed && st->attrs.has_align) sb_append(out, ", ");
        if (st->attrs.has_align) sb_printf(out, "aligned(%" PRIu64 ")", st->attrs.align);
        sb_append(out, "))");
    }
    sb_printf(out, " FlR_%s {\n", st->name);
    if (st->field_count == 0) sb_append(out, "    uint8_t _fl_empty;\n");
    else {
        for (size_t f = 0; f < st->field_count; f++) {
            char *ct = c_type_str(st->fields[f].type);
            sb_printf(out, "    %s%s_fl_f_%s;\n", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", st->fields[f].name);
            free(ct);
        }
    }
    sb_append(out, "};\n\n");
}

static void emit_fixed_arr_def(CodeGen *cg, int fidx, StrBuf *out) {
    if (fidx < 0 || cg->farrs[fidx].emitted) return;
    cg->farrs[fidx].emitted = true;
    const Type *t = cg->farrs[fidx].type;
    emit_value_type_deps(cg, t->elem, out);
    char *ce = c_type_str(t->elem);
    sb_printf(out, "typedef struct { %s data[%lu]; } Fl_%s;\n",
              ce, (unsigned long)t->arr_len, cg->farrs[fidx].key);
    free(ce);
}

static void emit_tuple_def(CodeGen *cg, int tidx, StrBuf *out) {
    if (tidx < 0 || cg->tuples[tidx].emitted) return;
    cg->tuples[tidx].emitted = true;
    const Type *t = cg->tuples[tidx].type;
    for (size_t i = 0; i < t->param_count; i++) emit_value_type_deps(cg, t->params[i], out);
    sb_printf(out, "struct Fl_%s {\n", cg->tuples[tidx].key);
    for (size_t i = 0; i < t->param_count; i++) {
        char *ct = c_type_str(t->params[i]);
        sb_printf(out, "    %s%s_fl_t_%lu;\n", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", (unsigned long)i);
        free(ct);
    }
    sb_append(out, "};\n\n");
}

static int find_tuple_idx(const CodeGen *cg, const Type *t) {
    for (size_t i = 0; i < cg->tuple_count; i++) {
        if (fl_type_eq(cg->tuples[i].type, t)) return (int)i;
    }
    return -1;
}

static void emit_value_type_deps(CodeGen *cg, const Type *t, StrBuf *out) {
    if (!t) return;
    if (t->kind == TY_RAW_STRUCT) emit_raw_struct_def(cg, find_struct_idx(cg, t->name), out);
    else if (t->kind == TY_FIXED_ARR) emit_fixed_arr_def(cg, find_fixed_arr_idx(cg, t), out);
    else if (t->kind == TY_TUPLE) emit_tuple_def(cg, find_tuple_idx(cg, t), out);
}

/* ---- List / Map / Runtime Helpers Emission ---- */

static void emit_fixed_arr_at_impl(const CodeGen *cg, const FixedArrReg *fr, StrBuf *out) {
    if (!fr->need_at) return;
    char *ce = c_type_str(fr->type->elem);
    const char *k = fr->key;
    if (cg->freestanding) {
        sb_printf(out, "static %s *fl_fa_at_%s(Fl_%s *arr, int64_t idx) { return &arr->data[idx]; }\n", ce, k, k);
    } else {
        sb_printf(out,
            "static %s *fl_fa_at_%s(Fl_%s *arr, int64_t idx) {\n"
            "    if (idx < 0 || (uint64_t)idx >= UINT64_C(%lu))\n"
            "        fl_throw_fmt(\"fixed array index %%\" PRId64 \" out of bounds (length %lu)\", idx);\n"
            "    return &arr->data[idx];\n}\n\n",
            ce, k, k, (unsigned long)fr->type->arr_len, (unsigned long)fr->type->arr_len);
    }
    free(ce);
}

static char *list_cmp_fn_key(const Type *elem) {
    Type **ps = (Type **)fl_calloc(2, sizeof(Type *));
    ps[0] = fl_type_clone(elem);
    ps[1] = fl_type_clone(elem);
    Type *ft = fl_type_fn(ps, 2, fl_type_prim(TY_INT));
    char *k = type_key(ft);
    fl_type_free(ft);
    return k;
}

static void emit_list_proto(const ListReg *lr, StrBuf *out) {
    char *ce = c_type_str(lr->type->elem), *ip = c_items_ptr_str(lr->type->elem);
    const char *k = lr->key;
    if (lr->ops & LIST_OP_NEW)     sb_printf(out, "static FL_MAYBE_UNUSED FlL_%s *fl_lnew_%s(void);\n", k, k);
    if (lr->ops & LIST_OP_OF)      sb_printf(out, "static FlL_%s *fl_lof_%s(size_t n, %s items);\n", k, k, ip);
    if (lr->ops & LIST_OP_PUSH)    sb_printf(out, "static void fl_lpush_%s(FlL_%s *arr, %s val);\n", k, k, ce);
    if (lr->ops & LIST_OP_POP)     sb_printf(out, "static %s fl_lpop_%s(FlL_%s *arr);\n", ce, k, k);
    if (lr->ops & LIST_OP_AT)      sb_printf(out, "static %s *fl_lat_%s(FlL_%s *arr, int64_t idx);\n", ce, k, k);
    if (lr->ops & LIST_OP_SORT)    sb_printf(out, "static void fl_lsort_%s(FlL_%s *arr);\n", k, k);
    if (lr->ops & LIST_OP_SORT_BY) {
        char *fk = list_cmp_fn_key(lr->type->elem);
        sb_printf(out, "static void fl_lsort_by_%s(FlL_%s *arr, Fl_%s cmp);\n", k, k, fk);
        free(fk);
    }
    if (lr->ops & LIST_OP_REVERSE) sb_printf(out, "static void fl_lrev_%s(FlL_%s *arr);\n", k, k);
    if (lr->ops & LIST_OP_SLICE)   sb_printf(out, "static FlL_%s *fl_lslice_%s(FlL_%s *arr, int64_t s, int64_t e);\n", k, k, k);
    if (lr->ops & LIST_OP_CLEAR)   sb_printf(out, "static void fl_lclear_%s(FlL_%s *arr);\n", k, k);
    free(ce); free(ip);
}

static void emit_slot_visit(const CodeGen *cg, const Type *t, const char *expr, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    if (t->kind == TY_STR) sb_printf(out, "if ((%s).owner) visit((FlObj *)(%s).owner, ctx);", expr, expr);
    else if (t->kind == TY_IFACE) sb_printf(out, "if ((%s).obj) visit((%s).obj, ctx);", expr, expr);
    else if (is_managed_obj_kind(t->kind)) sb_printf(out, "if (%s) visit((FlObj *)(%s), ctx);", expr, expr);
    else {
        char *k = type_key(t);
        sb_printf(out, "fl_trace_%s(%s, visit, ctx);", k, expr);
        free(k);
    }
}

static void emit_slot_prom_copy(const CodeGen *cg, const Type *t, const char *dst, const char *src, StrBuf *out) {
    if (!type_needs_arc(cg, t)) { sb_printf(out, "%s = %s;", dst, src); return; }
    if (t->kind == TY_STR) {
        sb_printf(out, "if ((%s).owner) { FlStrBuf *_pb = (FlStrBuf *)fl_prom_edge(ctx, (FlObj *)(%s).owner); %s = (FlStr){ _pb->data, _pb }; } else { %s = %s; }",
                  src, src, dst, dst, src);
    } else if (t->kind == TY_IFACE) {
        sb_printf(out, "if ((%s).obj) { %s.obj = fl_prom_edge(ctx, (%s).obj); %s.vtbl = (%s).vtbl; } else { %s = %s; }",
                  src, dst, src, dst, src, dst, src);
    } else if (is_managed_obj_kind(t->kind)) {
        char *ct = c_type_str(t);
        sb_printf(out, "%s = (%s)fl_prom_edge(ctx, (FlObj *)(%s));", dst, ct, src);
        free(ct);
    } else {
        char *k = type_key(t);
        sb_printf(out, "%s = fl_prom_copy_%s(%s, ctx);", dst, k, src);
        free(k);
    }
}

static void emit_value_arc_proto(const CodeGen *cg, const Type *t, const char *k, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    sb_printf(out,
        "static inline FL_MAYBE_UNUSED void fl_retain_%s(Fl_%s v);\n"
        "static inline FL_MAYBE_UNUSED void fl_release_%s(Fl_%s v);\n"
        "static inline FL_MAYBE_UNUSED void fl_tmp_push_new_%s(Fl_%s v);\n"
        "static inline FL_MAYBE_UNUSED Fl_%s fl_assign_%s_val(Fl_%s ov, Fl_%s nv, FlZone *tz);\n"
        "static inline FL_MAYBE_UNUSED void fl_trace_%s(Fl_%s v, FlVisitFn visit, void *ctx);\n"
        "static inline FL_MAYBE_UNUSED Fl_%s fl_prom_copy_%s(Fl_%s src, FlPromCtx *ctx);\n",
        k, k, k, k, k, k, k, k, k, k, k, k, k, k, k);
}

static void emit_value_arc_impl(const CodeGen *cg, const Type *t, const char *k, StrBuf *out) {
    if (!type_needs_arc(cg, t)) return;
    sb_printf(out, "static inline void fl_retain_%s(Fl_%s v) {\n", k, k);
    if (t->kind == TY_FIXED_ARR) {
        sb_printf(out, "    for (size_t i = 0; i < (size_t)%lu; i++) { ", (unsigned long)t->arr_len);
        emit_arc_retain_val(cg, t->elem, "v.data[i]", out);
        sb_append(out, " }\n}\n");
    } else {
        for (size_t i = 0; i < t->param_count; i++) {
            char fld[32]; snprintf(fld, sizeof(fld), "v._fl_t_%lu", (unsigned long)i);
            if (type_needs_arc(cg, t->params[i])) { sb_append(out, "    "); emit_arc_retain_val(cg, t->params[i], fld, out); }
        }
        sb_append(out, "}\n");
    }

    sb_printf(out, "static inline void fl_release_%s(Fl_%s v) {\n", k, k);
    if (t->kind == TY_FIXED_ARR) {
        sb_printf(out, "    for (size_t i = 0; i < (size_t)%lu; i++) { ", (unsigned long)t->arr_len);
        emit_arc_release_val(cg, t->elem, "v.data[i]", out);
        sb_append(out, " }\n}\n");
    } else {
        for (size_t i = 0; i < t->param_count; i++) {
            char fld[32]; snprintf(fld, sizeof(fld), "v._fl_t_%lu", (unsigned long)i);
            if (type_needs_arc(cg, t->params[i])) { sb_append(out, "    "); emit_arc_release_val(cg, t->params[i], fld, out); }
        }
        sb_append(out, "}\n");
    }

    sb_printf(out, "static inline void fl_tmp_push_new_%s(Fl_%s v) {\n", k, k);
    if (t->kind == TY_FIXED_ARR) {
        sb_printf(out, "    for (size_t i = 0; i < (size_t)%lu; i++) { ", (unsigned long)t->arr_len);
        emit_arc_tmp_push_new_val(cg, t->elem, "v.data[i]", out);
        sb_append(out, " }\n}\n");
    } else {
        for (size_t i = 0; i < t->param_count; i++) {
            char fld[32]; snprintf(fld, sizeof(fld), "v._fl_t_%lu", (unsigned long)i);
            if (type_needs_arc(cg, t->params[i])) { sb_append(out, "    "); emit_arc_tmp_push_new_val(cg, t->params[i], fld, out); }
        }
        sb_append(out, "}\n");
    }

    sb_printf(out, "static inline Fl_%s fl_assign_%s_val(Fl_%s ov, Fl_%s nv, FlZone *tz) {\n"
                   "    FlPromCtx ctx = {0}; ctx.target_zone = tz; ctx.target_depth = tz ? tz->depth : 0;\n"
                   "    Fl_%s r = fl_prom_copy_%s(nv, &ctx);\n"
                   "    fl_prom_finish(&ctx);\n"
                   "    fl_release_%s(ov);\n"
                   "    return r;\n}\n", k, k, k, k, k, k, k);

    sb_printf(out, "static inline void fl_trace_%s(Fl_%s v, FlVisitFn visit, void *ctx) {\n", k, k);
    if (t->kind == TY_FIXED_ARR) {
        sb_printf(out, "    for (size_t i = 0; i < (size_t)%lu; i++) { ", (unsigned long)t->arr_len);
        emit_slot_visit(cg, t->elem, "v.data[i]", out);
        sb_append(out, " }\n}\n");
    } else {
        for (size_t i = 0; i < t->param_count; i++) {
            char fld[32]; snprintf(fld, sizeof(fld), "v._fl_t_%lu", (unsigned long)i);
            if (type_needs_arc(cg, t->params[i])) { sb_append(out, "    "); emit_slot_visit(cg, t->params[i], fld, out); sb_append(out, "\n"); }
        }
        sb_append(out, "}\n");
    }

    sb_printf(out, "static inline Fl_%s fl_prom_copy_%s(Fl_%s src, FlPromCtx *ctx) {\n    Fl_%s dst;\n", k, k, k, k);
    if (t->kind == TY_FIXED_ARR) {
        sb_printf(out, "    for (size_t i = 0; i < (size_t)%lu; i++) { ", (unsigned long)t->arr_len);
        emit_slot_prom_copy(cg, t->elem, "dst.data[i]", "src.data[i]", out);
        sb_append(out, " }\n    return dst;\n}\n\n");
    } else {
        for (size_t i = 0; i < t->param_count; i++) {
            char dfld[32], sfld[32];
            snprintf(dfld, sizeof(dfld), "dst._fl_t_%lu", (unsigned long)i);
            snprintf(sfld, sizeof(sfld), "src._fl_t_%lu", (unsigned long)i);
            sb_append(out, "    "); emit_slot_prom_copy(cg, t->params[i], dfld, sfld, out); sb_append(out, "\n");
        }
        sb_append(out, "    return dst;\n}\n\n");
    }
}

static void emit_list_impl(const CodeGen *cg, const ListReg *lr, StrBuf *out) {
    const Type *et = lr->type->elem;
    char *ce = c_type_str(et), *ip = c_items_ptr_str(et);
    const char *k = lr->key;
    bool managed = type_needs_arc(cg, et);
    bool can_cyc = type_can_cycle(cg, et);

    if (managed) {
        sb_printf(out, "static void fl_trace_L_%s(FlObj *o, FlVisitFn visit, void *ctx) {\n"
                       "    FlL_%s *arr = (FlL_%s *)o;\n"
                       "    for (size_t i = 0; i < arr->len; i++) { ", k, k, k);
        emit_slot_visit(cg, et, "arr->data[i]", out);
        sb_append(out, " }\n}\n");
    }
    sb_printf(out, "static void fl_drop_L_%s(FlObj *o) { FlL_%s *arr = (FlL_%s *)o; fl_aux_free(arr->data, arr->cap * sizeof(%s)); }\n", k, k, k, ce);
    sb_printf(out,
        "static void fl_copy_L_%s(FlObj *do_, const FlObj *so, FlPromCtx *ctx) {\n"
        "    FlL_%s *dst = (FlL_%s *)do_; const FlL_%s *src = (const FlL_%s *)so;\n"
        "    dst->len = src->len; dst->cap = src->len;\n"
        "    if (src->len == 0) { dst->data = NULL; return; }\n"
        "    dst->data = (%s *)fl_tier_alloc(src->len * sizeof(%s), ctx->target_zone);\n",
        k, k, k, k, k, ce, ce);
    if (managed) {
        sb_append(out, "    for (size_t i = 0; i < src->len; i++) { ");
        emit_slot_prom_copy(cg, et, "dst->data[i]", "src->data[i]", out);
        sb_append(out, " }\n");
    } else {
        sb_printf(out, "    memcpy(dst->data, src->data, src->len * sizeof(%s));\n", ce);
    }
    sb_append(out, "}\n");
    sb_printf(out, "static FL_MAYBE_UNUSED const FlTypeDesc fl_td_L_%s = { \"list_%s\", %s, %s%s, fl_drop_L_%s, fl_copy_L_%s, NULL };\n\n",
              k, k, can_cyc ? "true" : "false", managed ? "fl_trace_L_" : "NULL", managed ? k : "", k, k);

    if (lr->ops & LIST_OP_NEW) {
        sb_printf(out, "static FlL_%s *fl_lnew_%s(void) { FlL_%s *arr = (FlL_%s *)fl_obj_alloc(&fl_td_L_%s, sizeof(FlL_%s)); arr->data = NULL; arr->len = 0; arr->cap = 0; fl_tmp_push_new((FlObj *)arr); return arr; }\n\n", k, k, k, k, k, k);
    }
    if (lr->ops & LIST_OP_OF) {
        sb_printf(out, "static FlL_%s *fl_lof_%s(size_t n, %s items) { FlL_%s *arr = (FlL_%s *)fl_obj_alloc(&fl_td_L_%s, sizeof(FlL_%s)); arr->len = 0; arr->cap = 0; arr->data = NULL; if (n > 0) { arr->data = (%s *)fl_tier_alloc(n * sizeof(%s), arr->hdr.zone); ", k, k, ip, k, k, k, k, ce, ce);
        if (managed) {
            StrBuf zero_b = {0}; emit_arc_zero_val(cg, et, &zero_b);
            sb_append(out, "for (size_t i = 0; i < n; i++) arr->data[i] = ");
            emit_arc_assign_expr(cg, et, zero_b.data, "items[i]", "arr->hdr.zone", out);
            sb_append(out, "; ");
            sb_free(&zero_b);
        } else {
            sb_printf(out, "memcpy(arr->data, items, n * sizeof(%s)); ", ce);
        }
        sb_append(out, "arr->len = n; arr->cap = n; } fl_tmp_push_new((FlObj *)arr); return arr; }\n\n");
    }
    if (lr->ops & LIST_OP_PUSH) {
        sb_printf(out, "static void fl_lpush_%s(FlL_%s *arr, %s val) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in push\"); if (arr->len >= arr->cap) { size_t nc = arr->cap == 0 ? 8 : arr->cap * 2; arr->data = (%s *)fl_tier_realloc(arr->data, arr->cap * sizeof(%s), nc * sizeof(%s), arr->hdr.zone); arr->cap = nc; } arr->data[arr->len++] = ", k, k, ce, k, ce, ce, ce);
        if (managed) {
            StrBuf zero_b = {0}; emit_arc_zero_val(cg, et, &zero_b);
            emit_arc_assign_expr(cg, et, zero_b.data, "val", "arr->hdr.zone", out);
            sb_free(&zero_b);
        } else {
            sb_append(out, "val");
        }
        sb_append(out, "; }\n\n");
    }
    if (lr->ops & LIST_OP_POP) {
        sb_printf(out, "static %s fl_lpop_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in pop\"); if (arr->len == 0) fl_throw(FL_STR(\"cannot pop from empty list\")); %s v = arr->data[--arr->len]; ", ce, k, k, k, ce);
        if (managed) {
            sb_append(out, "arr->data[arr->len] = "); emit_arc_zero_val(cg, et, out); sb_append(out, "; ");
            emit_arc_tmp_push_new_val(cg, et, "v", out);
        }
        sb_append(out, " return v; }\n\n");
    }
    if (lr->ops & LIST_OP_AT) {
        sb_printf(out, "static %s *fl_lat_%s(FlL_%s *arr, int64_t idx) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list indexing\"); if (idx < 0 || (uint64_t)idx >= (uint64_t)arr->len) fl_throw_fmt(\"list index %%\" PRId64 \" out of bounds (length %%\" PRIu64 \")\", idx, (uint64_t)arr->len); return &arr->data[idx]; }\n\n", ce, k, k, k);
    }
    if (lr->ops & LIST_OP_SORT) {
        if (et->kind == TY_INT) {
            sb_printf(out, "static int fl_cmp_int(const void *pa, const void *pb) { int64_t a = *(const int64_t *)pa, b = *(const int64_t *)pb; return (a > b) - (a < b); }\n"
                           "static void fl_lsort_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in sort\"); if (arr->len > 1) qsort(arr->data, arr->len, sizeof(int64_t), fl_cmp_int); }\n\n", k, k, k);
        } else if (et->kind == TY_FLOAT) {
            sb_printf(out, "static int fl_cmp_float(const void *pa, const void *pb) { double a = *(const double *)pa, b = *(const double *)pb; return (a > b) - (a < b); }\n"
                           "static void fl_lsort_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in sort\"); if (arr->len > 1) qsort(arr->data, arr->len, sizeof(double), fl_cmp_float); }\n\n", k, k, k);
        } else if (et->kind == TY_STR) {
            sb_printf(out, "static int fl_cmp_str(const void *pa, const void *pb) { return strcmp(((const FlStr *)pa)->data, ((const FlStr *)pb)->data); }\n"
                           "static void fl_lsort_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in sort\"); if (arr->len > 1) qsort(arr->data, arr->len, sizeof(FlStr), fl_cmp_str); }\n\n", k, k, k);
        }
    }
    if (lr->ops & LIST_OP_SORT_BY) {
        char *fk = list_cmp_fn_key(et);
        sb_printf(out,
            "static void fl_lsift_%s(%s *d, size_t n, size_t root, Fl_%s cmp) {\n"
            "    for (;;) {\n"
            "        size_t largest = root, l = root * 2 + 1, r = root * 2 + 2;\n"
            "        if (l < n && cmp(d[l], d[largest]) > 0) largest = l;\n"
            "        if (r < n && cmp(d[r], d[largest]) > 0) largest = r;\n"
            "        if (largest == root) break;\n"
            "        %s tmp = d[root]; d[root] = d[largest]; d[largest] = tmp;\n"
            "        root = largest;\n"
            "    }\n}\n"
            "static void fl_lsort_by_%s(FlL_%s *arr, Fl_%s cmp) {\n"
            "    arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in sort_by\");\n"
            "    cmp = fl_chk_%s(cmp);\n"
            "    size_t n = arr->len;\n"
            "    if (n < 2) return;\n"
            "    for (size_t i = n / 2; i > 0; i--) fl_lsift_%s(arr->data, n, i - 1, cmp);\n"
            "    for (size_t end = n; end > 1; end--) {\n"
            "        %s tmp = arr->data[0]; arr->data[0] = arr->data[end - 1]; arr->data[end - 1] = tmp;\n"
            "        fl_lsift_%s(arr->data, end - 1, 0, cmp);\n"
            "    }\n}\n\n",
            k, ce, fk, ce, k, k, fk, k, fk, k, ce, k);
        free(fk);
    }
    if (lr->ops & LIST_OP_REVERSE) {
        sb_printf(out, "static void fl_lrev_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in reverse\"); for (size_t i = 0, j = arr->len; i + 1 < j; i++, j--) { %s t = arr->data[i]; arr->data[i] = arr->data[j - 1]; arr->data[j - 1] = t; } }\n\n", k, k, k, ce);
    }
    if (lr->ops & LIST_OP_SLICE) {
        sb_printf(out,
            "static FlL_%s *fl_lslice_%s(FlL_%s *arr, int64_t s, int64_t e) {\n"
            "    arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in slice\");\n"
            "    int64_t n = (int64_t)arr->len;\n"
            "    if (s < 0) { s += n; }\n    if (s < 0) { s = 0; }\n    if (s > n) { s = n; }\n"
            "    if (e < 0) { e += n; }\n    if (e < 0) { e = 0; }\n    if (e > n) { e = n; }\n"
            "    FlL_%s *res = (FlL_%s *)fl_obj_alloc(&fl_td_L_%s, sizeof(FlL_%s));\n"
            "    if (e > s) { size_t cnt = (size_t)(e - s); res->data = (%s *)fl_tier_alloc(cnt * sizeof(%s), res->hdr.zone); ",
            k, k, k, k, k, k, k, k, ce, ce);
        if (managed) {
            StrBuf zero_b = {0}; emit_arc_zero_val(cg, et, &zero_b);
            sb_append(out, "for (size_t i = 0; i < cnt; i++) res->data[i] = ");
            emit_arc_assign_expr(cg, et, zero_b.data, "arr->data[(size_t)s + i]", "res->hdr.zone", out);
            sb_append(out, "; ");
            sb_free(&zero_b);
        } else {
            sb_printf(out, "memcpy(res->data, arr->data + (size_t)s, cnt * sizeof(%s)); ", ce);
        }
        sb_append(out, "res->len = cnt; res->cap = cnt; }\n    fl_tmp_push_new((FlObj *)res); return res;\n}\n\n");
    }
    if (lr->ops & LIST_OP_CLEAR) {
        sb_printf(out, "static void fl_lclear_%s(FlL_%s *arr) { arr = (FlL_%s *)fl_chk_ptr((void *)arr, \"null list in clear\"); ", k, k, k);
        if (managed) {
            sb_append(out, "if (arr->hdr.rc != FL_RC_ZONE) { for (size_t i = 0; i < arr->len; i++) { ");
            emit_arc_release_val(cg, et, "arr->data[i]", out);
            sb_append(out, " arr->data[i] = "); emit_arc_zero_val(cg, et, out);
            sb_append(out, "; } } ");
        }
        sb_append(out, "arr->len = 0; }\n\n");
    }
    free(ce); free(ip);
}

static void emit_map_proto(const MapReg *mr, StrBuf *out) {
    char *ck = c_type_str(mr->type->key), *cv = c_type_str(mr->type->elem), *kk = type_key(mr->type->key);
    const char *k = mr->key;
    if (mr->ops & MAP_OP_NEW)   sb_printf(out, "static Fl_%s *fl_mnew_%s(void);\n", k, k);
    if (mr->ops & MAP_OP_SET)   sb_printf(out, "static void fl_mset_%s(Fl_%s *m, %s key, %s val);\n", k, k, ck, cv);
    if (mr->ops & MAP_OP_GET)   sb_printf(out, "static %s *fl_mget_%s(Fl_%s *m, %s key);\n", cv, k, k, ck);
    if (mr->ops & MAP_OP_HAS)   sb_printf(out, "static bool fl_mhas_%s(Fl_%s *m, %s key);\n", k, k, ck);
    if (mr->ops & MAP_OP_DEL)   sb_printf(out, "static bool fl_mdel_%s(Fl_%s *m, %s key);\n", k, k, ck);
    if (mr->ops & MAP_OP_KEYS)  sb_printf(out, "static FlL_%s *fl_mkeys_%s(Fl_%s *m);\n", kk, k, k);
    if (mr->ops & MAP_OP_CLEAR) sb_printf(out, "static void fl_mclear_%s(Fl_%s *m);\n", k, k);
    free(ck); free(cv); free(kk);
}

static void emit_map_impl(const CodeGen *cg, const MapReg *mr, StrBuf *out) {
    bool is_str_key = (mr->type->key->kind == TY_STR);
    const Type *kt = mr->type->key, *vt = mr->type->elem;
    bool val_managed = type_needs_arc(cg, vt);
    bool any_managed = is_str_key || val_managed;
    bool can_cyc = type_can_cycle(cg, vt);
    char *ck = c_type_str(kt), *cv = c_type_str(vt), *kk = type_key(kt);
    const char *k = mr->key;
    unsigned int ops = mr->ops;

    if (any_managed) {
        sb_printf(out, "static void fl_trace_M_%s(FlObj *o, FlVisitFn visit, void *ctx) {\n    Fl_%s *m = (Fl_%s *)o;\n    for (size_t i = 0; i < m->cap; i++) if (m->entries[i].state == 1) { ", k, k, k);
        if (is_str_key) { emit_slot_visit(cg, kt, "m->entries[i].key", out); sb_append(out, " "); }
        if (val_managed) emit_slot_visit(cg, vt, "m->entries[i].val", out);
        sb_append(out, " }\n}\n");
    }
    sb_printf(out, "static void fl_drop_M_%s(FlObj *o) { Fl_%s *m = (Fl_%s *)o; fl_aux_free(m->entries, m->cap * sizeof(FlE_%s)); }\n", k, k, k, k);
    sb_printf(out,
        "static void fl_copy_M_%s(FlObj *do_, const FlObj *so, FlPromCtx *ctx) {\n"
        "    Fl_%s *dst = (Fl_%s *)do_; const Fl_%s *src = (const Fl_%s *)so;\n"
        "    dst->len = src->len; dst->used = src->used; dst->cap = src->cap;\n"
        "    if (src->cap == 0) { dst->entries = NULL; return; }\n"
        "    dst->entries = (FlE_%s *)fl_tier_calloc(src->cap, sizeof(FlE_%s), ctx->target_zone);\n",
        k, k, k, k, k, k, k);
    if (any_managed) {
        sb_append(out, "    for (size_t i = 0; i < src->cap; i++) { dst->entries[i].state = src->entries[i].state; if (src->entries[i].state == 1) { ");
        emit_slot_prom_copy(cg, kt, "dst->entries[i].key", "src->entries[i].key", out);
        sb_append(out, " ");
        emit_slot_prom_copy(cg, vt, "dst->entries[i].val", "src->entries[i].val", out);
        sb_append(out, " } }\n");
    } else {
        sb_printf(out, "    memcpy(dst->entries, src->entries, src->cap * sizeof(FlE_%s));\n", k);
    }
    sb_append(out, "}\n");
    sb_printf(out, "static FL_MAYBE_UNUSED const FlTypeDesc fl_td_M_%s = { \"map_%s\", %s, %s%s, fl_drop_M_%s, fl_copy_M_%s, NULL };\n\n",
              k, k, can_cyc ? "true" : "false", any_managed ? "fl_trace_M_" : "NULL", any_managed ? k : "", k, k);

    if (ops & (MAP_OP_SET | MAP_OP_GET | MAP_OP_HAS | MAP_OP_DEL)) {
        if (is_str_key) sb_printf(out, "static uint64_t fl_mhash_%s(FlStr s) { uint64_t h = UINT64_C(14695981039346656037); for (const unsigned char *p = (const unsigned char *)s.data; *p; p++) { h ^= (uint64_t)*p; h *= UINT64_C(1099511628211); } return h; }\n\n", k);
        else sb_printf(out, "static uint64_t fl_mhash_%s(int64_t v) { uint64_t x = (uint64_t)v; x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9); x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb); return x ^ (x >> 31); }\n\n", k);
    }
    if (ops & MAP_OP_NEW) sb_printf(out, "static Fl_%s *fl_mnew_%s(void) { Fl_%s *m = (Fl_%s *)fl_obj_alloc(&fl_td_M_%s, sizeof(Fl_%s)); m->entries = NULL; m->len = 0; m->used = 0; m->cap = 0; fl_tmp_push_new((FlObj *)m); return m; }\n\n", k, k, k, k, k, k);
    if (ops & MAP_OP_SET) {
        const char *eq = is_str_key ? "strcmp(m->entries[i].key.data, key.data) == 0" : "m->entries[i].key == key";
        sb_printf(out,
            "static void fl_mgrow_%s(Fl_%s *m, size_t nc) { FlE_%s *old = m->entries; size_t oc = m->cap; m->entries = (FlE_%s *)fl_tier_calloc(nc, sizeof(FlE_%s), m->hdr.zone); m->cap = nc; m->used = 0; size_t mask = nc - 1; for (size_t o = 0; o < oc; o++) if (old[o].state == 1) { size_t i = (size_t)fl_mhash_%s(old[o].key) & mask; while (m->entries[i].state == 1) i = (i + 1) & mask; m->entries[i] = old[o]; m->used++; } fl_tier_free(old, oc * sizeof(FlE_%s), m->hdr.zone); }\n"
            "static void fl_mset_%s(Fl_%s *m, %s key, %s val) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map write\"); if (m->cap == 0) fl_mgrow_%s(m, 16); else if ((m->used + 1) * 10 >= m->cap * 6) fl_mgrow_%s(m, m->len * 2 < m->cap ? m->cap : m->cap * 2); size_t mask = m->cap - 1, i = (size_t)fl_mhash_%s(key) & mask, fd = m->cap; for (;;) { if (m->entries[i].state == 0) { size_t s = fd < m->cap ? fd : i; if (m->entries[s].state == 0) m->used++; m->entries[s].state = 1; m->entries[s].key = ",
            k, k, k, k, k, k, k, k, k, ck, cv, k, k, k, k);
        if (is_str_key) sb_append(out, "fl_assign_str_val(FL_STR(\"\"), key, m->hdr.zone)");
        else sb_append(out, "key");
        sb_append(out, "; m->entries[s].val = ");
        if (val_managed) {
            StrBuf zero_b = {0}; emit_arc_zero_val(cg, vt, &zero_b);
            emit_arc_assign_expr(cg, vt, zero_b.data, "val", "m->hdr.zone", out);
            sb_free(&zero_b);
        } else sb_append(out, "val");
        sb_printf(out, "; m->len++; return; } if (m->entries[i].state == 1 && (%s)) { m->entries[i].val = ", eq);
        if (val_managed) emit_arc_assign_expr(cg, vt, "m->entries[i].val", "val", "m->hdr.zone", out);
        else sb_append(out, "val");
        sb_append(out, "; return; } if (m->entries[i].state == 2 && fd == m->cap) fd = i; i = (i + 1) & mask; } }\n\n");
    }
    if (ops & (MAP_OP_GET | MAP_OP_HAS | MAP_OP_DEL)) {
        const char *eq = is_str_key ? "strcmp(m->entries[i].key.data, key.data) == 0" : "m->entries[i].key == key";
        sb_printf(out, "static size_t fl_mfind_%s(Fl_%s *m, %s key) { if (m->cap == 0 || m->len == 0) return m->cap; size_t mask = m->cap - 1, i = (size_t)fl_mhash_%s(key) & mask; for (;;) { if (m->entries[i].state == 0) return m->cap; if (m->entries[i].state == 1 && (%s)) return i; i = (i + 1) & mask; } }\n\n", k, k, ck, k, eq);
    }
    if (ops & MAP_OP_GET) {
        if (is_str_key) sb_printf(out, "static %s *fl_mget_%s(Fl_%s *m, FlStr key) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map read\"); size_t i = fl_mfind_%s(m, key); if (i == m->cap) fl_throw_fmt(\"map key not found: '%%s'\", key.data); return &m->entries[i].val; }\n\n", cv, k, k, k, k);
        else sb_printf(out, "static %s *fl_mget_%s(Fl_%s *m, int64_t key) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map read\"); size_t i = fl_mfind_%s(m, key); if (i == m->cap) fl_throw_fmt(\"map key not found: %%\" PRId64, key); return &m->entries[i].val; }\n\n", cv, k, k, k, k);
    }
    if (ops & MAP_OP_HAS) sb_printf(out, "static bool fl_mhas_%s(Fl_%s *m, %s key) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map in has\"); return fl_mfind_%s(m, key) != m->cap; }\n\n", k, k, ck, k, k);
    if (ops & MAP_OP_DEL) {
        sb_printf(out, "static bool fl_mdel_%s(Fl_%s *m, %s key) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map in del\"); size_t i = fl_mfind_%s(m, key); if (i == m->cap) return false; ", k, k, ck, k, k);
        if (any_managed) {
            sb_append(out, "if (m->hdr.rc != FL_RC_ZONE) { ");
            if (is_str_key) sb_append(out, "fl_str_release(m->entries[i].key); m->entries[i].key = FL_STR(\"\"); ");
            if (val_managed) { emit_arc_release_val(cg, vt, "m->entries[i].val", out); sb_append(out, " m->entries[i].val = "); emit_arc_zero_val(cg, vt, out); sb_append(out, "; "); }
            sb_append(out, "} ");
        }
        sb_append(out, "m->entries[i].state = 2; m->len--; return true; }\n\n");
    }
    if (ops & MAP_OP_KEYS) sb_printf(out, "static FlL_%s *fl_mkeys_%s(Fl_%s *m) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map in keys\"); FlL_%s *res = fl_lnew_%s(); for (size_t i = 0; i < m->cap; i++) if (m->entries[i].state == 1) fl_lpush_%s(res, m->entries[i].key); return res; }\n\n", kk, k, k, k, kk, kk, kk);
    if (ops & MAP_OP_CLEAR) {
        sb_printf(out, "static void fl_mclear_%s(Fl_%s *m) { m = (Fl_%s *)fl_chk_ptr((void *)m, \"null map in clear\"); if (m->entries) { ", k, k, k);
        if (any_managed) {
            sb_append(out, "if (m->hdr.rc != FL_RC_ZONE) { for (size_t i = 0; i < m->cap; i++) if (m->entries[i].state == 1) { ");
            if (is_str_key) sb_append(out, "fl_str_release(m->entries[i].key); ");
            if (val_managed) emit_arc_release_val(cg, vt, "m->entries[i].val", out);
            sb_append(out, " } } ");
        }
        sb_printf(out, "memset(m->entries, 0, m->cap * sizeof(FlE_%s)); } m->len = 0; m->used = 0; }\n\n", k);
    }
    free(ck); free(cv); free(kk);
}

static void emit_extern_includes(const CodeGen *cg, StrBuf *out) {
    for (size_t i = 0; i < cg->prog->extern_count; i++) {
        const char *hdr = cg->prog->externs[i].header;
        if (!hdr) continue;
        bool dup = false;
        for (size_t j = 0; j < i; j++) {
            if (cg->prog->externs[j].header && strcmp(cg->prog->externs[j].header, hdr) == 0) { dup = true; break; }
        }
        if (!dup) sb_printf(out, "#include <%s>\n", hdr);
    }
}

static void emit_decl_attrs(const FlAttrs *a, StrBuf *out) {
    if (a->abi == FL_ABI_MS) sb_append(out, "FL_ABI_MS ");
    else if (a->abi == FL_ABI_SYSV) sb_append(out, "FL_ABI_SYSV ");
    if (a->noreturn) sb_append(out, "__attribute__((noreturn)) ");
    if (a->used) sb_append(out, "__attribute__((used)) ");
    if (a->has_align) sb_printf(out, "__attribute__((aligned(%" PRIu64 "))) ", a->align);
    if (a->section) {
        sb_append(out, "__attribute__((section(\"");
        sb_append_cstr_body(out, a->section, strlen(a->section), false);
        sb_append(out, "\"))) ");
    }
}

static void emit_extern_protos(const CodeGen *cg, StrBuf *out) {
    bool any = false;
    for (size_t i = 0; i < cg->prog->extern_count; i++) {
        const ExternDecl *ex = &cg->prog->externs[i];
        if (ex->header) continue;
        char *rt = (!cg->freestanding && ex->ret_type->kind == TY_STR) ? fl_strdup_n("const char *", 12) : c_type_str(ex->ret_type);
        sb_append(out, "extern ");
        emit_decl_attrs(&ex->attrs, out);
        sb_printf(out, "%s%s", rt, rt[strlen(rt) - 1] == '*' ? "" : " ");
        emit_extern_cname(ex, out);
        sb_append_char(out, '(');
        free(rt);
        if (ex->param_count == 0) sb_append(out, "void");
        else for (size_t p = 0; p < ex->param_count; p++) {
            if (p > 0) sb_append(out, ", ");
            char *pt = (!cg->freestanding && ex->params[p].type->kind == TY_STR) ? fl_strdup_n("const char *", 12) : c_type_str(ex->params[p].type);
            sb_append(out, pt); free(pt);
        }
        sb_append(out, ");\n"); any = true;
    }
    if (any) sb_append(out, "\n");
}

static void emit_fntype_typedefs(const CodeGen *cg, StrBuf *out) {
    for (size_t i = 0; i < cg->fntype_count; i++) {
        const Type *ft = cg->fntypes[i].type;
        char *rt = c_type_str(ft->elem);
        const char *abi = ft->abi == FL_ABI_MS ? "FL_ABI_MS " : (ft->abi == FL_ABI_SYSV ? "FL_ABI_SYSV " : "");
        sb_printf(out, "typedef %s (%s*Fl_%s)(", rt, abi, cg->fntypes[i].key);
        free(rt);
        if (ft->param_count == 0) sb_append(out, "void");
        else for (size_t p = 0; p < ft->param_count; p++) {
            if (p > 0) sb_append(out, ", ");
            char *pt = c_type_str(ft->params[p]);
            sb_append(out, pt);
            free(pt);
        }
        sb_append(out, ");\n");
    }
    if (cg->fntype_count > 0) sb_append(out, "\n");
}

static void emit_globals(const CodeGen *cg, StrBuf *out) {
    for (size_t i = 0; i < cg->prog->global_count; i++) {
        const GlobalDecl *gd = &cg->prog->globals[i];
        char *ct = c_type_str(gd->ann_type);
        if (!gd->attrs.export_name) sb_append(out, "static ");
        emit_decl_attrs(&gd->attrs, out);
        sb_printf(out, "%s%s", ct, ct[strlen(ct) - 1] == '*' ? "" : " ");
        emit_global_cname(gd, out);
        sb_append(out, " = ");
        free(ct);
        if (cg->global_has_init[i]) emit_const_val(cg, &cg->global_inits[i], out);
        else if (gd->ann_type->kind == TY_STR) sb_append(out, cg->freestanding ? "\"\"" : "{ \"\", NULL }");
        else if (gd->ann_type->kind == TY_PTR || gd->ann_type->kind == TY_TPTR || gd->ann_type->kind == TY_FN || gd->ann_type->kind == TY_STRUCT || gd->ann_type->kind == TY_LIST || gd->ann_type->kind == TY_MAP) sb_append(out, "0");
        else sb_append(out, "{0}");
        sb_append(out, ";\n");
    }
    if (cg->prog->global_count > 0) sb_append(out, "\n");
}

static void emit_fn_sig(const CodeGen *cg, const FuncDecl *fn, const StructDecl *owner, StrBuf *out);

static void emit_json_runtime(StrBuf *out) {
    sb_append(out,
        "typedef enum {\n"
        "    FL_JSON_NULL = 0, FL_JSON_BOOL, FL_JSON_NUMBER,\n"
        "    FL_JSON_STRING, FL_JSON_ARRAY, FL_JSON_OBJECT\n"
        "} FlJsonKind;\n"
        "typedef struct FlJsonEntry { FlStr key; FlJson *val; } FlJsonEntry;\n"
        "struct FlJson {\n"
        "    FlObj hdr;\n"
        "    FlJsonKind kind;\n"
        "    bool is_int;\n"
        "    bool bval;\n"
        "    int64_t ival;\n"
        "    double fval;\n"
        "    FlStr sval;\n"
        "    FlJson **items;\n"
        "    FlJsonEntry *entries;\n"
        "    size_t len;\n"
        "    size_t cap;\n"
        "};\n\n"
        "static void fl_trace_json(FlObj *o, FlVisitFn visit, void *ctx) {\n"
        "    FlJson *j = (FlJson *)o;\n"
        "    if (j->kind == FL_JSON_STRING) { if (j->sval.owner) visit((FlObj *)j->sval.owner, ctx); }\n"
        "    else if (j->kind == FL_JSON_ARRAY) { for (size_t i = 0; i < j->len; i++) if (j->items[i]) visit((FlObj *)j->items[i], ctx); }\n"
        "    else if (j->kind == FL_JSON_OBJECT) { for (size_t i = 0; i < j->len; i++) { if (j->entries[i].key.owner) visit((FlObj *)j->entries[i].key.owner, ctx); if (j->entries[i].val) visit((FlObj *)j->entries[i].val, ctx); } }\n"
        "}\n"
        "static void fl_drop_json(FlObj *o) {\n"
        "    FlJson *j = (FlJson *)o;\n"
        "    if (j->kind == FL_JSON_ARRAY) fl_aux_free(j->items, j->cap * sizeof(FlJson *));\n"
        "    else if (j->kind == FL_JSON_OBJECT) fl_aux_free(j->entries, j->cap * sizeof(FlJsonEntry));\n"
        "}\n"
        "static void fl_copy_json(FlObj *do_, const FlObj *so, FlPromCtx *ctx) {\n"
        "    FlJson *d = (FlJson *)do_; const FlJson *s = (const FlJson *)so;\n"
        "    d->kind = s->kind; d->is_int = s->is_int; d->bval = s->bval; d->ival = s->ival; d->fval = s->fval;\n"
        "    d->sval = FL_STR(\"\"); d->items = NULL; d->entries = NULL; d->len = s->len; d->cap = s->len;\n"
        "    if (s->kind == FL_JSON_STRING) {\n"
        "        if (s->sval.owner) { FlStrBuf *pb = (FlStrBuf *)fl_prom_edge(ctx, (FlObj *)s->sval.owner); d->sval = (FlStr){ pb->data, pb }; }\n"
        "        else d->sval = s->sval;\n"
        "    } else if (s->kind == FL_JSON_ARRAY && s->len > 0) {\n"
        "        d->items = (FlJson **)fl_tier_alloc(s->len * sizeof(FlJson *), ctx->target_zone);\n"
        "        for (size_t i = 0; i < s->len; i++) d->items[i] = (FlJson *)fl_prom_edge(ctx, (FlObj *)s->items[i]);\n"
        "    } else if (s->kind == FL_JSON_OBJECT && s->len > 0) {\n"
        "        d->entries = (FlJsonEntry *)fl_tier_alloc(s->len * sizeof(FlJsonEntry), ctx->target_zone);\n"
        "        for (size_t i = 0; i < s->len; i++) {\n"
        "            if (s->entries[i].key.owner) { FlStrBuf *kb = (FlStrBuf *)fl_prom_edge(ctx, (FlObj *)s->entries[i].key.owner); d->entries[i].key = (FlStr){ kb->data, kb }; }\n"
        "            else d->entries[i].key = s->entries[i].key;\n"
        "            d->entries[i].val = (FlJson *)fl_prom_edge(ctx, (FlObj *)s->entries[i].val);\n"
        "        }\n"
        "    }\n"
        "}\n"
        "static const FlTypeDesc fl_td_json = { \"Json\", true, fl_trace_json, fl_drop_json, fl_copy_json, NULL };\n\n");
    sb_append(out,
        "static FlJson *fl_json_alloc(FlJsonKind k) {\n"
        "    FlJson *j = (FlJson *)fl_obj_alloc(&fl_td_json, sizeof(FlJson));\n"
        "    j->kind = k; j->sval = FL_STR(\"\"); fl_tmp_push_new((FlObj *)j); return j;\n}\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_null(void) { return fl_json_alloc(FL_JSON_NULL); }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_bool(bool b) { FlJson *j = fl_json_alloc(FL_JSON_BOOL); j->bval = b; return j; }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_int(int64_t n) { FlJson *j = fl_json_alloc(FL_JSON_NUMBER); j->is_int = true; j->ival = n; j->fval = (double)n; return j; }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_float(double x) { FlJson *j = fl_json_alloc(FL_JSON_NUMBER); j->is_int = false; j->fval = x; j->ival = (int64_t)x; return j; }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_str(FlStr s) { FlJson *j = fl_json_alloc(FL_JSON_STRING); j->sval = fl_assign_str_val(FL_STR(\"\"), s, j->hdr.zone); return j; }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_array(void) { return fl_json_alloc(FL_JSON_ARRAY); }\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_object(void) { return fl_json_alloc(FL_JSON_OBJECT); }\n"
        "static FL_MAYBE_UNUSED void fl_json_push(FlJson *arr, FlJson *val) {\n"
        "    arr = (FlJson *)fl_chk_ptr((void *)arr, \"null Json in json_push\");\n"
        "    val = (FlJson *)fl_chk_ptr((void *)val, \"null Json value in json_push\");\n"
        "    if (arr->kind != FL_JSON_ARRAY) fl_throw(FL_STR(\"json_push expects a JSON array\"));\n"
        "    if (arr->len >= arr->cap) { size_t nc = arr->cap ? arr->cap * 2 : 8; arr->items = (FlJson **)fl_tier_realloc(arr->items, arr->cap * sizeof(FlJson *), nc * sizeof(FlJson *), arr->hdr.zone); arr->cap = nc; }\n"
        "    arr->items[arr->len++] = (FlJson *)fl_assign_obj_val(NULL, (FlObj *)val, arr->hdr.zone);\n}\n"
        "static FL_MAYBE_UNUSED void fl_json_set(FlJson *obj, FlStr key, FlJson *val) {\n"
        "    obj = (FlJson *)fl_chk_ptr((void *)obj, \"null Json in json_set\");\n"
        "    val = (FlJson *)fl_chk_ptr((void *)val, \"null Json value in json_set\");\n"
        "    if (obj->kind != FL_JSON_OBJECT) fl_throw(FL_STR(\"json_set expects a JSON object\"));\n"
        "    for (size_t i = 0; i < obj->len; i++) {\n"
        "        if (strcmp(obj->entries[i].key.data, key.data) == 0) {\n"
        "            obj->entries[i].val = (FlJson *)fl_assign_obj_val((FlObj *)obj->entries[i].val, (FlObj *)val, obj->hdr.zone);\n"
        "            return;\n"
        "        }\n"
        "    }\n"
        "    if (obj->len >= obj->cap) { size_t nc = obj->cap ? obj->cap * 2 : 8; obj->entries = (FlJsonEntry *)fl_tier_realloc(obj->entries, obj->cap * sizeof(FlJsonEntry), nc * sizeof(FlJsonEntry), obj->hdr.zone); obj->cap = nc; }\n"
        "    obj->entries[obj->len].key = fl_assign_str_val(FL_STR(\"\"), key, obj->hdr.zone);\n"
        "    obj->entries[obj->len].val = (FlJson *)fl_assign_obj_val(NULL, (FlObj *)val, obj->hdr.zone);\n"
        "    obj->len++;\n}\n");
    sb_append(out,
        "static FL_MAYBE_UNUSED FlStr fl_json_kind(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_kind\");\n"
        "    switch (j->kind) {\n"
        "    case FL_JSON_NULL:   return FL_STR(\"null\");\n"
        "    case FL_JSON_BOOL:   return FL_STR(\"bool\");\n"
        "    case FL_JSON_NUMBER: return FL_STR(\"number\");\n"
        "    case FL_JSON_STRING: return FL_STR(\"string\");\n"
        "    case FL_JSON_ARRAY:  return FL_STR(\"array\");\n"
        "    case FL_JSON_OBJECT: return FL_STR(\"object\");\n"
        "    }\n    return FL_STR(\"null\");\n}\n"
        "static FL_MAYBE_UNUSED bool fl_json_has(FlJson *j, FlStr key) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_has\");\n"
        "    if (j->kind != FL_JSON_OBJECT) fl_throw(FL_STR(\"json_has expects a JSON object\"));\n"
        "    for (size_t i = 0; i < j->len; i++) if (strcmp(j->entries[i].key.data, key.data) == 0) return true;\n"
        "    return false;\n}\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_get(FlJson *j, FlStr key) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_get\");\n"
        "    if (j->kind != FL_JSON_OBJECT) fl_throw(FL_STR(\"json_get expects a JSON object\"));\n"
        "    for (size_t i = 0; i < j->len; i++) if (strcmp(j->entries[i].key.data, key.data) == 0) return j->entries[i].val;\n"
        "    fl_throw_fmt(\"JSON object key not found: '%s'\", key.data); return NULL;\n}\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_at(FlJson *j, int64_t idx) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_at\");\n"
        "    if (j->kind != FL_JSON_ARRAY) fl_throw(FL_STR(\"json_at expects a JSON array\"));\n"
        "    if (idx < 0 || (uint64_t)idx >= (uint64_t)j->len) fl_throw_fmt(\"JSON array index %\" PRId64 \" out of bounds (length %\" PRIu64 \")\", idx, (uint64_t)j->len);\n"
        "    return j->items[(size_t)idx];\n}\n"
        "static FL_MAYBE_UNUSED int64_t fl_json_len(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_len\");\n"
        "    if (j->kind == FL_JSON_ARRAY || j->kind == FL_JSON_OBJECT) return (int64_t)j->len;\n"
        "    if (j->kind == FL_JSON_STRING) return (int64_t)strlen(j->sval.data);\n"
        "    fl_throw(FL_STR(\"json_len expects a JSON array, object, or string\")); return 0;\n}\n"
        "static FL_MAYBE_UNUSED FlStr fl_json_as_str(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_as_str\");\n"
        "    if (j->kind != FL_JSON_STRING) fl_throw(FL_STR(\"json_as_str expects a JSON string\"));\n"
        "    return j->sval;\n}\n"
        "static FL_MAYBE_UNUSED int64_t fl_json_as_int(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_as_int\");\n"
        "    if (j->kind != FL_JSON_NUMBER) fl_throw(FL_STR(\"json_as_int expects a JSON number\"));\n"
        "    return j->is_int ? j->ival : (int64_t)j->fval;\n}\n"
        "static FL_MAYBE_UNUSED double fl_json_as_float(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_as_float\");\n"
        "    if (j->kind != FL_JSON_NUMBER) fl_throw(FL_STR(\"json_as_float expects a JSON number\"));\n"
        "    return j->is_int ? (double)j->ival : j->fval;\n}\n"
        "static FL_MAYBE_UNUSED bool fl_json_as_bool(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_as_bool\");\n"
        "    if (j->kind != FL_JSON_BOOL) fl_throw(FL_STR(\"json_as_bool expects a JSON bool\"));\n"
        "    return j->bval;\n}\n\n");
    sb_append(out,
        "typedef struct { char *buf; size_t len; size_t cap; } FlJsonBuf;\n"
        "static void fl_jb_push_n(FlJsonBuf *b, const char *s, size_t n) {\n"
        "    if (b->len + n + 1 > b->cap) { size_t nc = b->cap ? b->cap : 64; while (nc < b->len + n + 1) nc *= 2; char *nb = (char *)realloc(b->buf, nc); if (!nb) exit(1); b->buf = nb; b->cap = nc; }\n"
        "    if (n > 0) { memcpy(b->buf + b->len, s, n); }\n    b->len += n; b->buf[b->len] = '\\0';\n}\n"
        "static void fl_jb_push(FlJsonBuf *b, char c) { fl_jb_push_n(b, &c, 1); }\n"
        "static void fl_jb_esc_str(FlJsonBuf *b, const char *s) {\n"
        "    fl_jb_push(b, '\"');\n"
        "    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {\n"
        "        switch (*p) {\n"
        "        case '\"': fl_jb_push_n(b, \"\\\\\\\"\", 2); break;\n"
        "        case '\\\\': fl_jb_push_n(b, \"\\\\\\\\\", 2); break;\n"
        "        case '\\b': fl_jb_push_n(b, \"\\\\b\", 2); break;\n"
        "        case '\\f': fl_jb_push_n(b, \"\\\\f\", 2); break;\n"
        "        case '\\n': fl_jb_push_n(b, \"\\\\n\", 2); break;\n"
        "        case '\\r': fl_jb_push_n(b, \"\\\\r\", 2); break;\n"
        "        case '\\t': fl_jb_push_n(b, \"\\\\t\", 2); break;\n"
        "        default:\n"
        "            if (*p < 0x20u) { char u[8]; snprintf(u, sizeof(u), \"\\\\u%04x\", (unsigned)*p); fl_jb_push_n(b, u, 6); }\n"
        "            else fl_jb_push(b, (char)*p);\n"
        "            break;\n"
        "        }\n"
        "    }\n"
        "    fl_jb_push(b, '\"');\n}\n"
        "static bool fl_json_isfinite(double x) { return x == x && (x - x) == 0.0; }\n"
        "static void fl_json_fmt_val(FlJson *j, FlJsonBuf *b, FlJson **vis, size_t vlen, size_t vcap) {\n"
        "    switch (j->kind) {\n"
        "    case FL_JSON_NULL: fl_jb_push_n(b, \"null\", 4); return;\n"
        "    case FL_JSON_BOOL: if (j->bval) fl_jb_push_n(b, \"true\", 4); else fl_jb_push_n(b, \"false\", 5); return;\n"
        "    case FL_JSON_NUMBER: {\n"
        "        char nb[64];\n"
        "        if (j->is_int) { snprintf(nb, sizeof(nb), \"%\" PRId64, j->ival); fl_jb_push_n(b, nb, strlen(nb)); }\n"
        "        else if (!fl_json_isfinite(j->fval)) { fl_jb_push_n(b, \"null\", 4); }\n"
        "        else { snprintf(nb, sizeof(nb), \"%.17g\", j->fval); fl_jb_push_n(b, nb, strlen(nb)); }\n"
        "        return;\n"
        "    }\n"
        "    case FL_JSON_STRING: fl_jb_esc_str(b, j->sval.data); return;\n"
        "    case FL_JSON_ARRAY:\n"
        "    case FL_JSON_OBJECT:\n"
        "        for (size_t i = 0; i < vlen; i++) if (vis[i] == j) { free(b->buf); free(vis); fl_throw(FL_STR(\"cannot stringify cyclic JSON\")); }\n"
        "        if (vlen >= vcap) { vcap = vcap ? vcap * 2 : 32; vis = (FlJson **)realloc(vis, vcap * sizeof(FlJson *)); if (!vis) exit(1); }\n"
        "        vis[vlen++] = j;\n"
        "        if (j->kind == FL_JSON_ARRAY) {\n"
        "            fl_jb_push(b, '[');\n"
        "            for (size_t i = 0; i < j->len; i++) { if (i > 0) fl_jb_push(b, ','); fl_json_fmt_val(j->items[i], b, vis, vlen, vcap); }\n"
        "            fl_jb_push(b, ']');\n"
        "        } else {\n"
        "            fl_jb_push(b, '{');\n"
        "            for (size_t i = 0; i < j->len; i++) { if (i > 0) fl_jb_push(b, ','); fl_jb_esc_str(b, j->entries[i].key.data); fl_jb_push(b, ':'); fl_json_fmt_val(j->entries[i].val, b, vis, vlen, vcap); }\n"
        "            fl_jb_push(b, '}');\n"
        "        }\n"
        "        return;\n"
        "    }\n}\n"
        "static FL_MAYBE_UNUSED FlStr fl_json_stringify(FlJson *j) {\n"
        "    j = (FlJson *)fl_chk_ptr((void *)j, \"null Json in json_stringify\");\n"
        "    FlJsonBuf b = {0};\n"
        "    FlJson **vis = (FlJson **)malloc(32 * sizeof(FlJson *)); if (!vis) exit(1);\n"
        "    fl_json_fmt_val(j, &b, vis, 0, 32);\n"
        "    free(vis);\n"
        "    FlStr r = b.buf ? fl_str_new_copy(b.buf, b.len) : FL_STR(\"\");\n"
        "    free(b.buf);\n"
        "    return r;\n}\n\n");
    sb_append(out,
        "typedef struct { const char *src; const char *p; int depth; } FlJsonParser;\n"
        "static void fl_jp_ws(FlJsonParser *jp) { while (*jp->p == ' ' || *jp->p == '\\t' || *jp->p == '\\r' || *jp->p == '\\n') jp->p++; }\n"
        "static int fl_jp_hex4(const char *s) {\n"
        "    int v = 0;\n"
        "    for (int i = 0; i < 4; i++) {\n"
        "        unsigned char c = (unsigned char)s[i];\n"
        "        int d = (c >= '0' && c <= '9') ? (c - '0') : (c >= 'a' && c <= 'f') ? (c - 'a' + 10) : (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;\n"
        "        if (d < 0) return -1;\n"
        "        v = (v << 4) | d;\n"
        "    }\n    return v;\n}\n"
        "static void fl_jp_utf8(FlJsonBuf *b, uint32_t cp) {\n"
        "    if (cp <= 0x7Fu) fl_jb_push(b, (char)cp);\n"
        "    else if (cp <= 0x7FFu) { char u[2]; u[0] = (char)(0xC0u | (cp >> 6)); u[1] = (char)(0x80u | (cp & 0x3Fu)); fl_jb_push_n(b, u, 2); }\n"
        "    else if (cp <= 0xFFFFu) { char u[3]; u[0] = (char)(0xE0u | (cp >> 12)); u[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); u[2] = (char)(0x80u | (cp & 0x3Fu)); fl_jb_push_n(b, u, 3); }\n"
        "    else { char u[4]; u[0] = (char)(0xF0u | (cp >> 18)); u[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu)); u[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); u[3] = (char)(0x80u | (cp & 0x3Fu)); fl_jb_push_n(b, u, 4); }\n}\n"
        "static FlStr fl_jp_string(FlJsonParser *jp) {\n"
        "    if (*jp->p != '\"') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": expected string\", (uint64_t)(jp->p - jp->src));\n"
        "    jp->p++;\n"
        "    FlJsonBuf b = {0};\n"
        "    while (*jp->p && *jp->p != '\"') {\n"
        "        unsigned char c = (unsigned char)*jp->p;\n"
        "        if (c < 0x20u) { free(b.buf); fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": unescaped control character in string\", (uint64_t)(jp->p - jp->src)); }\n"
        "        if (c == '\\\\') {\n"
        "            jp->p++;\n"
        "            char e = *jp->p;\n"
        "            if (!e) { free(b.buf); fl_throw(FL_STR(\"JSON parse error: unterminated escape sequence\")); }\n"
        "            switch (e) {\n"
        "            case '\"': fl_jb_push(&b, '\"'); jp->p++; break;\n"
        "            case '\\\\': fl_jb_push(&b, '\\\\'); jp->p++; break;\n"
        "            case '/': fl_jb_push(&b, '/'); jp->p++; break;\n"
        "            case 'b': fl_jb_push(&b, '\\b'); jp->p++; break;\n"
        "            case 'f': fl_jb_push(&b, '\\f'); jp->p++; break;\n"
        "            case 'n': fl_jb_push(&b, '\\n'); jp->p++; break;\n"
        "            case 'r': fl_jb_push(&b, '\\r'); jp->p++; break;\n"
        "            case 't': fl_jb_push(&b, '\\t'); jp->p++; break;\n"
        "            case 'u': {\n"
        "                jp->p++;\n"
        "                int hi = fl_jp_hex4(jp->p);\n"
        "                if (hi < 0) { free(b.buf); fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid \\\\u escape\", (uint64_t)(jp->p - jp->src)); }\n"
        "                jp->p += 4;\n"
        "                uint32_t cp = (uint32_t)hi;\n"
        "                if (cp >= 0xD800u && cp <= 0xDBFFu) {\n"
        "                    if (jp->p[0] != '\\\\' || jp->p[1] != 'u') { free(b.buf); fl_throw(FL_STR(\"JSON parse error: missing low surrogate\")); }\n"
        "                    jp->p += 2;\n"
        "                    int lo = fl_jp_hex4(jp->p);\n"
        "                    if (lo < 0xDC00 || lo > 0xDFFF) { free(b.buf); fl_throw(FL_STR(\"JSON parse error: invalid low surrogate\")); }\n"
        "                    jp->p += 4;\n"
        "                    cp = 0x10000u + (((cp - 0xD800u) << 10) | ((uint32_t)lo - 0xDC00u));\n"
        "                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {\n"
        "                    free(b.buf); fl_throw(FL_STR(\"JSON parse error: unexpected low surrogate\"));\n"
        "                }\n"
        "                fl_jp_utf8(&b, cp);\n"
        "                break;\n"
        "            }\n"
        "            default: free(b.buf); fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid escape sequence\", (uint64_t)(jp->p - jp->src));\n"
        "            }\n"
        "        } else { fl_jb_push(&b, (char)c); jp->p++; }\n"
        "    }\n"
        "    if (*jp->p != '\"') { free(b.buf); fl_throw(FL_STR(\"JSON parse error: unterminated string\")); }\n"
        "    jp->p++;\n"
        "    FlStr r = b.buf ? fl_str_new_copy(b.buf, b.len) : FL_STR(\"\");\n"
        "    free(b.buf);\n"
        "    return r;\n}\n");
    sb_append(out,
        "static FlJson *fl_jp_value(FlJsonParser *jp) {\n"
        "    fl_jp_ws(jp);\n"
        "    if (++jp->depth > 512) fl_throw(FL_STR(\"JSON parse error: nesting depth limit exceeded\"));\n"
        "    FlJson *res = NULL;\n"
        "    char c = *jp->p;\n"
        "    if (c == 'n') {\n"
        "        if (memcmp(jp->p, \"null\", 4) != 0) fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid literal\", (uint64_t)(jp->p - jp->src));\n"
        "        jp->p += 4; res = fl_json_null();\n"
        "    } else if (c == 't') {\n"
        "        if (memcmp(jp->p, \"true\", 4) != 0) fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid literal\", (uint64_t)(jp->p - jp->src));\n"
        "        jp->p += 4; res = fl_json_bool(true);\n"
        "    } else if (c == 'f') {\n"
        "        if (memcmp(jp->p, \"false\", 5) != 0) fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid literal\", (uint64_t)(jp->p - jp->src));\n"
        "        jp->p += 5; res = fl_json_bool(false);\n"
        "    } else if (c == '\"') {\n"
        "        size_t tm = _fl_tmp_len; FlStr s = fl_jp_string(jp); res = fl_json_str(s);\n"
        "        if (s.owner) { fl_retain((FlObj *)res); fl_tmp_drain(tm); fl_tmp_push_new((FlObj *)res); }\n"
        "    } else if (c == '[') {\n"
        "        jp->p++; res = fl_json_array(); fl_jp_ws(jp);\n"
        "        if (*jp->p == ']') { jp->p++; }\n"
        "        else {\n"
        "            for (;;) {\n"
        "                size_t tm = _fl_tmp_len;\n"
        "                FlJson *item = fl_jp_value(jp);\n"
        "                fl_json_push(res, item);\n"
        "                fl_tmp_drain(tm);\n"
        "                fl_jp_ws(jp);\n"
        "                if (*jp->p == ',') { jp->p++; continue; }\n"
        "                if (*jp->p == ']') { jp->p++; break; }\n"
        "                fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": expected ',' or ']'\", (uint64_t)(jp->p - jp->src));\n"
        "            }\n"
        "        }\n"
        "    } else if (c == '{') {\n"
        "        jp->p++; res = fl_json_object(); fl_jp_ws(jp);\n"
        "        if (*jp->p == '}') { jp->p++; }\n"
        "        else {\n"
        "            for (;;) {\n"
        "                fl_jp_ws(jp);\n"
        "                size_t tm = _fl_tmp_len;\n"
        "                FlStr key = fl_jp_string(jp);\n"
        "                fl_jp_ws(jp);\n"
        "                if (*jp->p != ':') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": expected ':'\", (uint64_t)(jp->p - jp->src));\n"
        "                jp->p++;\n"
        "                FlJson *val = fl_jp_value(jp);\n"
        "                fl_json_set(res, key, val);\n"
        "                fl_tmp_drain(tm);\n"
        "                fl_jp_ws(jp);\n"
        "                if (*jp->p == ',') { jp->p++; continue; }\n"
        "                if (*jp->p == '}') { jp->p++; break; }\n"
        "                fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": expected ',' or '}'\", (uint64_t)(jp->p - jp->src));\n"
        "            }\n"
        "        }\n");
    sb_append(out,
        "    } else if (c == '-' || (c >= '0' && c <= '9')) {\n"
        "        const char *ns = jp->p; bool is_flt = false;\n"
        "        if (*jp->p == '-') jp->p++;\n"
        "        if (*jp->p == '0') { jp->p++; if (*jp->p >= '0' && *jp->p <= '9') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": leading zero in number\", (uint64_t)(ns - jp->src)); }\n"
        "        else if (*jp->p >= '1' && *jp->p <= '9') { while (*jp->p >= '0' && *jp->p <= '9') jp->p++; }\n"
        "        else fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid number\", (uint64_t)(ns - jp->src));\n"
        "        if (*jp->p == '.') { is_flt = true; jp->p++; if (*jp->p < '0' || *jp->p > '9') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid fraction\", (uint64_t)(ns - jp->src)); while (*jp->p >= '0' && *jp->p <= '9') jp->p++; }\n"
        "        if (*jp->p == 'e' || *jp->p == 'E') { is_flt = true; jp->p++; if (*jp->p == '+' || *jp->p == '-') jp->p++; if (*jp->p < '0' || *jp->p > '9') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid exponent\", (uint64_t)(ns - jp->src)); while (*jp->p >= '0' && *jp->p <= '9') jp->p++; }\n"
        "        size_t nl = (size_t)(jp->p - ns);\n"
        "        char *nt = (char *)malloc(nl + 1); if (!nt) exit(1); memcpy(nt, ns, nl); nt[nl] = '\\0';\n"
        "        if (!is_flt) { errno = 0; char *end = NULL; long long iv = strtoll(nt, &end, 10); if (errno == 0 && end == nt + nl) { res = fl_json_int((int64_t)iv); } else { is_flt = true; } }\n"
        "        if (is_flt) { errno = 0; char *end = NULL; double dv = strtod(nt, &end); if (end != nt + nl || !fl_json_isfinite(dv)) { free(nt); fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": invalid number\", (uint64_t)(ns - jp->src)); } res = fl_json_float(dv); }\n"
        "        free(nt);\n"
        "    } else {\n"
        "        fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": unexpected character\", (uint64_t)(jp->p - jp->src));\n"
        "    }\n"
        "    jp->depth--;\n"
        "    return res;\n}\n"
        "static FL_MAYBE_UNUSED FlJson *fl_json_parse(FlStr s) {\n"
        "    FlJsonParser jp = { s.data ? s.data : \"\", s.data ? s.data : \"\", 0 };\n"
        "    FlJson *r = fl_jp_value(&jp);\n"
        "    fl_jp_ws(&jp);\n"
        "    if (*jp.p != '\\0') fl_throw_fmt(\"JSON parse error at offset %\" PRIu64 \": trailing data\", (uint64_t)(jp.p - jp.src));\n"
        "    return r;\n}\n\n");
}

static void emit_thread_runtime(StrBuf *out) {
    sb_append(out,
        "struct FlMutex {\n"
        "    FlObj hdr;\n"
        "#if defined(_WIN32)\n"
        "    CRITICAL_SECTION cs;\n"
        "#else\n"
        "    pthread_mutex_t mtx;\n"
        "#endif\n"
        "};\n"
        "struct FlThread {\n"
        "    FlObj hdr;\n"
        "    Fl_FN_v_R_void entry;\n"
        "    bool joined;\n"
        "#if defined(_WIN32)\n"
        "    HANDLE handle;\n"
        "#else\n"
        "    pthread_t handle;\n"
        "#endif\n"
        "};\n"
        "static void fl_drop_mutex(FlObj *o) {\n"
        "    FlMutex *m = (FlMutex *)o;\n"
        "#if defined(_WIN32)\n"
        "    DeleteCriticalSection(&m->cs);\n"
        "#else\n"
        "    pthread_mutex_destroy(&m->mtx);\n"
        "#endif\n}\n"
        "static void fl_drop_thread(FlObj *o) {\n"
        "    FlThread *t = (FlThread *)o;\n"
        "#if defined(_WIN32)\n"
        "    if (t->handle) { CloseHandle(t->handle); t->handle = NULL; }\n"
        "#else\n"
        "    if (!t->joined) { pthread_detach(t->handle); t->joined = true; }\n"
        "#endif\n}\n"
        "static const FlTypeDesc fl_td_mutex = { \"Mutex\", false, NULL, fl_drop_mutex, NULL, NULL };\n"
        "static FL_MAYBE_UNUSED const FlTypeDesc fl_td_thread = { \"Thread\", false, NULL, fl_drop_thread, NULL, NULL };\n"
        "static FL_MAYBE_UNUSED FlMutex *fl_mutex_new(void) {\n"
        "    FlMutex *m = (FlMutex *)fl_obj_alloc_in(&fl_td_mutex, sizeof(FlMutex), NULL);\n"
        "#if defined(_WIN32)\n"
        "    InitializeCriticalSection(&m->cs);\n"
        "#else\n"
        "    if (pthread_mutex_init(&m->mtx, NULL) != 0) { fl_release((FlObj *)m); fl_throw(FL_STR(\"failed to initialize mutex\")); }\n"
        "#endif\n"
        "    fl_tmp_push_new((FlObj *)m);\n"
        "    return m;\n}\n"
        "static FL_MAYBE_UNUSED void fl_mutex_lock(FlMutex *m) {\n"
        "    m = (FlMutex *)fl_chk_ptr((void *)m, \"null Mutex in mutex_lock\");\n"
        "#if defined(_WIN32)\n"
        "    EnterCriticalSection(&m->cs);\n"
        "#else\n"
        "    pthread_mutex_lock(&m->mtx);\n"
        "#endif\n}\n"
        "static FL_MAYBE_UNUSED void fl_mutex_unlock(FlMutex *m) {\n"
        "    m = (FlMutex *)fl_chk_ptr((void *)m, \"null Mutex in mutex_unlock\");\n"
        "#if defined(_WIN32)\n"
        "    LeaveCriticalSection(&m->cs);\n"
        "#else\n"
        "    pthread_mutex_unlock(&m->mtx);\n"
        "#endif\n}\n"
        "#if defined(_WIN32)\n"
        "static FL_MAYBE_UNUSED unsigned __stdcall fl_thread_trampoline(void *arg) {\n"
        "#else\n"
        "static void *fl_thread_trampoline(void *arg) {\n"
        "#endif\n"
        "    FlThread *t = (FlThread *)arg;\n"
        "    t->entry();\n"
        "    fl_tmp_drain(0); free(_fl_temps); _fl_temps = NULL; _fl_tmp_len = 0; _fl_tmp_cap = 0;\n"
        "#ifdef FL_HAS_TRY\n"
        "    if (_fl_err_msg.owner) { fl_str_release(_fl_err_msg); _fl_err_msg = FL_STR(\"\"); }\n"
        "#endif\n"
        "    fl_release((FlObj *)t);\n"
        "#if defined(_WIN32)\n"
        "    return 0;\n"
        "#else\n"
        "    return NULL;\n"
        "#endif\n}\n"
        "static FL_MAYBE_UNUSED FlThread *fl_thread_spawn(Fl_FN_v_R_void entry) {\n"
        "    entry = fl_chk_FN_v_R_void(entry);\n"
        "    FlThread *t = (FlThread *)fl_obj_alloc_in(&fl_td_thread, sizeof(FlThread), NULL);\n"
        "    t->entry = entry; t->joined = false;\n"
        "    fl_retain((FlObj *)t);\n"
        "#if defined(_WIN32)\n"
        "    uintptr_t h = _beginthreadex(NULL, 0, fl_thread_trampoline, t, 0, NULL);\n"
        "    if (h == 0) { t->joined = true; fl_release((FlObj *)t); fl_release((FlObj *)t); fl_throw(FL_STR(\"failed to spawn thread\")); }\n"
        "    t->handle = (HANDLE)h;\n"
        "#else\n"
        "    if (pthread_create(&t->handle, NULL, fl_thread_trampoline, t) != 0) { t->joined = true; fl_release((FlObj *)t); fl_release((FlObj *)t); fl_throw(FL_STR(\"failed to spawn thread\")); }\n"
        "#endif\n"
        "    fl_tmp_push_new((FlObj *)t);\n"
        "    return t;\n}\n"
        "static FL_MAYBE_UNUSED void fl_thread_join(FlThread *t) {\n"
        "    t = (FlThread *)fl_chk_ptr((void *)t, \"null Thread in thread_join\");\n"
        "    if (t->joined) return;\n"
        "    t->joined = true;\n"
        "#if defined(_WIN32)\n"
        "    WaitForSingleObject(t->handle, INFINITE); CloseHandle(t->handle); t->handle = NULL;\n"
        "#else\n"
        "    pthread_join(t->handle, NULL);\n"
        "#endif\n}\n\n");
}

static void emit_helpers(CodeGen *cg, StrBuf *out) {
    if (cg->freestanding) {
        sb_append(out,
            "/* Generated by Foolish v" FOOLISH_VERSION " compiler (freestanding) */\n"
            "#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n"
            "#if defined(__GNUC__) || defined(__clang__)\n"
            "#define FL_MAYBE_UNUSED __attribute__((unused))\n"
            "#else\n"
            "#define FL_MAYBE_UNUSED\n"
            "#endif\n");
        emit_extern_includes(cg, out);
        sb_append(out, "\n");
        emit_abi_macros(cg, out);

        for (size_t i = 0; i < cg->prog->enum_count; i++) {
            const EnumDecl *en = &cg->prog->enums[i];
            sb_append(out, "typedef enum {\n");
            for (size_t v = 0; v < en->variant_count; v++) {
                sb_printf(out, "    _fl_e_%s_%s = %lu%s\n", en->name, en->variants[v].name,
                          (unsigned long)v, v + 1 < en->variant_count ? "," : "");
            }
            sb_printf(out, "} FlE_%s;\n\n", en->name);
        }

        /* Forward typedefs so pointers, function types, raw structs/unions, arrays, and tuples can reference each other */
        for (size_t i = 0; i < cg->struct_count; i++) {
            if (cg->structs[i].is_raw) {
                const char *kw = cg->structs[i].is_union ? "union" : "struct";
                sb_printf(out, "typedef %s FlR_%s FlR_%s;\n", kw, cg->structs[i].name, cg->structs[i].name);
            }
        }
        for (size_t i = 0; i < cg->tuple_count; i++) sb_printf(out, "typedef struct Fl_%s Fl_%s;\n", cg->tuples[i].key, cg->tuples[i].key);
        sb_append(out, "\n");
        emit_fntype_typedefs(cg, out);

        /* Emit value types (raw structs/unions, fixed arrays, tuples) in topological dependency order */
        for (size_t i = 0; i < cg->struct_count; i++) if (cg->structs[i].is_raw) emit_raw_struct_def(cg, (int)i, out);
        for (size_t i = 0; i < cg->farr_count; i++) emit_fixed_arr_def(cg, (int)i, out);
        for (size_t i = 0; i < cg->tuple_count; i++) emit_tuple_def(cg, (int)i, out);
        for (size_t i = 0; i < cg->farr_count; i++) emit_fixed_arr_at_impl(cg, &cg->farrs[i], out);
        if (cg->farr_count > 0) sb_append(out, "\n");

        /* Emit forward prototypes for all methods & functions (including generics & lambdas) */
        for (size_t i = 0; i < cg->struct_count; i++)
            for (size_t m = 0; m < cg->structs[i].method_count; m++) {
                emit_fn_sig(cg, &cg->structs[i].methods[m], &cg->structs[i], out);
                sb_append(out, ";\n");
            }
        for (size_t i = 0; i < cg->func_count; i++) {
            emit_fn_sig(cg, &cg->funcs[i], NULL, out);
            sb_append(out, ";\n");
        }
        if (cg->func_count > 0 || cg->struct_count > 0) sb_append(out, "\n");
        for (size_t i = 0; i < cg->prog->const_count; i++) {
            char *ct = c_type_str(cg->const_vals[i].type);
            sb_printf(out, "static FL_MAYBE_UNUSED const %s%s_fl_c_%s = ", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", cg->prog->consts[i].name);
            free(ct); emit_const_val(cg, &cg->const_vals[i], out); sb_append(out, ";\n");
        }
        if (cg->prog->const_count > 0) sb_append(out, "\n");
        emit_u16_lits(cg, out);
        if (cg->static_assert_buf.len > 0) {
            sb_append_n(out, cg->static_assert_buf.data, cg->static_assert_buf.len);
            sb_append(out, "\n");
        }

        emit_globals(cg, out);
        emit_extern_protos(cg, out);

        if (cg->need_ptr_add) sb_append(out, "static void *fl_ptr_add(void *p, int64_t off) { return (void *)((uint8_t *)p + off); }\n");
        if (cg->need_peek8)   sb_append(out, "static uint8_t fl_peek8(void *p) { return *(volatile uint8_t *)p; }\n");
        if (cg->need_poke8)   sb_append(out, "static void fl_poke8(void *p, uint8_t v) { *(volatile uint8_t *)p = v; }\n");
        if (cg->need_peek16)  sb_append(out, "static uint16_t fl_peek16(void *p) { return *(volatile uint16_t *)p; }\n");
        if (cg->need_poke16)  sb_append(out, "static void fl_poke16(void *p, uint16_t v) { *(volatile uint16_t *)p = v; }\n");
        if (cg->need_peek32)  sb_append(out, "static uint32_t fl_peek32(void *p) { return *(volatile uint32_t *)p; }\n");
        if (cg->need_poke32)  sb_append(out, "static void fl_poke32(void *p, uint32_t v) { *(volatile uint32_t *)p = v; }\n");
        if (cg->need_peek64)  sb_append(out, "static uint64_t fl_peek64(void *p) { return *(volatile uint64_t *)p; }\n");
        if (cg->need_poke64)  sb_append(out, "static void fl_poke64(void *p, uint64_t v) { *(volatile uint64_t *)p = v; }\n");
        if (cg->need_peek_f32) sb_append(out, "static double fl_peek_f32(void *p) { float v; unsigned char *d = (unsigned char *)&v; const unsigned char *s = (const unsigned char *)p; for (size_t i = 0; i < 4; i++) d[i] = s[i]; return (double)v; }\n");
        if (cg->need_poke_f32) sb_append(out, "static void fl_poke_f32(void *p, double dd) { float v = (float)dd; unsigned char *d = (unsigned char *)p; const unsigned char *s = (const unsigned char *)&v; for (size_t i = 0; i < 4; i++) d[i] = s[i]; }\n");
        if (cg->need_peek_f64) sb_append(out, "static double fl_peek_f64(void *p) { double v; unsigned char *d = (unsigned char *)&v; const unsigned char *s = (const unsigned char *)p; for (size_t i = 0; i < 8; i++) d[i] = s[i]; return v; }\n");
        if (cg->need_poke_f64) sb_append(out, "static void fl_poke_f64(void *p, double v) { unsigned char *d = (unsigned char *)p; const unsigned char *s = (const unsigned char *)&v; for (size_t i = 0; i < 8; i++) d[i] = s[i]; }\n");
        if (cg->need_rotl64)  sb_append(out, "static uint64_t fl_rotl64(uint64_t x, uint32_t n) { n &= 63u; return n ? ((x << n) | (x >> (64u - n))) : x; }\n");
        if (cg->need_rotr64)  sb_append(out, "static uint64_t fl_rotr64(uint64_t x, uint32_t n) { n &= 63u; return n ? ((x >> n) | (x << (64u - n))) : x; }\n");
        if (cg->need_abs_int) sb_append(out, "static int64_t fl_abs_int(int64_t x) { return x < 0 ? -x : x; }\n");
        if (cg->need_min_int) sb_append(out, "static int64_t fl_min_int(int64_t a, int64_t b) { return a < b ? a : b; }\n");
        if (cg->need_max_int) sb_append(out, "static int64_t fl_max_int(int64_t a, int64_t b) { return a > b ? a : b; }\n");
        if (cg->need_min_float) sb_append(out, "static double fl_min_float(double a, double b) { return a < b ? a : b; }\n");
        if (cg->need_max_float) sb_append(out, "static double fl_max_float(double a, double b) { return a > b ? a : b; }\n");
        emit_bit_intrinsics(cg, out);
        sb_append(out, "\n");
        return;
    }

    /* ---- Hosted Mode ---- */
    bool need_read_line = cg->need_ask_int || cg->need_ask_float || cg->need_ask_bool || cg->need_ask_str;
    bool need_errno = cg->need_parse_int || cg->need_parse_float || cg->need_sleep || cg->need_json;
    bool need_ctype = cg->need_parse_int || cg->need_parse_float || cg->need_ask_bool || cg->need_trim || cg->need_upper || cg->need_lower;
    bool need_stdarg = cg->need_fmt || cg->need_throw;
    bool need_win_or_posix_time = cg->need_sleep || cg->need_time_ms || cg->need_time_us || cg->need_time_ns;
    bool need_fs_win = cg->need_list_dir || cg->need_mkdir || cg->need_cwd;

    sb_append(out, "/* Generated by Foolish v" FOOLISH_VERSION " compiler */\n");
    if (need_win_or_posix_time || need_fs_win || cg->need_threads) {
        sb_append(out, "#if defined(_WIN32)\n");
        if (need_win_or_posix_time || cg->need_list_dir || cg->need_threads)
            sb_append(out, "#ifndef _WIN32_WINNT\n#define _WIN32_WINNT 0x0600\n#endif\n#include <windows.h>\n");
        if (cg->need_threads) sb_append(out, "#include <process.h>\n");
        if (cg->need_mkdir || cg->need_cwd) sb_append(out, "#include <direct.h>\n");
        sb_append(out, "#else\n");
        if (need_win_or_posix_time || cg->need_threads)
            sb_append(out, "#ifndef _POSIX_C_SOURCE\n#define _POSIX_C_SOURCE 200809L\n#endif\n");
        if (need_win_or_posix_time) sb_append(out, "#include <time.h>\n");
        if (cg->need_threads)  sb_append(out, "#include <pthread.h>\n");
        if (cg->need_list_dir) sb_append(out, "#include <dirent.h>\n");
        if (cg->need_mkdir)    sb_append(out, "#include <sys/stat.h>\n");
        if (cg->need_cwd)      sb_append(out, "#include <unistd.h>\n");
        sb_append(out, "#endif\n");
    }

    sb_append(out, "#include <inttypes.h>\n#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>\n");
    if (cg->need_rand)   sb_append(out, "#include <time.h>\n");
    if (need_errno)      sb_append(out, "#include <errno.h>\n");
    if (need_ctype)      sb_append(out, "#include <ctype.h>\n");
    if (need_stdarg)     sb_append(out, "#include <stdarg.h>\n");
    if (cg->has_any_try) sb_append(out, "#if defined(_WIN32) && defined(__MINGW32__) && !defined(__USE_MINGW_SETJMP_NON_SEH)\n#define __USE_MINGW_SETJMP_NON_SEH\n#endif\n#include <setjmp.h>\n");
    if (cg->need_math)   sb_append(out, "#include <math.h>\n");
    emit_extern_includes(cg, out);
    sb_append(out, "\n");
    if (cg->has_any_try) sb_append(out, "#define FL_HAS_TRY 1\n");
    emit_abi_macros(cg, out);

    if (cg->need_threads) {
        sb_append(out,
            "#if defined(_MSC_VER)\n"
            "#define FL_TLS_STATIC static __declspec(thread)\n"
            "#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L\n"
            "#define FL_TLS_STATIC static _Thread_local\n"
            "#elif defined(__GNUC__) || defined(__clang__)\n"
            "#define FL_TLS_STATIC __extension__ static __thread\n"
            "#else\n"
            "#define FL_TLS_STATIC static\n"
            "#endif\n"
            "#if defined(_WIN32)\n"
            "static CRITICAL_SECTION _fl_ftm_cs;\n"
            "static void fl_rt_init(void) { InitializeCriticalSection(&_fl_ftm_cs); }\n"
            "#define FL_FTM_LOCK() EnterCriticalSection(&_fl_ftm_cs)\n"
            "#define FL_FTM_UNLOCK() LeaveCriticalSection(&_fl_ftm_cs)\n"
            "#else\n"
            "static pthread_mutex_t _fl_ftm_mtx;\n"
            "static void fl_rt_init(void) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&_fl_ftm_mtx, &a); pthread_mutexattr_destroy(&a); }\n"
            "#define FL_FTM_LOCK() pthread_mutex_lock(&_fl_ftm_mtx)\n"
            "#define FL_FTM_UNLOCK() pthread_mutex_unlock(&_fl_ftm_mtx)\n"
            "#endif\n\n");
    } else {
        sb_append(out, "#define FL_TLS_STATIC static\n#define FL_FTM_LOCK() ((void)0)\n#define FL_FTM_UNLOCK() ((void)0)\n\n");
    }

    if (cg->need_args) sb_append(out, "static int _fl_argc = 0;\nstatic char **_fl_argv = NULL;\n\n");

    /* ---- Foolish Tri-Tier Memory (FTM) Runtime ---- */
    sb_append(out,
        "#if defined(__GNUC__) || defined(__clang__)\n"
        "#define FL_MAYBE_UNUSED __attribute__((unused))\n"
        "#else\n"
        "#define FL_MAYBE_UNUSED\n"
        "#endif\n"
        "#define FL_RC_ZONE INT64_C(-1)\n"
        "#define FL_ZONE_CHUNK_SIZE 65536u\n"
        "#define FL_COL_BLACK  0u\n"
        "#define FL_COL_GRAY   1u\n"
        "#define FL_COL_WHITE  2u\n"
        "#define FL_COL_PURPLE 3u\n"
        "#define FL_FLAG_COLLECTED 1u\n"
        "#define FL_AUTO_GC_THRESHOLD 1024u\n\n"
        "typedef struct FlObj FlObj;\n"
        "typedef struct FlStrBuf FlStrBuf;\n"
        "typedef struct FlJson FlJson;\n"
        "typedef struct FlThread FlThread;\n"
        "typedef struct FlMutex FlMutex;\n"
        "typedef struct FlZoneChunk FlZoneChunk;\n"
        "typedef struct FlZone FlZone;\n"
        "typedef struct FlWeakNode FlWeakNode;\n"
        "typedef struct FlPromCtx FlPromCtx;\n"
        "typedef struct FlPromEntry { FlObj *src; FlObj *dst; } FlPromEntry;\n"
        "typedef void (*FlVisitFn)(FlObj *child, void *ctx);\n\n"
        "typedef struct FlTypeDesc {\n"
        "    const char *name;\n"
        "    bool can_cycle;\n"
        "    void (*trace)(FlObj *obj, FlVisitFn visit, void *ctx);\n"
        "    void (*drop_raw)(FlObj *obj);\n"
        "    void (*copy_payload)(FlObj *dst, const FlObj *src, FlPromCtx *ctx);\n"
        "    void (*fix_weaks)(FlObj *dst, const FlObj *src, FlPromCtx *ctx);\n"
        "} FlTypeDesc;\n\n"
        "struct FlObj {\n"
        "    int64_t rc;\n"
        "    const FlTypeDesc *desc;\n"
        "    FlZone *zone;\n"
        "    FlWeakNode *weaks;\n"
        "    size_t alloc_bytes;\n"
        "    int64_t purple_idx;\n"
        "    uint8_t color;\n"
        "    uint8_t flags;\n"
        "};\n\n"
        "struct FlWeakNode {\n"
        "    FlObj *target;\n"
        "    void **owner_slot;\n"
        "    FlWeakNode *prev;\n"
        "    FlWeakNode *next;\n"
        "};\n\n"
        "struct FlStrBuf {\n"
        "    FlObj hdr;\n"
        "    size_t len;\n"
        "    char data[1];\n"
        "};\n\n"
        "typedef struct FlStr { const char *data; FlStrBuf *owner; } FlStr;\n"
        "#define FL_STR(lit) ((FlStr){ (lit), NULL })\n"
        "static inline FL_MAYBE_UNUSED FlStr fl_str_wrap(const char *s) { FlStr r; r.data = s ? s : \"\"; r.owner = NULL; return r; }\n\n"
        "typedef struct FlR_MemStats FlR_MemStats;\n"
        "struct FlR_MemStats {\n"
        "    int64_t _fl_f_live_objects;\n"
        "    int64_t _fl_f_live_bytes;\n"
        "    int64_t _fl_f_zone_bytes;\n"
        "    int64_t _fl_f_total_allocs;\n"
        "    int64_t _fl_f_total_frees;\n"
        "    int64_t _fl_f_zone_resets;\n"
        "    int64_t _fl_f_promotions;\n"
        "    int64_t _fl_f_cycles_collected;\n"
        "};\n\n");
    sb_append(out,
        "struct FlZoneChunk {\n"
        "    FlZoneChunk *next;\n"
        "    size_t used;\n"
        "    size_t cap;\n"
        "    bool oversized;\n"
        "};\n\n"
        "struct FlZone {\n"
        "    FlZone *prev;\n"
        "    FlZoneChunk *chunks;\n"
        "    FlObj **weak_targets;\n"
        "    size_t weak_t_count;\n"
        "    size_t weak_t_cap;\n"
        "    FlWeakNode **weak_nodes;\n"
        "    size_t weak_n_count;\n"
        "    size_t weak_n_cap;\n"
        "    size_t bytes_used;\n"
        "    int32_t depth;\n"
        "};\n\n"
        "struct FlPromCtx {\n"
        "    FlZone *target_zone;\n"
        "    int32_t target_depth;\n"
        "    FlPromEntry *map;\n"
        "    size_t map_cap;\n"
        "    size_t map_used;\n"
        "    FlPromEntry *work;\n"
        "    size_t work_len;\n"
        "    size_t work_cap;\n"
        "};\n\n"
        "static FlR_MemStats _fl_stats = {0};\n"
        "FL_TLS_STATIC FlZone *_fl_cur_zone = NULL;\n"
        "static FlZoneChunk *_fl_free_chunks = NULL;\n"
        "static size_t _fl_free_chunk_count = 0;\n"
        "FL_TLS_STATIC FlObj **_fl_temps = NULL;\n"
        "FL_TLS_STATIC size_t _fl_tmp_len = 0;\n"
        "FL_TLS_STATIC size_t _fl_tmp_cap = 0;\n"
        "static FlObj **_fl_purple = NULL;\n"
        "static size_t _fl_purple_len = 0;\n"
        "static size_t _fl_purple_cap = 0;\n"
        "static size_t _fl_purple_live = 0;\n"
        "static bool _fl_auto_collect = true;\n"
        "static bool _fl_collecting = false;\n"
        "FL_TLS_STATIC int _fl_in_free = 0;\n"
        "static FlObj **_fl_gc_garbage = NULL;\n"
        "static size_t _fl_gc_garbage_len = 0;\n"
        "static size_t _fl_gc_garbage_cap = 0;\n\n"
        "static inline void *fl_aux_alloc(size_t sz) { if (sz == 0) return NULL; void *p = malloc(sz); if (!p) exit(1); FL_FTM_LOCK(); _fl_stats._fl_f_live_bytes += (int64_t)sz; FL_FTM_UNLOCK(); return p; }\n"
        "static inline void *fl_aux_calloc(size_t n, size_t esz) { size_t sz = n * esz; if (sz == 0) return NULL; void *p = calloc(n, esz); if (!p) exit(1); FL_FTM_LOCK(); _fl_stats._fl_f_live_bytes += (int64_t)sz; FL_FTM_UNLOCK(); return p; }\n"
        "static inline void *fl_aux_realloc(void *p, size_t osz, size_t nsz) { void *np = realloc(p, nsz); if (!np) exit(1); FL_FTM_LOCK(); _fl_stats._fl_f_live_bytes += (int64_t)nsz - (int64_t)osz; FL_FTM_UNLOCK(); return np; }\n"
        "static inline void fl_aux_free(void *p, size_t sz) { if (!p) return; free(p); FL_FTM_LOCK(); _fl_stats._fl_f_live_bytes -= (int64_t)sz; FL_FTM_UNLOCK(); }\n\n");
    sb_append(out,
        "static inline void *fl_zone_alloc(FlZone *z, size_t sz) {\n"
        "    size_t hdr_sz = (sizeof(FlZoneChunk) + 15u) & ~(size_t)15u;\n"
        "    size_t asz = (sz + 15u) & ~(size_t)15u; if (asz == 0) asz = 16u;\n"
        "    FlZoneChunk *ch = z->chunks;\n"
        "    if (!ch || ch->used + asz > ch->cap) {\n"
        "        bool ov = asz > FL_ZONE_CHUNK_SIZE;\n"
        "        ch = NULL;\n"
        "        if (!ov) { FL_FTM_LOCK(); if (_fl_free_chunks) { ch = _fl_free_chunks; _fl_free_chunks = ch->next; _fl_free_chunk_count--; } FL_FTM_UNLOCK(); }\n"
        "        if (ch) { ch->used = 0; ch->oversized = false; }\n"
        "        else {\n"
        "            size_t cap = ov ? asz : (size_t)FL_ZONE_CHUNK_SIZE;\n"
        "            ch = (FlZoneChunk *)malloc(hdr_sz + cap); if (!ch) exit(1);\n"
        "            ch->used = 0; ch->cap = cap; ch->oversized = ov;\n"
        "        }\n"
        "        ch->next = z->chunks; z->chunks = ch;\n"
        "    }\n"
        "    void *p = (unsigned char *)ch + hdr_sz + ch->used;\n"
        "    ch->used += asz; z->bytes_used += asz; FL_FTM_LOCK(); _fl_stats._fl_f_zone_bytes += (int64_t)asz; FL_FTM_UNLOCK();\n"
        "    return p;\n}\n"
        "static inline FL_MAYBE_UNUSED void *fl_tier_alloc(size_t sz, FlZone *tz) { return tz ? fl_zone_alloc(tz, sz) : fl_aux_alloc(sz); }\n"
        "static inline FL_MAYBE_UNUSED void *fl_tier_calloc(size_t n, size_t esz, FlZone *tz) { size_t sz = n * esz; if (sz == 0) return NULL; if (!tz) return fl_aux_calloc(n, esz); void *p = fl_zone_alloc(tz, sz); memset(p, 0, sz); return p; }\n"
        "static inline FL_MAYBE_UNUSED void *fl_tier_realloc(void *p, size_t osz, size_t nsz, FlZone *tz) { if (!tz) return fl_aux_realloc(p, osz, nsz); void *np = fl_zone_alloc(tz, nsz); if (p && osz > 0) memcpy(np, p, osz < nsz ? osz : nsz); return np; }\n"
        "static inline FL_MAYBE_UNUSED void fl_tier_free(void *p, size_t sz, FlZone *tz) { if (!tz) fl_aux_free(p, sz); }\n\n"
        "static inline FlObj *fl_obj_alloc_in(const FlTypeDesc *desc, size_t sz, FlZone *tz) {\n"
        "    FlObj *o;\n"
        "    if (tz) { o = (FlObj *)fl_zone_alloc(tz, sz); memset(o, 0, sz); o->rc = FL_RC_ZONE; o->zone = tz; }\n"
        "    else { o = (FlObj *)calloc(1, sz); if (!o) exit(1); o->rc = 1; o->zone = NULL; FL_FTM_LOCK(); _fl_stats._fl_f_live_objects++; _fl_stats._fl_f_live_bytes += (int64_t)sz; _fl_stats._fl_f_total_allocs++; FL_FTM_UNLOCK(); }\n"
        "    o->desc = desc; o->alloc_bytes = sz; o->purple_idx = -1; return o;\n}\n"
        "static inline FlObj *fl_obj_alloc(const FlTypeDesc *desc, size_t sz) { return fl_obj_alloc_in(desc, sz, _fl_cur_zone); }\n\n");
    sb_append(out,
        "static inline void fl_weak_unlink_nolock(FlWeakNode *wn) {\n"
        "    if (!wn || !wn->target) return;\n"
        "    if (wn->prev) wn->prev->next = wn->next; else wn->target->weaks = wn->next;\n"
        "    if (wn->next) wn->next->prev = wn->prev;\n"
        "    wn->prev = NULL; wn->next = NULL; wn->target = NULL;\n}\n"
        "static inline FL_MAYBE_UNUSED void fl_weak_unlink(FlWeakNode *wn) { FL_FTM_LOCK(); fl_weak_unlink_nolock(wn); FL_FTM_UNLOCK(); }\n"
        "static inline void fl_clear_weaks_nolock(FlObj *target) {\n"
        "    while (target->weaks) {\n"
        "        FlWeakNode *wn = target->weaks; target->weaks = wn->next;\n"
        "        if (wn->next) wn->next->prev = NULL;\n"
        "        if (wn->owner_slot) *wn->owner_slot = NULL;\n"
        "        wn->prev = NULL; wn->next = NULL; wn->target = NULL; wn->owner_slot = NULL;\n"
        "    }\n}\n"
        "static inline FL_MAYBE_UNUSED void fl_weak_set(FlObj *owner, FlWeakNode *wn, void **slot, FlObj *target) {\n"
        "    FL_FTM_LOCK();\n"
        "    fl_weak_unlink_nolock(wn);\n"
        "    *slot = target; wn->owner_slot = slot; wn->target = target;\n"
        "    if (!target) { FL_FTM_UNLOCK(); return; }\n"
        "    if (owner && owner->rc == FL_RC_ZONE) {\n"
        "        FlZone *oz = owner->zone;\n"
        "        if (oz->weak_n_count >= oz->weak_n_cap) { oz->weak_n_cap = oz->weak_n_cap ? oz->weak_n_cap * 2 : 8; oz->weak_nodes = (FlWeakNode **)realloc(oz->weak_nodes, oz->weak_n_cap * sizeof(FlWeakNode *)); if (!oz->weak_nodes) exit(1); }\n"
        "        oz->weak_nodes[oz->weak_n_count++] = wn;\n"
        "    }\n"
        "    if (target->rc == FL_RC_ZONE && !target->weaks) {\n"
        "        FlZone *tz = target->zone;\n"
        "        if (tz->weak_t_count >= tz->weak_t_cap) { tz->weak_t_cap = tz->weak_t_cap ? tz->weak_t_cap * 2 : 8; tz->weak_targets = (FlObj **)realloc(tz->weak_targets, tz->weak_t_cap * sizeof(FlObj *)); if (!tz->weak_targets) exit(1); }\n"
        "        tz->weak_targets[tz->weak_t_count++] = target;\n"
        "    }\n"
        "    wn->prev = NULL; wn->next = target->weaks;\n"
        "    if (target->weaks) target->weaks->prev = wn;\n"
        "    target->weaks = wn;\n"
        "    FL_FTM_UNLOCK();\n}\n\n"
        "static inline FL_MAYBE_UNUSED void fl_zone_enter(FlZone *z) {\n"
        "    z->prev = _fl_cur_zone; z->chunks = NULL; z->weak_targets = NULL; z->weak_t_count = 0; z->weak_t_cap = 0;\n"
        "    z->weak_nodes = NULL; z->weak_n_count = 0; z->weak_n_cap = 0; z->bytes_used = 0;\n"
        "    z->depth = _fl_cur_zone ? _fl_cur_zone->depth + 1 : 1; _fl_cur_zone = z;\n}\n"
        "static inline FL_MAYBE_UNUSED void fl_zone_exit(FlZone *z) {\n"
        "    FL_FTM_LOCK();\n"
        "    for (size_t i = 0; i < z->weak_n_count; i++) fl_weak_unlink_nolock(z->weak_nodes[i]);\n"
        "    free(z->weak_nodes);\n"
        "    for (size_t i = 0; i < z->weak_t_count; i++) fl_clear_weaks_nolock(z->weak_targets[i]);\n"
        "    free(z->weak_targets);\n"
        "    _fl_stats._fl_f_zone_bytes -= (int64_t)z->bytes_used;\n"
        "    _fl_stats._fl_f_zone_resets++;\n"
        "    FlZoneChunk *ch = z->chunks;\n"
        "    while (ch) { FlZoneChunk *nx = ch->next; if (!ch->oversized && _fl_free_chunk_count < 64) { ch->next = _fl_free_chunks; _fl_free_chunks = ch; _fl_free_chunk_count++; } else free(ch); ch = nx; }\n"
        "    FL_FTM_UNLOCK();\n"
        "    _fl_cur_zone = z->prev;\n}\n\n");
    sb_append(out,
        "static int64_t fl_mem_collect_cycles(void);\n"
        "static inline void fl_retain(FlObj *o) { if (!o || o->rc == FL_RC_ZONE) return; FL_FTM_LOCK(); o->rc++; o->color = FL_COL_BLACK; FL_FTM_UNLOCK(); }\n"
        "static void fl_release(FlObj *o);\n"
        "static void fl_release_cb(FlObj *c, void *ctx) { (void)ctx; fl_release(c); }\n"
        "static void fl_free_obj(FlObj *o) {\n"
        "    _fl_in_free++;\n"
        "    if (o->purple_idx >= 0) { _fl_purple[o->purple_idx] = NULL; o->purple_idx = -1; if (_fl_purple_live > 0) _fl_purple_live--; }\n"
        "    fl_clear_weaks_nolock(o);\n"
        "    if (o->desc && o->desc->trace) o->desc->trace(o, fl_release_cb, NULL);\n"
        "    if (o->desc && o->desc->drop_raw) o->desc->drop_raw(o);\n"
        "    _fl_stats._fl_f_live_bytes -= (int64_t)o->alloc_bytes;\n"
        "    _fl_stats._fl_f_live_objects--;\n"
        "    _fl_stats._fl_f_total_frees++;\n"
        "    free(o);\n"
        "    _fl_in_free--;\n}\n"
        "static void fl_possible_root(FlObj *o) {\n"
        "    if (o->color == FL_COL_PURPLE) return;\n"
        "    o->color = FL_COL_PURPLE;\n"
        "    if (o->purple_idx < 0) {\n"
        "        if (_fl_purple_len >= _fl_purple_cap) { _fl_purple_cap = _fl_purple_cap ? _fl_purple_cap * 2 : 128; _fl_purple = (FlObj **)realloc(_fl_purple, _fl_purple_cap * sizeof(FlObj *)); if (!_fl_purple) exit(1); }\n"
        "        o->purple_idx = (int64_t)_fl_purple_len;\n"
        "        _fl_purple[_fl_purple_len++] = o;\n"
        "        _fl_purple_live++;\n"
        "        if (_fl_auto_collect && !_fl_collecting && _fl_in_free == 0 && _fl_purple_live >= FL_AUTO_GC_THRESHOLD) (void)fl_mem_collect_cycles();\n"
        "    }\n}\n"
        "static void fl_release(FlObj *o) {\n"
        "    if (!o || o->rc == FL_RC_ZONE) return;\n"
        "    FL_FTM_LOCK();\n"
        "    o->rc--;\n"
        "    if (o->rc == 0) { fl_free_obj(o); FL_FTM_UNLOCK(); return; }\n"
        "    if (o->desc && o->desc->can_cycle) fl_possible_root(o);\n"
        "    FL_FTM_UNLOCK();\n}\n\n");
    sb_append(out,
        "static void fl_mark_gray(FlObj *s);\n"
        "static void fl_mark_gray_cb(FlObj *c, void *ctx) { (void)ctx; if (c && c->rc != FL_RC_ZONE && c->desc && c->desc->can_cycle) { c->rc--; fl_mark_gray(c); } }\n"
        "static void fl_mark_gray(FlObj *s) { if (s->color != FL_COL_GRAY) { s->color = FL_COL_GRAY; if (s->desc->trace) s->desc->trace(s, fl_mark_gray_cb, NULL); } }\n"
        "static void fl_scan_black(FlObj *s);\n"
        "static void fl_scan_black_cb(FlObj *c, void *ctx) { (void)ctx; if (c && c->rc != FL_RC_ZONE && c->desc && c->desc->can_cycle) { c->rc++; if (c->color != FL_COL_BLACK) fl_scan_black(c); } }\n"
        "static void fl_scan_black(FlObj *s) { s->color = FL_COL_BLACK; if (s->desc->trace) s->desc->trace(s, fl_scan_black_cb, NULL); }\n"
        "static void fl_scan(FlObj *s);\n"
        "static void fl_scan_cb(FlObj *c, void *ctx) { (void)ctx; if (c && c->rc != FL_RC_ZONE && c->desc && c->desc->can_cycle) fl_scan(c); }\n"
        "static void fl_scan(FlObj *s) { if (s->color == FL_COL_GRAY) { if (s->rc > 0) fl_scan_black(s); else { s->color = FL_COL_WHITE; if (s->desc->trace) s->desc->trace(s, fl_scan_cb, NULL); } } }\n"
        "static void fl_collect_white(FlObj *s);\n"
        "static void fl_collect_white_cb(FlObj *c, void *ctx) { (void)ctx; if (c && c->rc != FL_RC_ZONE && c->desc && c->desc->can_cycle && c->color == FL_COL_WHITE && !(c->flags & FL_FLAG_COLLECTED)) fl_collect_white(c); }\n"
        "static void fl_collect_white(FlObj *s) {\n"
        "    s->color = FL_COL_BLACK; s->flags |= FL_FLAG_COLLECTED;\n"
        "    if (_fl_gc_garbage_len >= _fl_gc_garbage_cap) { _fl_gc_garbage_cap = _fl_gc_garbage_cap ? _fl_gc_garbage_cap * 2 : 64; _fl_gc_garbage = (FlObj **)realloc(_fl_gc_garbage, _fl_gc_garbage_cap * sizeof(FlObj *)); if (!_fl_gc_garbage) exit(1); }\n"
        "    _fl_gc_garbage[_fl_gc_garbage_len++] = s;\n"
        "    if (s->desc->trace) s->desc->trace(s, fl_collect_white_cb, NULL);\n}\n"
        "static void fl_release_noncyclic_cb(FlObj *c, void *ctx) { (void)ctx; if (c && c->rc != FL_RC_ZONE && c->desc && !c->desc->can_cycle) fl_release(c); }\n"
        "static int64_t fl_mem_collect_cycles(void) {\n"
        "    FL_FTM_LOCK();\n"
        "    if (_fl_collecting || _fl_purple_len == 0) { FL_FTM_UNLOCK(); return INT64_C(0); }\n"
        "    _fl_collecting = true;\n"
        "    FlObj **roots = (FlObj **)malloc(_fl_purple_len * sizeof(FlObj *)); size_t rc = 0;\n"
        "    if (!roots) exit(1);\n"
        "    for (size_t i = 0; i < _fl_purple_len; i++) {\n"
        "        FlObj *s = _fl_purple[i]; if (!s) continue;\n"
        "        s->purple_idx = -1;\n"
        "        if (s->color == FL_COL_PURPLE && s->rc > 0) { fl_mark_gray(s); roots[rc++] = s; }\n"
        "    }\n"
        "    _fl_purple_len = 0; _fl_purple_live = 0;\n"
        "    for (size_t i = 0; i < rc; i++) fl_scan(roots[i]);\n"
        "    _fl_gc_garbage_len = 0;\n"
        "    for (size_t i = 0; i < rc; i++) if (roots[i]->color == FL_COL_WHITE && !(roots[i]->flags & FL_FLAG_COLLECTED)) fl_collect_white(roots[i]);\n"
        "    free(roots);\n"
        "    int64_t freed = (int64_t)_fl_gc_garbage_len;\n"
        "    for (size_t i = 0; i < _fl_gc_garbage_len; i++) fl_clear_weaks_nolock(_fl_gc_garbage[i]);\n"
        "    for (size_t i = 0; i < _fl_gc_garbage_len; i++) {\n"
        "        FlObj *g = _fl_gc_garbage[i];\n"
        "        if (g->desc->trace) g->desc->trace(g, fl_release_noncyclic_cb, NULL);\n"
        "        if (g->desc->drop_raw) g->desc->drop_raw(g);\n"
        "    }\n"
        "    for (size_t i = 0; i < _fl_gc_garbage_len; i++) {\n"
        "        FlObj *g = _fl_gc_garbage[i];\n"
        "        _fl_stats._fl_f_live_bytes -= (int64_t)g->alloc_bytes;\n"
        "        _fl_stats._fl_f_live_objects--;\n"
        "        _fl_stats._fl_f_total_frees++;\n"
        "        _fl_stats._fl_f_cycles_collected++;\n"
        "        free(g);\n"
        "    }\n"
        "    _fl_gc_garbage_len = 0;\n"
        "    _fl_collecting = false;\n"
        "    FL_FTM_UNLOCK();\n"
        "    return freed;\n}\n\n");
    sb_append(out,
        "static inline size_t fl_prom_hash(FlObj *p) { uint64_t x = (uint64_t)(uintptr_t)p; x ^= x >> 33; x *= UINT64_C(0xff51afd7ed558ccd); x ^= x >> 33; return (size_t)x; }\n"
        "static void fl_prom_map_grow(FlPromCtx *ctx, size_t nc) {\n"
        "    FlPromEntry *old = ctx->map; size_t oc = ctx->map_cap;\n"
        "    ctx->map = (FlPromEntry *)calloc(nc, sizeof(FlPromEntry)); if (!ctx->map) exit(1);\n"
        "    ctx->map_cap = nc; ctx->map_used = 0; size_t mask = nc - 1;\n"
        "    for (size_t o = 0; o < oc; o++) if (old[o].src) {\n"
        "        size_t i = fl_prom_hash(old[o].src) & mask; while (ctx->map[i].src) i = (i + 1) & mask;\n"
        "        ctx->map[i] = old[o]; ctx->map_used++;\n"
        "    }\n    free(old);\n}\n"
        "static FlObj *fl_prom_lookup(const FlPromCtx *ctx, FlObj *src) {\n"
        "    if (!ctx->map_cap || !src) return NULL;\n"
        "    size_t mask = ctx->map_cap - 1, i = fl_prom_hash(src) & mask;\n"
        "    while (ctx->map[i].src) { if (ctx->map[i].src == src) return ctx->map[i].dst; i = (i + 1) & mask; }\n"
        "    return NULL;\n}\n"
        "static FlObj *fl_prom_edge(FlPromCtx *ctx, FlObj *src) {\n"
        "    if (!src) return NULL;\n"
        "    if (src->rc != FL_RC_ZONE) { fl_retain(src); return src; }\n"
        "    if (src->zone->depth <= ctx->target_depth) return src;\n"
        "    FlObj *ex = fl_prom_lookup(ctx, src);\n"
        "    if (ex) { fl_retain(ex); return ex; }\n"
        "    if ((ctx->map_used + 1) * 2 >= ctx->map_cap) fl_prom_map_grow(ctx, ctx->map_cap ? ctx->map_cap * 2 : 32);\n"
        "    FlObj *dst = fl_obj_alloc_in(src->desc, src->alloc_bytes, ctx->target_zone);\n"
        "    FL_FTM_LOCK(); _fl_stats._fl_f_promotions++; FL_FTM_UNLOCK();\n"
        "    size_t mask = ctx->map_cap - 1, i = fl_prom_hash(src) & mask; while (ctx->map[i].src) i = (i + 1) & mask;\n"
        "    ctx->map[i].src = src; ctx->map[i].dst = dst; ctx->map_used++;\n"
        "    if (ctx->work_len >= ctx->work_cap) { ctx->work_cap = ctx->work_cap ? ctx->work_cap * 2 : 32; ctx->work = (FlPromEntry *)realloc(ctx->work, ctx->work_cap * sizeof(FlPromEntry)); if (!ctx->work) exit(1); }\n"
        "    ctx->work[ctx->work_len].src = src; ctx->work[ctx->work_len].dst = dst; ctx->work_len++;\n"
        "    return dst;\n}\n"
        "static inline FL_MAYBE_UNUSED FlObj *fl_prom_fix_weak(const FlPromCtx *ctx, FlObj *old_t) {\n"
        "    if (!old_t) return NULL;\n"
        "    FlObj *mp = fl_prom_lookup(ctx, old_t);\n"
        "    if (mp) return mp;\n"
        "    if (old_t->rc == FL_RC_ZONE && old_t->zone->depth > ctx->target_depth) return NULL;\n"
        "    return old_t;\n}\n"
        "static inline void fl_prom_finish(FlPromCtx *ctx) {\n"
        "    if (ctx->work_len > 0) {\n"
        "        for (size_t i = 0; i < ctx->work_len; i++) {\n"
        "            FlPromEntry e = ctx->work[i];\n"
        "            if (e.src->desc->copy_payload) e.src->desc->copy_payload(e.dst, e.src, ctx);\n"
        "        }\n"
        "        for (size_t i = 0; i < ctx->work_len; i++) {\n"
        "            FlPromEntry e = ctx->work[i];\n"
        "            if (e.src->desc->fix_weaks) e.src->desc->fix_weaks(e.dst, e.src, ctx);\n"
        "        }\n"
        "        free(ctx->map); free(ctx->work);\n"
        "    }\n}\n"
        "static FlObj *fl_promote_to(FlObj *root, FlZone *tz) {\n"
        "    FlPromCtx ctx = {0}; ctx.target_zone = tz; ctx.target_depth = tz ? tz->depth : 0;\n"
        "    FlObj *res = fl_prom_edge(&ctx, root);\n"
        "    fl_prom_finish(&ctx); return res;\n}\n\n");
    sb_append(out,
        "static inline void fl_tmp_push_new(FlObj *o) {\n"
        "    if (!o || o->rc == FL_RC_ZONE) return;\n"
        "    if (_fl_tmp_len >= _fl_tmp_cap) { _fl_tmp_cap = _fl_tmp_cap ? _fl_tmp_cap * 2 : 64; _fl_temps = (FlObj **)realloc(_fl_temps, _fl_tmp_cap * sizeof(FlObj *)); if (!_fl_temps) exit(1); }\n"
        "    _fl_temps[_fl_tmp_len++] = o;\n}\n"
        "static inline FL_MAYBE_UNUSED void fl_tmp_push_str_new(FlStr s) { fl_tmp_push_new((FlObj *)s.owner); }\n"
        "static inline void fl_tmp_drain(size_t mark) { while (_fl_tmp_len > mark) fl_release(_fl_temps[--_fl_tmp_len]); }\n"
        "static inline FL_MAYBE_UNUSED void fl_str_retain(FlStr s) { fl_retain((FlObj *)s.owner); }\n"
        "static inline void fl_str_release(FlStr s) { fl_release((FlObj *)s.owner); }\n"
        "static inline FlObj *fl_assign_obj_val(FlObj *old_o, FlObj *new_o, FlZone *tz) {\n"
        "    int32_t td = tz ? tz->depth : 0;\n"
        "    if (new_o && new_o->rc == FL_RC_ZONE && new_o->zone->depth > td) { FlObj *p = fl_promote_to(new_o, tz); fl_release(old_o); return p; }\n"
        "    fl_retain(new_o); fl_release(old_o); return new_o;\n}\n"
        "static inline FL_MAYBE_UNUSED FlStr fl_assign_str_val(FlStr old_s, FlStr new_s, FlZone *tz) {\n"
        "    if (!new_s.owner) { fl_str_release(old_s); return new_s; }\n"
        "    FlStrBuf *nb = (FlStrBuf *)fl_assign_obj_val((FlObj *)old_s.owner, (FlObj *)new_s.owner, tz);\n"
        "    return (FlStr){ nb->data, nb };\n}\n"
        "static void fl_cp_strbuf(FlObj *do_, const FlObj *so, FlPromCtx *ctx) { (void)ctx; FlStrBuf *d = (FlStrBuf *)do_; const FlStrBuf *s = (const FlStrBuf *)so; d->len = s->len; memcpy(d->data, s->data, s->len + 1); }\n"
        "static const FlTypeDesc fl_td_strbuf = { \"str\", false, NULL, NULL, fl_cp_strbuf, NULL };\n"
        "static inline FL_MAYBE_UNUSED FlStr fl_str_new_copy(const char *s, size_t len) {\n"
        "    FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + len);\n"
        "    b->len = len; if (len > 0) memcpy(b->data, s, len); b->data[len] = '\\0';\n"
        "    fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b };\n}\n"
        "static inline FL_MAYBE_UNUSED FlStr fl_str_new_arc(const char *s, size_t len) {\n"
        "    FlStrBuf *b = (FlStrBuf *)fl_obj_alloc_in(&fl_td_strbuf, sizeof(FlStrBuf) + len, NULL);\n"
        "    b->len = len; if (len > 0) memcpy(b->data, s, len); b->data[len] = '\\0';\n"
        "    return (FlStr){ b->data, b };\n}\n");
    if (cg->need_mem_stats) sb_append(out, "static inline FlR_MemStats fl_mem_stats(void) { FL_FTM_LOCK(); FlR_MemStats r = _fl_stats; FL_FTM_UNLOCK(); return r; }\n");
    if (cg->need_mem_auto_gc) sb_append(out, "static inline void fl_mem_set_auto_collect(bool en) { FL_FTM_LOCK(); _fl_auto_collect = en; FL_FTM_UNLOCK(); }\n");
    sb_append(out, "\n");

    if (cg->has_any_try) {
        sb_append(out,
            "typedef struct FlTryFrame { jmp_buf env; struct FlTryFrame *prev; FlZone *saved_zone; size_t saved_tmp; } FlTryFrame;\n"
            "FL_TLS_STATIC FlTryFrame *_fl_try_top = NULL;\n"
            "FL_TLS_STATIC FlStr _fl_err_msg = { \"\", NULL };\n"
            "static void fl_throw(FlStr msg) {\n"
            "    FlStr safe = msg.data ? msg : FL_STR(\"runtime error\");\n"
            "    _fl_err_msg = fl_assign_str_val(_fl_err_msg, safe, NULL);\n"
            "    if (_fl_try_top != NULL) {\n"
            "        FlTryFrame *f = _fl_try_top; _fl_try_top = f->prev;\n"
            "        fl_tmp_drain(f->saved_tmp);\n"
            "        while (_fl_cur_zone != f->saved_zone) fl_zone_exit(_fl_cur_zone);\n"
            "        longjmp(f->env, 1);\n"
            "    }\n"
            "    fprintf(stderr, \"Runtime error: %s\\n\", _fl_err_msg.data); exit(1);\n}\n\n");
    } else if (cg->need_throw) {
        sb_append(out, "static void fl_throw(FlStr msg) { fprintf(stderr, \"Runtime error: %s\\n\", msg.data ? msg.data : \"runtime error\"); exit(1); }\n\n");
    }
    if (cg->need_throw) {
        sb_append(out,
            "static FL_MAYBE_UNUSED void fl_throw_fmt(const char *fmt, ...) {\n"
            "    va_list ap, ap2; va_start(ap, fmt); va_copy(ap2, ap);\n"
            "    int n = vsnprintf(NULL, 0, fmt, ap); va_end(ap);\n"
            "    if (n < 0) { va_end(ap2); fl_throw(FL_STR(\"runtime error\")); }\n"
            "    char *buf = (char *)malloc((size_t)n + 1); if (!buf) exit(1);\n"
            "    vsnprintf(buf, (size_t)n + 1, fmt, ap2); va_end(ap2);\n"
            "    FlStr s = fl_str_new_copy(buf, (size_t)n); free(buf);\n"
            "    fl_throw(s);\n}\n\n");
    }

    for (size_t i = 0; i < cg->prog->enum_count; i++) {
        const EnumDecl *en = &cg->prog->enums[i];
        sb_append(out, "typedef enum {\n");
        for (size_t v = 0; v < en->variant_count; v++) {
            sb_printf(out, "    _fl_e_%s_%s = %lu%s\n", en->name, en->variants[v].name,
                      (unsigned long)v, v + 1 < en->variant_count ? "," : "");
        }
        sb_printf(out, "} FlE_%s;\n\n", en->name);
        if (cg->enum_need_name[i]) {
            sb_printf(out, "static const char *fl_ename_%s(FlE_%s v) {\n    switch (v) {\n", en->name, en->name);
            for (size_t v = 0; v < en->variant_count; v++)
                sb_printf(out, "    case _fl_e_%s_%s: return \"%s\";\n", en->name, en->variants[v].name, en->variants[v].name);
            sb_append(out, "    }\n    return \"<unknown>\";\n}\n\n");
        }
    }

    /* Forward typedefs for structs/unions, lists, maps, tuples, and function pointer types */
    for (size_t i = 0; i < cg->struct_count; i++) {
        const char *kw = cg->structs[i].is_raw ? (cg->structs[i].is_union ? "union" : "struct") : "struct";
        const char *pfx = cg->structs[i].is_raw ? "FlR" : "FlS";
        sb_printf(out, "typedef %s %s_%s %s_%s;\n", kw, pfx, cg->structs[i].name, pfx, cg->structs[i].name);
    }
    for (size_t i = 0; i < cg->prog->iface_count; i++) {
        const char *in = cg->prog->ifaces[i].name;
        sb_printf(out, "typedef struct FlI_%s FlI_%s;\ntypedef struct FlIF_%s { FlObj *obj; const FlI_%s *vtbl; } FlIF_%s;\n", in, in, in, in, in);
    }
    for (size_t i = 0; i < cg->list_count; i++) sb_printf(out, "typedef struct FlL_%s FlL_%s;\n", cg->lists[i].key, cg->lists[i].key);
    for (size_t i = 0; i < cg->map_count; i++)  sb_printf(out, "typedef struct Fl_%s Fl_%s;\n", cg->maps[i].key, cg->maps[i].key);
    for (size_t i = 0; i < cg->tuple_count; i++) sb_printf(out, "typedef struct Fl_%s Fl_%s;\n", cg->tuples[i].key, cg->tuples[i].key);
    sb_append(out, "\n");
    emit_fntype_typedefs(cg, out);

    /* Null-check helpers for typed pointers & function pointers */
    if (cg->has_any_try || cg->need_throw)
        sb_append(out, "static inline FL_MAYBE_UNUSED void *fl_chk_ptr(void *p, const char *msg) { if (!p) fl_throw(FL_STR(msg)); return p; }\n\n");
    else
        sb_append(out, "static inline FL_MAYBE_UNUSED void *fl_chk_ptr(void *p, const char *msg) { if (!p) { fprintf(stderr, \"Runtime error: %s\\n\", msg); exit(1); } return p; }\n\n");
    for (size_t i = 0; i < cg->fntype_count; i++) {
        if (!cg->fntypes[i].need_chk) continue;
        const char *k = cg->fntypes[i].key;
        sb_printf(out, "static Fl_%s fl_chk_%s(Fl_%s fn) { if (!fn) fl_throw(FL_STR(\"called null function pointer\")); return fn; }\n", k, k, k);
    }
    sb_append(out, "\n");

    if (cg->need_json)    emit_json_runtime(out);
    if (cg->need_threads) emit_thread_runtime(out);

    /* Emit value types (raw structs/unions, fixed arrays, tuples) in topological dependency order */
    for (size_t i = 0; i < cg->struct_count; i++) if (cg->structs[i].is_raw) emit_raw_struct_def(cg, (int)i, out);
    for (size_t i = 0; i < cg->farr_count; i++) emit_fixed_arr_def(cg, (int)i, out);
    for (size_t i = 0; i < cg->tuple_count; i++) emit_tuple_def(cg, (int)i, out);
    if (cg->farr_count > 0) sb_append(out, "\n");
    emit_extern_protos(cg, out);

    /* Forward declarations for all methods & top-level/generic/lambda functions */
    for (size_t i = 0; i < cg->struct_count; i++)
        for (size_t m = 0; m < cg->structs[i].method_count; m++) {
            emit_fn_sig(cg, &cg->structs[i].methods[m], &cg->structs[i], out);
            sb_append(out, ";\n");
        }
    for (size_t i = 0; i < cg->func_count; i++) {
        emit_fn_sig(cg, &cg->funcs[i], NULL, out);
        sb_append(out, ";\n");
    }
    if (cg->func_count > 0 || cg->struct_count > 0) sb_append(out, "\n");

    for (size_t i = 0; i < cg->prog->const_count; i++) {
        char *ct = c_type_str(cg->const_vals[i].type);
        sb_printf(out, "static FL_MAYBE_UNUSED const %s%s_fl_c_%s = ", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", cg->prog->consts[i].name);
        free(ct); emit_const_val(cg, &cg->const_vals[i], out); sb_append(out, ";\n");
    }
    if (cg->prog->const_count > 0) sb_append(out, "\n");
    emit_u16_lits(cg, out);

    /* Emit global variables after value types and function prototypes exist */
    emit_globals(cg, out);

    /* List & map & heap struct definitions (all start with FlObj hdr) */
    for (size_t i = 0; i < cg->list_count; i++) {
        char *ce = c_type_str(cg->lists[i].type->elem);
        sb_printf(out, "struct FlL_%s { FlObj hdr; %s *data; size_t len; size_t cap; };\n", cg->lists[i].key, ce);
        free(ce);
    }
    if (cg->list_count > 0) sb_append(out, "\n");
    for (size_t i = 0; i < cg->map_count; i++) {
        char *ck = c_type_str(cg->maps[i].type->key), *cv = c_type_str(cg->maps[i].type->elem);
        const char *k = cg->maps[i].key;
        sb_printf(out, "typedef struct { uint8_t state; %s key; %s val; } FlE_%s;\n"
                       "struct Fl_%s { FlObj hdr; FlE_%s *entries; size_t len; size_t used; size_t cap; };\n\n",
                  ck, cv, k, k, k);
        free(ck); free(cv);
    }
    for (size_t i = 0; i < cg->struct_count; i++) {
        const StructDecl *st = &cg->structs[i];
        if (st->is_raw) continue;
        sb_printf(out, "struct FlS_%s {\n    FlObj hdr;\n", st->name);
        if (struct_is_oop(cg, (int)i)) {
            sb_append(out, "    const void *_fl_vptr;\n    uint32_t _fl_tid;\n");
        }
        for (size_t f = 0; f < st->field_count; f++) {
            char *ct = c_type_str(st->fields[f].type);
            sb_printf(out, "    %s%s_fl_f_%s;\n", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", st->fields[f].name);
            if (st->fields[f].is_weak) sb_printf(out, "    FlWeakNode _fl_wn_%s;\n", st->fields[f].name);
            free(ct);
        }
        sb_append(out, "};\n\n");
    }

    /* v2.2 Interfaces: fat-pointer vtables, assign helpers, dispatch wrappers, struct impl tables
     * Emitted before value/list/map ARC helpers so containers of interface values can call fl_assign_IF_*. */
    if (cg->prog->iface_count > 0) {
        for (size_t i = 0; i < cg->prog->iface_count; i++) {
            const char *in = cg->prog->ifaces[i].name;
            sb_printf(out, "struct FlI_%s {\n", in);
            sb_append(out, "    const char *_fl_tname;\n    uint32_t _fl_tid;\n");
            for (size_t m = 0; m < cg->prog->ifaces[i].method_count; m++) {
                const FuncDecl *fn = &cg->prog->ifaces[i].methods[m];
                char *rt = c_type_str(fn->ret_type);
                sb_printf(out, "    %s (*%s)(void *", rt, fn->name);
                free(rt);
                for (size_t p = 0; p < fn->param_count; p++) {
                    char *pt = c_type_str(fn->params[p].type);
                    sb_printf(out, ", %s", pt); free(pt);
                }
                sb_append(out, ");\n");
            }
            sb_printf(out, "};\n");
            sb_printf(out, "static inline FL_MAYBE_UNUSED FlStr _fl_itname_%s(FlIF_%s _fl_i) { return (_fl_i.obj && _fl_i.vtbl) ? FL_STR(_fl_i.vtbl->_fl_tname) : FL_STR(\"null\"); }\n", in, in);
            sb_printf(out, "static inline FL_MAYBE_UNUSED uint32_t _fl_itid_%s(FlIF_%s _fl_i) { return (_fl_i.obj && _fl_i.vtbl) ? _fl_i.vtbl->_fl_tid : 0u; }\n", in, in);
            sb_printf(out, "static inline FL_MAYBE_UNUSED FlIF_%s fl_assign_IF_%s(FlIF_%s old_i, FlIF_%s new_i, FlZone *tz) { FlObj *no = fl_assign_obj_val(old_i.obj, new_i.obj, tz); return (FlIF_%s){ no, no ? new_i.vtbl : NULL }; }\n", in, in, in, in, in);
            for (size_t m = 0; m < cg->prog->ifaces[i].method_count; m++) {
                const FuncDecl *fn = &cg->prog->ifaces[i].methods[m];
                char *rt = c_type_str(fn->ret_type);
                bool is_void = (fn->ret_type->kind == TY_NONE);
                sb_printf(out, "static FL_MAYBE_UNUSED %s%s_fl_icall_%s_%s(FlIF_%s _fl_i",
                          rt, rt[strlen(rt) - 1] == '*' ? "" : " ", in, fn->name, in);
                for (size_t p = 0; p < fn->param_count; p++) {
                    char *pt = c_type_str(fn->params[p].type);
                    sb_printf(out, ", %s%s_fl_a_%lu", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", (unsigned long)p); free(pt);
                }
                sb_printf(out, ") { if (!_fl_i.obj || !_fl_i.vtbl) fl_throw(FL_STR(\"null interface dereference\")); %s_fl_i.vtbl->%s(_fl_i.obj",
                          is_void ? "" : "return ", fn->name);
                for (size_t p = 0; p < fn->param_count; p++) sb_printf(out, ", _fl_a_%lu", (unsigned long)p);
                sb_append(out, "); }\n");
                free(rt);
            }
        }
        for (size_t s = 0; s < cg->struct_count; s++) {
            const StructDecl *st = &cg->structs[s];
            if (st->is_raw || st->iface_count == 0) continue;
            for (size_t k = 0; k < st->iface_count; k++) {
                int ii = find_iface_idx(cg, st->ifaces[k]);
                if (ii < 0) continue;
                const char *in = cg->prog->ifaces[ii].name;
                for (size_t m = 0; m < cg->prog->ifaces[ii].method_count; m++) {
                    const FuncDecl *fn = &cg->prog->ifaces[ii].methods[m];
                    char *rt = c_type_str(fn->ret_type);
                    bool is_void = (fn->ret_type->kind == TY_NONE);
                    bool use_vcall = false;
                    const StructDecl *vroot = NULL;
                    if (struct_is_oop(cg, (int)s)) {
                        int vridx = struct_root_idx(cg, (int)s);
                        if (vridx >= 0 && lookup_method(&cg->structs[vridx], fn->name)) {
                            use_vcall = true;
                            vroot = &cg->structs[vridx];
                        }
                    }
                    if (use_vcall) {
                        sb_printf(out, "static FL_MAYBE_UNUSED %s%s_fl_vcall_%s_%s(FlS_%s *",
                                  rt, rt[strlen(rt) - 1] == '*' ? "" : " ", vroot->name, fn->name, vroot->name);
                        for (size_t p = 0; p < fn->param_count; p++) {
                            char *pt = c_type_str(fn->params[p].type);
                            sb_printf(out, ", %s", pt); free(pt);
                        }
                        sb_append(out, ");\n");
                    }
                    sb_printf(out, "static FL_MAYBE_UNUSED %s%s_fl_ith_%s_%s_%s(void *_fl_o",
                              rt, rt[strlen(rt) - 1] == '*' ? "" : " ", st->name, in, fn->name);
                    for (size_t p = 0; p < fn->param_count; p++) {
                        char *pt = c_type_str(fn->params[p].type);
                        sb_printf(out, ", %s%s_fl_a_%lu", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", (unsigned long)p); free(pt);
                    }
                    if (use_vcall) {
                        sb_printf(out, ") { %s_fl_vcall_%s_%s((FlS_%s *)_fl_o", is_void ? "" : "return ", vroot->name, fn->name, vroot->name);
                    } else {
                        sb_printf(out, ") { %s_fl_m_%s_%s((FlS_%s *)_fl_o", is_void ? "" : "return ", st->name, fn->name, st->name);
                    }
                    for (size_t p = 0; p < fn->param_count; p++) sb_printf(out, ", _fl_a_%lu", (unsigned long)p);
                    sb_append(out, "); }\n");
                    free(rt);
                }
                sb_printf(out, "static FL_MAYBE_UNUSED const FlI_%s _fl_itbl_%s_%s = { \"", in, st->name, in);
                sb_append_cstr_body(out, st->name, strlen(st->name), false);
                sb_printf(out, "\", %uu", (unsigned int)(s + 1));
                for (size_t m = 0; m < cg->prog->ifaces[ii].method_count; m++) {
                    sb_printf(out, ", _fl_ith_%s_%s_%s", st->name, in, cg->prog->ifaces[ii].methods[m].name);
                }
                sb_append(out, " };\n");
            }
        }
        sb_append(out, "\n");
    }

    /* Value-type ARC helper prototypes & impls (for fixed arrays / tuples containing managed types) */
    for (size_t i = 0; i < cg->farr_count; i++) emit_value_arc_proto(cg, cg->farrs[i].type, cg->farrs[i].key, out);
    for (size_t i = 0; i < cg->tuple_count; i++) emit_value_arc_proto(cg, cg->tuples[i].type, cg->tuples[i].key, out);
    for (size_t i = 0; i < cg->farr_count; i++) emit_value_arc_impl(cg, cg->farrs[i].type, cg->farrs[i].key, out);
    for (size_t i = 0; i < cg->tuple_count; i++) emit_value_arc_impl(cg, cg->tuples[i].type, cg->tuples[i].key, out);

    /* Helper prototypes & impls */
    for (size_t i = 0; i < cg->farr_count; i++) emit_fixed_arr_at_impl(cg, &cg->farrs[i], out);
    for (size_t i = 0; i < cg->list_count; i++) emit_list_proto(&cg->lists[i], out);
    for (size_t i = 0; i < cg->map_count; i++)  emit_map_proto(&cg->maps[i], out);
    for (size_t i = 0; i < cg->struct_count; i++) {
        const StructDecl *st = &cg->structs[i];
        if (st->is_raw) continue;
        if (cg->struct_need_new[i]) sb_printf(out, "static FlS_%s *fl_snew_%s(void);\n", st->name, st->name);
        if (cg->struct_need_cons[i]) {
            sb_printf(out, "static FlS_%s *fl_scons_%s(", st->name, st->name);
            if (st->field_count == 0) sb_append(out, "void");
            else for (size_t f = 0; f < st->field_count; f++) {
                if (f > 0) sb_append(out, ", ");
                char *ct = c_type_str(st->fields[f].type);
                sb_printf(out, "%s%s_fl_a_%lu", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", (unsigned long)f); free(ct);
            }
            sb_append(out, ");\n");
        }
    }
    sb_append(out, "\n");
    for (size_t i = 0; i < cg->list_count; i++) emit_list_impl(cg, &cg->lists[i], out);
    for (size_t i = 0; i < cg->map_count; i++)  emit_map_impl(cg, &cg->maps[i], out);

    /* v2.2 OOP runtime type hierarchy table, virtual dispatch thunks & vtables */
    {
        bool any_oop = false;
        for (size_t i = 0; i < cg->struct_count; i++) if (struct_is_oop(cg, (int)i)) { any_oop = true; break; }
        if (any_oop) {
            sb_append(out, "static FL_MAYBE_UNUSED const char *const _fl_type_names[] = { \"null\"");
            for (size_t i = 0; i < cg->struct_count; i++) {
                sb_append(out, ", \"");
                sb_append_cstr_body(out, cg->structs[i].name, strlen(cg->structs[i].name), false);
                sb_append(out, "\"");
            }
            sb_append(out, " };\n");
            sb_append(out, "static FL_MAYBE_UNUSED const uint32_t _fl_parent_tid[] = { 0");
            for (size_t i = 0; i < cg->struct_count; i++) {
                int pt = 0;
                if (!cg->structs[i].is_raw && cg->structs[i].base_name) {
                    int bi = find_struct_idx(cg, cg->structs[i].base_name);
                    if (bi >= 0) pt = bi + 1;
                }
                sb_printf(out, ", %du", (unsigned int)pt);
            }
            sb_append(out, " };\n");
            /* Forward declare all OOP struct methods */
            for (size_t i = 0; i < cg->struct_count; i++) {
                if (!struct_is_oop(cg, (int)i)) continue;
                const StructDecl *st = &cg->structs[i];
                for (size_t m = 0; m < st->method_count; m++) {
                    emit_fn_sig(cg, &st->methods[m], st, out);
                    sb_append(out, ";\n");
                }
            }
            /* Emit FlV_<Root>, _fl_isa_<Root>, and _fl_vcall_<Root>_<m> per hierarchy root */
            for (size_t i = 0; i < cg->struct_count; i++) {
                if (!struct_is_oop(cg, (int)i) || cg->structs[i].base_name != NULL) continue;
                const StructDecl *root = &cg->structs[i];
                sb_printf(out, "static FL_MAYBE_UNUSED inline bool _fl_isa_%s(const FlS_%s *o, uint32_t target) {\n", root->name, root->name);
                sb_append(out, "    if (!o) return false;\n    uint32_t t = o->_fl_tid;\n    while (t) { if (t == target) return true; t = _fl_parent_tid[t]; }\n    return false;\n}\n");
                sb_printf(out, "static FL_MAYBE_UNUSED inline FlStr _fl_tname_%s(const FlS_%s *o) { return (o && o->_fl_tid <= %uu) ? FL_STR(_fl_type_names[o->_fl_tid]) : FL_STR(\"null\"); }\n", root->name, root->name, (unsigned int)cg->struct_count);
                sb_printf(out, "static FL_MAYBE_UNUSED inline uint32_t _fl_tid_%s(const FlS_%s *o) { return o ? o->_fl_tid : 0u; }\n", root->name, root->name);
                sb_printf(out, "typedef struct FlV_%s {\n", root->name);
                sb_append(out, "    uint32_t _fl_tid;\n");
                for (size_t m = 0; m < root->method_count; m++) {
                    const FuncDecl *fn = &root->methods[m];
                    char *rt = c_type_str(fn->ret_type);
                    sb_printf(out, "    %s (*%s)(FlS_%s *", rt, fn->name, root->name);
                    free(rt);
                    for (size_t p = 0; p < fn->param_count; p++) {
                        char *pt = c_type_str(fn->params[p].type);
                        sb_printf(out, ", %s", pt); free(pt);
                    }
                    sb_append(out, ");\n");
                }
                sb_printf(out, "} FlV_%s;\n", root->name);
                for (size_t m = 0; m < root->method_count; m++) {
                    const FuncDecl *fn = &root->methods[m];
                    char *rt = c_type_str(fn->ret_type);
                    bool is_void = (fn->ret_type->kind == TY_NONE);
                    sb_printf(out, "static FL_MAYBE_UNUSED %s%s_fl_vcall_%s_%s(FlS_%s *_fl_s",
                              rt, rt[strlen(rt) - 1] == '*' ? "" : " ", root->name, fn->name, root->name);
                    for (size_t p = 0; p < fn->param_count; p++) {
                        char *pt = c_type_str(fn->params[p].type);
                        sb_printf(out, ", %s%s_fl_a_%lu", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", (unsigned long)p); free(pt);
                    }
                    sb_printf(out, ") { if (!_fl_s) fl_throw(FL_STR(\"null struct dereference\")); %s((const FlV_%s *)_fl_s->_fl_vptr)->%s(_fl_s",
                              is_void ? "" : "return ", root->name, fn->name);
                    for (size_t p = 0; p < fn->param_count; p++) sb_printf(out, ", _fl_a_%lu", (unsigned long)p);
                    sb_append(out, "); }\n");
                    free(rt);
                }
            }
            /* Emit thunks & vtables for every OOP struct */
            for (size_t i = 0; i < cg->struct_count; i++) {
                if (!struct_is_oop(cg, (int)i)) continue;
                int ridx = struct_root_idx(cg, (int)i);
                const StructDecl *root = &cg->structs[ridx];
                const StructDecl *st = &cg->structs[i];
                for (size_t m = 0; m < root->method_count; m++) {
                    const FuncDecl *fn = &root->methods[m];
                    char *rt = c_type_str(fn->ret_type);
                    bool is_void = (fn->ret_type->kind == TY_NONE);
                    sb_printf(out, "static FL_MAYBE_UNUSED %s%s_fl_vth_%s_%s(FlS_%s *_fl_s",
                              rt, rt[strlen(rt) - 1] == '*' ? "" : " ", st->name, fn->name, root->name);
                    for (size_t p = 0; p < fn->param_count; p++) {
                        char *pt = c_type_str(fn->params[p].type);
                        sb_printf(out, ", %s%s_fl_a_%lu", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", (unsigned long)p); free(pt);
                    }
                    sb_printf(out, ") { %s_fl_m_%s_%s((FlS_%s *)_fl_s", is_void ? "" : "return ", st->name, fn->name, st->name);
                    for (size_t p = 0; p < fn->param_count; p++) sb_printf(out, ", _fl_a_%lu", (unsigned long)p);
                    sb_append(out, "); }\n");
                    free(rt);
                }
                sb_printf(out, "static FL_MAYBE_UNUSED const FlV_%s _fl_vtbl_%s = { %uu", root->name, st->name, (unsigned int)(i + 1));
                for (size_t m = 0; m < root->method_count; m++) {
                    sb_printf(out, ", _fl_vth_%s_%s", st->name, root->methods[m].name);
                }
                sb_append(out, " };\n");
            }
            sb_append(out, "\n");
        }
    }
    for (size_t i = 0; i < cg->struct_count; i++) {
        const StructDecl *st = &cg->structs[i];
        if (st->is_raw) continue;
        bool has_strong_managed = false, has_weak = false;
        for (size_t f = 0; f < st->field_count; f++) {
            if (st->fields[f].is_weak) has_weak = true;
            else if (type_needs_arc(cg, st->fields[f].type)) has_strong_managed = true;
        }
        if (has_strong_managed) {
            sb_printf(out, "static void fl_trace_S_%s(FlObj *o, FlVisitFn visit, void *ctx) {\n    FlS_%s *s = (FlS_%s *)o;\n", st->name, st->name, st->name);
            for (size_t f = 0; f < st->field_count; f++) {
                if (st->fields[f].is_weak || !type_needs_arc(cg, st->fields[f].type)) continue;
                char sf[192]; snprintf(sf, sizeof(sf), "s->_fl_f_%s", st->fields[f].name);
                sb_append(out, "    "); emit_slot_visit(cg, st->fields[f].type, sf, out); sb_append(out, "\n");
            }
            sb_append(out, "}\n");
        }
        if (has_weak) {
            sb_printf(out, "static void fl_drop_S_%s(FlObj *o) {\n    FlS_%s *s = (FlS_%s *)o;\n", st->name, st->name, st->name);
            for (size_t f = 0; f < st->field_count; f++) {
                if (st->fields[f].is_weak) sb_printf(out, "    fl_weak_unlink(&s->_fl_wn_%s);\n", st->fields[f].name);
            }
            sb_append(out, "}\n");
        }
        sb_printf(out, "static void fl_copy_S_%s(FlObj *do_, const FlObj *so, FlPromCtx *ctx) {\n    FlS_%s *dst = (FlS_%s *)do_; const FlS_%s *src = (const FlS_%s *)so;\n", st->name, st->name, st->name, st->name, st->name);
        sb_append(out, "    (void)dst; (void)src; (void)ctx;\n");
        if (struct_is_oop(cg, (int)i)) {
            sb_append(out, "    dst->_fl_vptr = src->_fl_vptr; dst->_fl_tid = src->_fl_tid;\n");
        }
        for (size_t f = 0; f < st->field_count; f++) {
            if (st->fields[f].is_weak) continue;
            char df[192], sf[192];
            snprintf(df, sizeof(df), "dst->_fl_f_%s", st->fields[f].name);
            snprintf(sf, sizeof(sf), "src->_fl_f_%s", st->fields[f].name);
            sb_append(out, "    "); emit_slot_prom_copy(cg, st->fields[f].type, df, sf, out); sb_append(out, "\n");
        }
        sb_append(out, "}\n");
        if (has_weak) {
            sb_printf(out, "static void fl_fixw_S_%s(FlObj *do_, const FlObj *so, FlPromCtx *ctx) {\n    FlS_%s *dst = (FlS_%s *)do_; const FlS_%s *src = (const FlS_%s *)so;\n", st->name, st->name, st->name, st->name, st->name);
            for (size_t f = 0; f < st->field_count; f++) {
                if (!st->fields[f].is_weak) continue;
                sb_printf(out, "    fl_weak_set((FlObj *)dst, &dst->_fl_wn_%s, (void **)&dst->_fl_f_%s, fl_prom_fix_weak(ctx, (FlObj *)src->_fl_f_%s));\n",
                          st->fields[f].name, st->fields[f].name, st->fields[f].name);
            }
            sb_append(out, "}\n");
        }
        sb_printf(out, "static FL_MAYBE_UNUSED const FlTypeDesc fl_td_S_%s = { \"%s\", true, %s%s, %s%s, fl_copy_S_%s, %s%s };\n\n",
                  st->name, st->name,
                  has_strong_managed ? "fl_trace_S_" : "NULL", has_strong_managed ? st->name : "",
                  has_weak ? "fl_drop_S_" : "NULL", has_weak ? st->name : "",
                  st->name,
                  has_weak ? "fl_fixw_S_" : "NULL", has_weak ? st->name : "");

        if (cg->struct_need_new[i]) {
            int visiting[1] = { (int)i };
            sb_printf(out, "static FlS_%s *fl_snew_%s(void) {\n    FlS_%s *s = (FlS_%s *)fl_obj_alloc(&fl_td_S_%s, sizeof(FlS_%s));\n    size_t _tm = _fl_tmp_len;\n",
                      st->name, st->name, st->name, st->name, st->name, st->name);
            if (struct_is_oop(cg, (int)i)) {
                sb_printf(out, "    s->_fl_vptr = &_fl_vtbl_%s; s->_fl_tid = %uu;\n", st->name, (unsigned int)(i + 1));
            }
            for (size_t f = 0; f < st->field_count; f++) {
                if (st->fields[f].is_weak) {
                    sb_printf(out, "    s->_fl_f_%s = NULL;\n", st->fields[f].name);
                } else if (type_needs_arc(cg, st->fields[f].type)) {
                    StrBuf def_b = {0}, zero_b = {0};
                    emit_default_value(cg, st->fields[f].type, &def_b, visiting, 1);
                    emit_arc_zero_val(cg, st->fields[f].type, &zero_b);
                    sb_printf(out, "    s->_fl_f_%s = ", st->fields[f].name);
                    emit_arc_assign_expr(cg, st->fields[f].type, zero_b.data, def_b.data, "s->hdr.zone", out);
                    sb_append(out, ";\n");
                    sb_free(&def_b); sb_free(&zero_b);
                } else {
                    sb_printf(out, "    s->_fl_f_%s = ", st->fields[f].name);
                    emit_default_value(cg, st->fields[f].type, out, visiting, 1); sb_append(out, ";\n");
                }
            }
            sb_append(out, "    fl_tmp_drain(_tm);\n    fl_tmp_push_new((FlObj *)s);\n    return s;\n}\n\n");
        }
        if (cg->struct_need_cons[i]) {
            sb_printf(out, "static FlS_%s *fl_scons_%s(", st->name, st->name);
            if (st->field_count == 0) sb_append(out, "void");
            else for (size_t f = 0; f < st->field_count; f++) {
                if (f > 0) sb_append(out, ", ");
                char *ct = c_type_str(st->fields[f].type);
                sb_printf(out, "%s%s_fl_a_%lu", ct, ct[strlen(ct) - 1] == '*' ? "" : " ", (unsigned long)f); free(ct);
            }
            sb_printf(out, ") {\n    FlS_%s *s = (FlS_%s *)fl_obj_alloc(&fl_td_S_%s, sizeof(FlS_%s));\n",
                      st->name, st->name, st->name, st->name);
            if (struct_is_oop(cg, (int)i)) {
                sb_printf(out, "    s->_fl_vptr = &_fl_vtbl_%s; s->_fl_tid = %uu;\n", st->name, (unsigned int)(i + 1));
            }
            for (size_t f = 0; f < st->field_count; f++) {
                char aname[32]; snprintf(aname, sizeof(aname), "_fl_a_%lu", (unsigned long)f);
                if (st->fields[f].is_weak) {
                    sb_printf(out, "    fl_weak_set((FlObj *)s, &s->_fl_wn_%s, (void **)&s->_fl_f_%s, (FlObj *)%s);\n",
                              st->fields[f].name, st->fields[f].name, aname);
                } else if (type_needs_arc(cg, st->fields[f].type)) {
                    StrBuf zero_b = {0}; emit_arc_zero_val(cg, st->fields[f].type, &zero_b);
                    sb_printf(out, "    s->_fl_f_%s = ", st->fields[f].name);
                    emit_arc_assign_expr(cg, st->fields[f].type, zero_b.data, aname, "s->hdr.zone", out);
                    sb_append(out, ";\n");
                    sb_free(&zero_b);
                } else {
                    sb_printf(out, "    s->_fl_f_%s = %s;\n", st->fields[f].name, aname);
                }
            }
            sb_append(out, "    fl_tmp_push_new((FlObj *)s);\n    return s;\n}\n\n");
        }
    }

    if (cg->need_mem_alloc) sb_append(out, "static void *fl_mem_alloc(int64_t size) { if (size <= 0) fl_throw(FL_STR(\"mem_alloc size must be positive\")); void *p = calloc(1, (size_t)size); if (!p) fl_throw(FL_STR(\"out of memory\")); return p; }\n\n");
    if (cg->need_mem_free)  sb_append(out, "static void fl_mem_free(void *p) { if (p) free(p); }\n\n");
    if (cg->need_mem_copy)  sb_append(out, "static void fl_mem_copy(void *dst, void *src, int64_t n) { if (n < 0) fl_throw(FL_STR(\"mem_copy size must be non-negative\")); if (n == 0) return; if (!dst || !src) fl_throw(FL_STR(\"null pointer in mem_copy\")); memmove(dst, src, (size_t)n); }\n\n");
    if (cg->need_mem_set)   sb_append(out, "static void fl_mem_set(void *dst, uint8_t val, int64_t n) { if (n < 0) fl_throw(FL_STR(\"mem_set size must be non-negative\")); if (n == 0) return; if (!dst) fl_throw(FL_STR(\"null pointer in mem_set\")); memset(dst, (int)val, (size_t)n); }\n\n");
    if (cg->need_mem_write_file) sb_append(out, "static bool fl_mem_write_file(FlStr path, void *data, int64_t n) { if (!data || n < 0) return false; FILE *f = fopen(path.data, \"wb\"); if (!f) return false; size_t w = fwrite(data, 1, (size_t)n, f); fclose(f); return w == (size_t)n; }\n\n");
    if (cg->need_mem_read_file)  sb_append(out, "static bool fl_mem_read_file(FlStr path, void *data, int64_t n) { if (!data || n < 0) return false; FILE *f = fopen(path.data, \"rb\"); if (!f) return false; size_t r = fread(data, 1, (size_t)n, f); fclose(f); return r == (size_t)n; }\n\n");
    if (cg->need_ptr_add)   sb_append(out, "static void *fl_ptr_add(void *p, int64_t off) { return (void *)((uint8_t *)p + off); }\n\n");
    if (cg->need_peek8)  sb_append(out, "static uint8_t fl_peek8(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek8\")); uint8_t v; memcpy(&v, p, 1); return v; }\n\n");
    if (cg->need_poke8)  sb_append(out, "static void fl_poke8(void *p, uint8_t v) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke8\")); memcpy(p, &v, 1); }\n\n");
    if (cg->need_peek16) sb_append(out, "static uint16_t fl_peek16(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek16\")); uint16_t v; memcpy(&v, p, 2); return v; }\n\n");
    if (cg->need_poke16) sb_append(out, "static void fl_poke16(void *p, uint16_t v) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke16\")); memcpy(p, &v, 2); }\n\n");
    if (cg->need_peek32) sb_append(out, "static uint32_t fl_peek32(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek32\")); uint32_t v; memcpy(&v, p, 4); return v; }\n\n");
    if (cg->need_poke32) sb_append(out, "static void fl_poke32(void *p, uint32_t v) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke32\")); memcpy(p, &v, 4); }\n\n");
    if (cg->need_peek64) sb_append(out, "static uint64_t fl_peek64(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek64\")); uint64_t v; memcpy(&v, p, 8); return v; }\n\n");
    if (cg->need_poke64) sb_append(out, "static void fl_poke64(void *p, uint64_t v) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke64\")); memcpy(p, &v, 8); }\n\n");
    if (cg->need_peek_f32) sb_append(out, "static double fl_peek_f32(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek_f32\")); float v; memcpy(&v, p, 4); return (double)v; }\n\n");
    if (cg->need_poke_f32) sb_append(out, "static void fl_poke_f32(void *p, double d) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke_f32\")); float v = (float)d; memcpy(p, &v, 4); }\n\n");
    if (cg->need_peek_f64) sb_append(out, "static double fl_peek_f64(void *p) { if (!p) fl_throw(FL_STR(\"null pointer dereference in peek_f64\")); double v; memcpy(&v, p, 8); return v; }\n\n");
    if (cg->need_poke_f64) sb_append(out, "static void fl_poke_f64(void *p, double v) { if (!p) fl_throw(FL_STR(\"null pointer dereference in poke_f64\")); memcpy(p, &v, 8); }\n\n");
    if (cg->need_rotl64) sb_append(out, "static uint64_t fl_rotl64(uint64_t x, uint32_t n) { n &= 63u; return n ? ((x << n) | (x >> (64u - n))) : x; }\n\n");
    if (cg->need_rotr64) sb_append(out, "static uint64_t fl_rotr64(uint64_t x, uint32_t n) { n &= 63u; return n ? ((x >> n) | (x << (64u - n))) : x; }\n\n");
    if (cg->need_char_at) sb_append(out, "static uint8_t fl_char_at(FlStr s, int64_t i) { size_t sl = strlen(s.data); if (i < 0 || (uint64_t)i >= (uint64_t)sl) fl_throw(FL_STR(\"char_at index out of bounds\")); return (uint8_t)s.data[(size_t)i]; }\n\n");
    if (cg->need_str_hash) sb_append(out, "static uint64_t fl_str_hash(FlStr s) { uint64_t h = UINT64_C(14695981039346656037); for (const unsigned char *p = (const unsigned char *)s.data; *p; p++) { h ^= (uint64_t)*p; h *= UINT64_C(1099511628211); } return h; }\n\n");
    if (cg->need_utf16_len || cg->need_utf16_at) sb_append(out,
        "static uint32_t fl_utf8_next_cp(const unsigned char **pp) {\n"
        "    const unsigned char *p = *pp; uint32_t c = p[0];\n"
        "    if (c < 0x80u) { *pp = p + 1; return c; }\n"
        "    if ((c & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) { *pp = p + 2; return ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu); }\n"
        "    if ((c & 0xF0u) == 0xE0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) { *pp = p + 3; return ((c & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); }\n"
        "    if ((c & 0xF8u) == 0xF0u && (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) { *pp = p + 4; return ((c & 0x07u) << 18) | ((uint32_t)(p[1] & 0x3Fu) << 12) | ((uint32_t)(p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu); }\n"
        "    *pp = p + 1; return 0xFFFDu;\n}\n");
    if (cg->need_utf16_len) sb_append(out,
        "static int64_t fl_utf16_len(FlStr s) {\n"
        "    const unsigned char *p = (const unsigned char *)s.data; int64_t n = 0;\n"
        "    while (*p) { uint32_t cp = fl_utf8_next_cp(&p); n += (cp > 0xFFFFu) ? 2 : 1; }\n"
        "    return n;\n}\n\n");
    if (cg->need_utf16_at) sb_append(out,
        "static uint16_t fl_utf16_at(FlStr s, int64_t idx) {\n"
        "    if (idx < 0) fl_throw(FL_STR(\"utf16_at index out of bounds\"));\n"
        "    const unsigned char *p = (const unsigned char *)s.data; int64_t n = 0;\n"
        "    while (*p) {\n"
        "        uint32_t cp = fl_utf8_next_cp(&p);\n"
        "        if (cp > 0xFFFFu) {\n"
        "            uint32_t u = cp - 0x10000u;\n"
        "            if (n == idx) return (uint16_t)(0xD800u + (u >> 10));\n"
        "            if (n + 1 == idx) return (uint16_t)(0xDC00u + (u & 0x3FFu));\n"
        "            n += 2;\n"
        "        } else { if (n == idx) return (uint16_t)cp; n += 1; }\n"
        "    }\n"
        "    fl_throw(FL_STR(\"utf16_at index out of bounds\"));\n    return 0;\n}\n\n");
    if (cg->need_from_utf8_bytes) sb_append(out,
        "static FlStr fl_from_utf8_bytes(void *p, int64_t n) {\n"
        "    if (!p && n != 0) fl_throw(FL_STR(\"from_utf8_bytes null pointer\"));\n"
        "    if (n < 0) fl_throw(FL_STR(\"from_utf8_bytes negative length\"));\n"
        "    return fl_str_new_copy(n > 0 ? (const char *)p : \"\", (size_t)n);\n}\n\n");

    if (cg->need_idiv)    sb_append(out, "static int64_t fl_idiv(int64_t a, int64_t b) { if (b == 0) fl_throw(FL_STR(\"division by zero\")); if (a == INT64_MIN && b == -1) fl_throw(FL_STR(\"integer division overflow\")); return a / b; }\n\n");
    if (cg->need_imod)    sb_append(out, "static int64_t fl_imod(int64_t a, int64_t b) { if (b == 0) fl_throw(FL_STR(\"modulo by zero\")); if (a == INT64_MIN && b == -1) return 0; return a % b; }\n\n");
    if (cg->need_abs_int) sb_append(out, "static int64_t fl_abs_int(int64_t x) { if (x == INT64_MIN) fl_throw(FL_STR(\"integer abs overflow\")); return x < 0 ? -x : x; }\n\n");
    if (cg->need_min_int)   sb_append(out, "static int64_t fl_min_int(int64_t a, int64_t b) { return a < b ? a : b; }\n\n");
    if (cg->need_max_int)   sb_append(out, "static int64_t fl_max_int(int64_t a, int64_t b) { return a > b ? a : b; }\n\n");
    if (cg->need_min_float) sb_append(out, "static double fl_min_float(double a, double b) { return a < b ? a : b; }\n\n");
    if (cg->need_max_float) sb_append(out, "static double fl_max_float(double a, double b) { return a > b ? a : b; }\n\n");
    emit_bit_intrinsics(cg, out);
    if (cg->static_assert_buf.len > 0) {
        sb_append_n(out, cg->static_assert_buf.data, cg->static_assert_buf.len);
        sb_append(out, "\n");
    }

    if (cg->need_str_concat) sb_append(out, "static FlStr fl_str_concat(FlStr a, FlStr b) { size_t la = strlen(a.data), lb = strlen(b.data); FlStrBuf *r = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + la + lb); r->len = la + lb; if (la > 0) memcpy(r->data, a.data, la); memcpy(r->data + la, b.data, lb + 1); fl_tmp_push_new((FlObj *)r); return (FlStr){ r->data, r }; }\n\n");
    if (cg->need_fmt) sb_append(out, "static FlStr fl_fmt(const char *fmt, ...) { va_list ap, ap2; va_start(ap, fmt); va_copy(ap2, ap); int n = vsnprintf(NULL, 0, fmt, ap); va_end(ap); if (n < 0) { va_end(ap2); exit(1); } FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + (size_t)n); b->len = (size_t)n; vsnprintf(b->data, (size_t)n + 1, fmt, ap2); va_end(ap2); fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b }; }\n\n");
    if (cg->need_to_hex) sb_append(out, "static FlStr fl_to_hex(uint64_t v) { return fl_fmt(\"0x%\" PRIX64, v); }\n\n");
    if (cg->need_to_bin) {
        sb_append(out,
            "static FlStr fl_to_bin(uint64_t v) {\n"
            "    char tmp[68]; size_t pos = 0; tmp[pos++] = '0'; tmp[pos++] = 'b';\n"
            "    if (v == 0) { tmp[pos++] = '0'; } else {\n"
            "        int top = 63; while (top > 0 && ((v >> top) & 1u) == 0) top--;\n"
            "        for (int b = top; b >= 0; b--) tmp[pos++] = ((v >> b) & 1u) ? '1' : '0';\n"
            "    }\n    return fl_str_new_copy(tmp, pos);\n}\n\n");
    }
    if (cg->need_parse_int) sb_append(out, "static bool fl_parse_int(const char *s, int64_t *out) { const char *p = s; while (*p && isspace((unsigned char)*p)) p++; char *end = NULL; errno = 0; long long v = strtoll(p, &end, 10); if (end == p) return false; while (*end && isspace((unsigned char)*end)) end++; if (*end != '\\0' || errno == ERANGE || v < INT64_MIN || v > INT64_MAX) return false; *out = (int64_t)v; return true; }\n\n");
    if (cg->need_parse_float) sb_append(out, "static bool fl_parse_float(const char *s, double *out) { const char *p = s; while (*p && isspace((unsigned char)*p)) p++; char *end = NULL; errno = 0; double v = strtod(p, &end); if (end == p) return false; while (*end && isspace((unsigned char)*end)) end++; if (*end != '\\0' || errno == ERANGE) return false; *out = v; return true; }\n\n");
    if (cg->need_to_int)   sb_append(out, "static int64_t fl_to_int(FlStr s) { int64_t v = 0; if (!fl_parse_int(s.data, &v)) fl_throw_fmt(\"cannot convert '%s' to int\", s.data); return v; }\n\n");
    if (cg->need_to_float) sb_append(out, "static double fl_to_float(FlStr s) { double v = 0.0; if (!fl_parse_float(s.data, &v)) fl_throw_fmt(\"cannot convert '%s' to float\", s.data); return v; }\n\n");

    if (need_read_line) {
        sb_append(out,
            "static char *fl_read_line(bool *eof_out) { size_t cap = 128, len = 0; char *buf = (char *)malloc(cap); if (!buf) exit(1); buf[0] = '\\0';\n"
            "    for (;;) { if (len + 1 >= cap) { cap *= 2; char *t = (char *)realloc(buf, cap); if (!t) exit(1); buf = t; }\n"
            "        if (!fgets(buf + len, (int)(cap - len), stdin)) { if (len == 0) { free(buf); if (eof_out) *eof_out = true; return NULL; } break; }\n"
            "        size_t c = strlen(buf + len); len += c;\n"
            "        if (c == 0 || (len > 0 && buf[len - 1] == '\\n')) { if (len > 0 && buf[len - 1] == '\\n') buf[--len] = '\\0'; break; }\n"
            "        if (feof(stdin)) break; }\n"
            "    while (len > 0 && buf[len - 1] == '\\r') buf[--len] = '\\0'; if (eof_out) *eof_out = false; return buf; }\n\n");
    }
    if (cg->need_ask_int)   sb_append(out, "static int64_t fl_ask_int(void) { for (;;) { fflush(stdout); bool e = false; char *l = fl_read_line(&e); if (e) { fprintf(stderr, \"Input error: unexpected end of input\\n\"); exit(1); } int64_t v = 0; if (fl_parse_int(l, &v)) { free(l); return v; } free(l); fprintf(stderr, \"Invalid int input, try again: \"); fflush(stderr); } }\n\n");
    if (cg->need_ask_float) sb_append(out, "static double fl_ask_float(void) { for (;;) { fflush(stdout); bool e = false; char *l = fl_read_line(&e); if (e) { fprintf(stderr, \"Input error: unexpected end of input\\n\"); exit(1); } double v = 0.0; if (fl_parse_float(l, &v)) { free(l); return v; } free(l); fprintf(stderr, \"Invalid float input, try again: \"); fflush(stderr); } }\n\n");
    if (cg->need_ask_bool)  sb_append(out, "static bool fl_ask_bool(void) { for (;;) { fflush(stdout); bool e = false; char *l = fl_read_line(&e); if (e) { fprintf(stderr, \"Input error: unexpected end of input\\n\"); exit(1); } char *p = l; while (*p && isspace((unsigned char)*p)) p++; size_t n = strlen(p); while (n > 0 && isspace((unsigned char)p[n - 1])) n--; for (size_t i = 0; i < n; i++) p[i] = (char)tolower((unsigned char)p[i]); if ((n == 4 && memcmp(p, \"true\", 4) == 0) || (n == 1 && p[0] == '1')) { free(l); return true; } if ((n == 5 && memcmp(p, \"false\", 5) == 0) || (n == 1 && p[0] == '0')) { free(l); return false; } free(l); fprintf(stderr, \"Invalid bool input (expected true/false/1/0), try again: \"); fflush(stderr); } }\n\n");
    if (cg->need_ask_str)   sb_append(out, "static FlStr fl_ask_str(void) { fflush(stdout); bool e = false; char *l = fl_read_line(&e); if (e) { fprintf(stderr, \"Input error: unexpected end of input\\n\"); exit(1); } FlStr s = fl_str_new_copy(l, strlen(l)); free(l); return s; }\n\n");

    if (cg->need_read_file)   sb_append(out, "static FlStr fl_read_file(FlStr path) { FILE *fp = fopen(path.data, \"rb\"); if (!fp) fl_throw_fmt(\"cannot open file '%s' for reading\", path.data); size_t cap = 4096, len = 0; char *buf = (char *)malloc(cap); if (!buf) exit(1); for (;;) { if (len + 4097 > cap) { cap *= 2; buf = (char *)realloc(buf, cap); if (!buf) exit(1); } size_t n = fread(buf + len, 1, 4096, fp); len += n; if (n < 4096) { if (ferror(fp)) { free(buf); fclose(fp); fl_throw_fmt(\"failed reading file '%s'\", path.data); } break; } } fclose(fp); FlStr r = fl_str_new_copy(buf, len); free(buf); return r; }\n\n");
    if (cg->need_write_file)  sb_append(out, "static bool fl_write_file(FlStr path, FlStr c) { FILE *fp = fopen(path.data, \"wb\"); if (!fp) return false; size_t l = strlen(c.data); bool ok = (l == 0) || (fwrite(c.data, 1, l, fp) == l); if (fclose(fp) != 0) ok = false; return ok; }\n\n");
    if (cg->need_append_file) sb_append(out, "static bool fl_append_file(FlStr path, FlStr c) { FILE *fp = fopen(path.data, \"ab\"); if (!fp) return false; size_t l = strlen(c.data); bool ok = (l == 0) || (fwrite(c.data, 1, l, fp) == l); if (fclose(fp) != 0) ok = false; return ok; }\n\n");
    if (cg->need_file_exists) sb_append(out, "static bool fl_file_exists(FlStr path) { FILE *fp = fopen(path.data, \"rb\"); if (fp) { fclose(fp); return true; } return false; }\n\n");
    if (cg->need_read_bytes)  sb_append(out, "static FlL_u8 *fl_read_bytes(FlStr path) { FILE *fp = fopen(path.data, \"rb\"); if (!fp) fl_throw_fmt(\"cannot open file '%s' for reading\", path.data); FlL_u8 *r = fl_lnew_u8(); uint8_t ch[4096]; for (;;) { size_t n = fread(ch, 1, sizeof(ch), fp); for (size_t i = 0; i < n; i++) fl_lpush_u8(r, ch[i]); if (n < sizeof(ch)) { if (ferror(fp)) { fclose(fp); fl_throw_fmt(\"failed reading file '%s'\", path.data); } break; } } fclose(fp); return r; }\n\n");
    if (cg->need_write_bytes) sb_append(out, "static bool fl_write_bytes(FlStr path, FlL_u8 *d) { d = (FlL_u8 *)fl_chk_ptr((void *)d, \"null list in write_bytes\"); FILE *fp = fopen(path.data, \"wb\"); if (!fp) return false; bool ok = (d->len == 0) || (fwrite(d->data, 1, d->len, fp) == d->len); if (fclose(fp) != 0) ok = false; return ok; }\n\n");
    if (cg->need_list_dir) {
        sb_append(out,
            "static FlL_str *fl_list_dir(FlStr path) { FlL_str *res = fl_lnew_str();\n"
            "#if defined(_WIN32)\n"
            "    size_t pl = strlen(path.data); char *pat = (char *)malloc(pl + 3); memcpy(pat, path.data, pl); if (pl > 0 && path.data[pl-1] != '\\\\' && path.data[pl-1] != '/') pat[pl++] = '\\\\'; pat[pl++] = '*'; pat[pl] = '\\0';\n"
            "    WIN32_FIND_DATAA fd; HANDLE h = FindFirstFileA(pat, &fd); free(pat); if (h == INVALID_HANDLE_VALUE) fl_throw_fmt(\"cannot open directory '%s'\", path.data);\n"
            "    do { if (strcmp(fd.cFileName, \".\") == 0 || strcmp(fd.cFileName, \"..\") == 0) continue; size_t tm = _fl_tmp_len; fl_lpush_str(res, fl_str_new_copy(fd.cFileName, strlen(fd.cFileName))); fl_tmp_drain(tm); } while (FindNextFileA(h, &fd)); FindClose(h);\n"
            "#else\n"
            "    DIR *d = opendir(path.data); if (!d) fl_throw_fmt(\"cannot open directory '%s'\", path.data); struct dirent *e;\n"
            "    while ((e = readdir(d)) != NULL) { if (strcmp(e->d_name, \".\") == 0 || strcmp(e->d_name, \"..\") == 0) continue; size_t tm = _fl_tmp_len; fl_lpush_str(res, fl_str_new_copy(e->d_name, strlen(e->d_name))); fl_tmp_drain(tm); } closedir(d);\n"
            "#endif\n    return res; }\n\n");
    }
    if (cg->need_mkdir)       sb_append(out, "static bool fl_mkdir(FlStr p) {\n#if defined(_WIN32)\n    return _mkdir(p.data) == 0;\n#else\n    return mkdir(p.data, 0755) == 0;\n#endif\n}\n\n");
    if (cg->need_remove_file) sb_append(out, "static bool fl_remove_file(FlStr p) { return remove(p.data) == 0; }\n\n");
    if (cg->need_cwd)         sb_append(out, "static FlStr fl_cwd(void) { size_t cap = 256; for (;;) { char *b = (char *)malloc(cap); if (!b) fl_throw(FL_STR(\"out of memory\"));\n#if defined(_WIN32)\n    if (_getcwd(b, (int)cap)) { FlStr r = fl_str_new_copy(b, strlen(b)); free(b); return r; }\n#else\n    if (getcwd(b, cap)) { FlStr r = fl_str_new_copy(b, strlen(b)); free(b); return r; }\n#endif\n    free(b); if (cap >= 65536) fl_throw(FL_STR(\"cannot determine cwd\")); cap *= 2; } }\n\n");
    if (cg->need_ord)         sb_append(out, "static int64_t fl_ord(FlStr s) { if (s.data[0] == '\\0') fl_throw(FL_STR(\"ord() called on empty string\")); return (int64_t)(unsigned char)s.data[0]; }\n\n");
    if (cg->need_chr)         sb_append(out, "static FlStr fl_chr(int64_t c) { if (c < 0 || c > 255) fl_throw_fmt(\"chr() code out of range (0..255): %\" PRId64, c); char ch[1] = { (char)(unsigned char)c }; return fl_str_new_copy(ch, 1); }\n\n");
    if (cg->need_rand)        sb_append(out, "static uint64_t fl_rng_next(void) { FL_TLS_STATIC bool s = false; FL_TLS_STATIC uint64_t st = 0; if (!s) { s = true; st = ((uint64_t)time(NULL) * UINT64_C(0x9E3779B97F4A7C15)) ^ ((uint64_t)clock() << 17) ^ ((uint64_t)(uintptr_t)&s); if (!st) st = UINT64_C(0x9E3779B97F4A7C15); st ^= st >> 12; st ^= st << 25; st ^= st >> 27; } st ^= st >> 12; st ^= st << 25; st ^= st >> 27; return st * UINT64_C(0x2545F4914F6CDD1D); }\nstatic int64_t fl_rand(int64_t lo, int64_t hi) { if (lo > hi) fl_throw_fmt(\"rand() requires min <= max (got %\" PRId64 \", %\" PRId64 \")\", lo, hi); uint64_t sp = (uint64_t)hi - (uint64_t)lo; if (sp == UINT64_MAX) return (int64_t)fl_rng_next(); uint64_t rg = sp + 1, lm = UINT64_MAX - (UINT64_MAX % rg), r; do { r = fl_rng_next(); } while (r > lm); return (int64_t)((uint64_t)lo + (r % rg)); }\n\n");
    if (cg->need_sleep)       sb_append(out, "static void fl_sleep(int64_t ms) { if (ms <= 0) return;\n#ifdef _WIN32\n    if (ms > (int64_t)UINT32_MAX) { ms = (int64_t)UINT32_MAX; }\n    Sleep((DWORD)ms);\n#else\n    struct timespec q, r; q.tv_sec = (time_t)(ms / 1000); q.tv_nsec = (long)((ms % 1000) * 1000000L); while (nanosleep(&q, &r) == -1 && errno == EINTR) q = r;\n#endif\n}\n\n");
    if (cg->need_time_ms)     sb_append(out, "static int64_t fl_time_ms(void) {\n#ifdef _WIN32\n    return (int64_t)GetTickCount64();\n#else\n    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * INT64_C(1000) + (int64_t)(t.tv_nsec / 1000000L);\n#endif\n}\n\n");
    if (cg->need_time_us)     sb_append(out, "static int64_t fl_time_us(void) {\n#ifdef _WIN32\n    static LARGE_INTEGER freq; LARGE_INTEGER now; if (!freq.QuadPart) QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&now); return (int64_t)((now.QuadPart * INT64_C(1000000)) / freq.QuadPart);\n#else\n    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * INT64_C(1000000) + (int64_t)(t.tv_nsec / 1000L);\n#endif\n}\n\n");
    if (cg->need_time_ns)     sb_append(out, "static int64_t fl_time_ns(void) {\n#ifdef _WIN32\n    static LARGE_INTEGER freq; LARGE_INTEGER now; if (!freq.QuadPart) QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&now); return (int64_t)((double)now.QuadPart * (1000000000.0 / (double)freq.QuadPart));\n#else\n    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (int64_t)t.tv_sec * INT64_C(1000000000) + (int64_t)t.tv_nsec;\n#endif\n}\n\n");
    if (cg->need_exec)        sb_append(out, "static int64_t fl_exec(FlStr c) { fflush(stdout); fflush(stderr); int rc = system(c.data);\n#ifdef _WIN32\n    return (int64_t)rc;\n#else\n    if (rc < 0) return INT64_C(-1); if ((rc & 0x7f) == 0) return (int64_t)((rc >> 8) & 0xff); return (int64_t)(128 + (rc & 0x7f));\n#endif\n}\n\n");
    if (cg->need_args)        sb_append(out, "static FlL_str *fl_args(void) { FlL_str *r = fl_lnew_str(); for (int i = 1; i < _fl_argc; i++) fl_lpush_str(r, fl_str_wrap(_fl_argv[i])); return r; }\n\n");
    if (cg->need_env)         sb_append(out, "static FlStr fl_env(FlStr n) { return fl_str_wrap(getenv(n.data)); }\n\n");

    if (cg->need_split)       sb_append(out, "static FlL_str *fl_split(FlStr s, FlStr sep) { FlL_str *res = fl_lnew_str(); size_t ls = strlen(sep.data); if (ls == 0) { size_t n = strlen(s.data); for (size_t i = 0; i < n; i++) { size_t tm = _fl_tmp_len; fl_lpush_str(res, fl_str_new_copy(s.data + i, 1)); fl_tmp_drain(tm); } return res; } const char *p = s.data; for (;;) { const char *h = strstr(p, sep.data); size_t pl = h ? (size_t)(h - p) : strlen(p); size_t tm = _fl_tmp_len; fl_lpush_str(res, fl_str_new_copy(p, pl)); fl_tmp_drain(tm); if (!h) break; p = h + ls; } return res; }\n\n");
    if (cg->need_join)        sb_append(out, "static FlStr fl_join(FlL_str *a, FlStr sep) { a = (FlL_str *)fl_chk_ptr((void *)a, \"null list in join\"); if (a->len == 0) return FL_STR(\"\"); size_t ls = strlen(sep.data), tot = 0; for (size_t i = 0; i < a->len; i++) { tot += strlen(a->data[i].data); if (i + 1 < a->len) tot += ls; } FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + tot); b->len = tot; size_t pos = 0; for (size_t i = 0; i < a->len; i++) { size_t l = strlen(a->data[i].data); memcpy(b->data + pos, a->data[i].data, l); pos += l; if (i + 1 < a->len && ls > 0) { memcpy(b->data + pos, sep.data, ls); pos += ls; } } b->data[pos] = '\\0'; fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b }; }\n\n");
    if (cg->need_trim)        sb_append(out, "static FlStr fl_trim(FlStr s) { const char *p = s.data; while (*p && isspace((unsigned char)*p)) p++; size_t l = strlen(p); while (l > 0 && isspace((unsigned char)p[l - 1])) l--; return fl_str_new_copy(p, l); }\n\n");
    if (cg->need_upper)       sb_append(out, "static FlStr fl_upper(FlStr s) { size_t l = strlen(s.data); FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + l); b->len = l; for (size_t i = 0; i < l; i++) b->data[i] = (char)toupper((unsigned char)s.data[i]); b->data[l] = '\\0'; fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b }; }\n\n");
    if (cg->need_lower)       sb_append(out, "static FlStr fl_lower(FlStr s) { size_t l = strlen(s.data); FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + l); b->len = l; for (size_t i = 0; i < l; i++) b->data[i] = (char)tolower((unsigned char)s.data[i]); b->data[l] = '\\0'; fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b }; }\n\n");
    if (cg->need_contains)    sb_append(out, "static bool fl_contains(FlStr s, FlStr sub) { return strstr(s.data, sub.data) != NULL; }\n\n");
    if (cg->need_starts_with) sb_append(out, "static bool fl_starts_with(FlStr s, FlStr pf) { size_t l = strlen(pf.data); return strlen(s.data) >= l && memcmp(s.data, pf.data, l) == 0; }\n\n");
    if (cg->need_ends_with)   sb_append(out, "static bool fl_ends_with(FlStr s, FlStr sf) { size_t ls = strlen(s.data), l = strlen(sf.data); return ls >= l && memcmp(s.data + ls - l, sf.data, l) == 0; }\n\n");
    if (cg->need_replace)     sb_append(out, "static FlStr fl_replace(FlStr s, FlStr o, FlStr n) { size_t lo = strlen(o.data); if (lo == 0) return s; size_t ln = strlen(n.data), c = 0; const char *p = s.data; while ((p = strstr(p, o.data)) != NULL) { c++; p += lo; } if (c == 0) return s; size_t tot = strlen(s.data) - c * lo + c * ln; FlStrBuf *b = (FlStrBuf *)fl_obj_alloc(&fl_td_strbuf, sizeof(FlStrBuf) + tot); b->len = tot; char *d = b->data; p = s.data; const char *h; while ((h = strstr(p, o.data)) != NULL) { size_t k = (size_t)(h - p); if (k > 0) { memcpy(d, p, k); d += k; } if (ln > 0) { memcpy(d, n.data, ln); d += ln; } p = h + lo; } strcpy(d, p); fl_tmp_push_new((FlObj *)b); return (FlStr){ b->data, b }; }\n\n");
    if (cg->need_index_of)    sb_append(out, "static int64_t fl_index_of(FlStr s, FlStr sub) { const char *h = strstr(s.data, sub.data); return h ? (int64_t)(h - s.data) : INT64_C(-1); }\n\n");
    if (cg->need_substr)      sb_append(out, "static FlStr fl_substr(FlStr s, int64_t st, int64_t len) { size_t sl = strlen(s.data); if (st < 0) st = 0; if (len <= 0 || (uint64_t)st >= (uint64_t)sl) return FL_STR(\"\"); size_t av = sl - (size_t)st, tk = (uint64_t)len > (uint64_t)av ? av : (size_t)len; return fl_str_new_copy(s.data + (size_t)st, tk); }\n\n");
}

static void emit_fn_sig(const CodeGen *cg, const FuncDecl *fn, const StructDecl *owner, StrBuf *out) {
    char *rt = c_type_str(fn->ret_type);
    if (owner) {
        sb_append(out, "static FL_MAYBE_UNUSED ");
        emit_decl_attrs(&fn->attrs, out);
        sb_printf(out, "%s%s_fl_m_%s_%s(%s_%s *_fl_v_self",
                  rt, rt[strlen(rt) - 1] == '*' ? "" : " ", owner->name, fn->name,
                  owner->is_raw ? "FlR" : "FlS", owner->name);
        for (size_t i = 0; i < fn->param_count; i++) {
            char *pt = c_type_str(fn->params[i].type);
            sb_printf(out, ", %s%s_fl_v_%s", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", fn->params[i].name); free(pt);
        }
        sb_append(out, ")");
    } else {
        if (!fn->attrs.export_name && (fn->is_internal || !cg->freestanding)) sb_append(out, "static FL_MAYBE_UNUSED ");
        emit_decl_attrs(&fn->attrs, out);
        sb_printf(out, "%s%s", rt, rt[strlen(rt) - 1] == '*' ? "" : " ");
        emit_func_cname(cg, fn, out);
        sb_append_char(out, '(');
        if (fn->param_count == 0) sb_append(out, "void");
        else for (size_t i = 0; i < fn->param_count; i++) {
            if (i > 0) sb_append(out, ", ");
            char *pt = c_type_str(fn->params[i].type);
            sb_printf(out, "%s%s_fl_v_%s", pt, pt[strlen(pt) - 1] == '*' ? "" : " ", fn->params[i].name); free(pt);
        }
        sb_append(out, ")");
    }
    free(rt);
}

static bool gen_func_body(CodeGen *cg, const FuncDecl *fn, const StructDecl *owner, StrBuf *body) {
    emit_fn_sig(cg, fn, owner, body);
    sb_append(body, " {\n");
    if (!cg->freestanding) sb_append(body, "    FlZone *_fl_fz = _fl_cur_zone;\n    (void)_fl_fz;\n");

    cg->current_ret = fn->ret_type;
    cg->current_struct = owner;
    cg->in_func = true;
    bool fn_has_def = stmt_list_has_defer(&fn->body);
    bool wrap_def_try = fn_has_def && cg->prog_has_try && !cg->freestanding;
    cg->func_has_try = stmt_list_has_try(&fn->body) || wrap_def_try;
    if (wrap_def_try) { cg->has_any_try = true; cg->need_throw = true; }
    cg->try_depth = 0;
    cg->loop_depth = 0;
    cg->zone_depth = 0;
    cg->active_defer_count = 0;
    cg->indent = wrap_def_try ? 2 : 1;
    clear_labels(cg);
    if (!collect_labels_list(cg, &fn->body, 0, 0, 0, 0)) return false;

    TryDeferCtx td = {0};
    unsigned int tid = cg->tmp_id++;
    StrBuf inner = {0};
    if (wrap_def_try) {
        cg->try_depth = 1;
        cg->try_id_stack[1] = ++cg->next_try_id;
        cg->td_stack[cg->td_depth++] = &td;
    }

    push_scope(cg);
    if (owner) {
        Type *self_t = fl_type_named(owner->is_raw ? TY_RAW_STRUCT : TY_STRUCT, owner->name);
        VarSym *svs = (VarSym *)declare_var_ex(cg, "self", "_fl_v_self", self_t, owner->is_raw, fn->file, fn->line, fn->col);
        if (svs) svs->is_param = true;
        if (!owner->is_raw && !cg->freestanding) {
            emit_indent(cg, &inner);
            emit_arc_retain_val(cg, self_t, "_fl_v_self", &inner);
            if (wrap_def_try) td_add_hvar(&td, "_fl_v_self", self_t);
        }
        fl_type_free(self_t);
    }
    for (size_t p = 0; p < fn->param_count; p++) {
        if (owner && strcmp(fn->params[p].name, "self") == 0) {
            fl_error(fn->file, fn->params[p].line, fn->params[p].col, "Parameter cannot be named 'self' inside a method");
            cg->had_error = true; pop_scope(cg);
            if (wrap_def_try) { cg->td_depth--; cg->try_depth = 0; td_free(&td); }
            return false;
        }
        VarSym *pvs = (VarSym *)declare_var(cg, fn->params[p].name, fn->params[p].type, fn->file, fn->params[p].line, fn->params[p].col);
        if (!pvs) {
            pop_scope(cg);
            if (wrap_def_try) { cg->td_depth--; cg->try_depth = 0; td_free(&td); }
            return false;
        }
        pvs->is_param = true;
        if (!cg->freestanding && type_needs_arc(cg, fn->params[p].type)) {
            emit_indent(cg, &inner);
            emit_arc_retain_val(cg, fn->params[p].type, pvs->c_name, &inner);
            if (wrap_def_try) td_add_hvar(&td, pvs->c_name, fn->params[p].type);
        }
    }

    bool ok = gen_stmt_list(cg, &fn->body, &inner);
    if (ok) { emit_scope_unused_warnings(cg, &cg->scopes[cg->scope_count - 1]); emit_scope_cleanup(cg, &cg->scopes[cg->scope_count - 1], &inner); }
    pop_scope(cg);

    if (wrap_def_try) {
        cg->td_depth--;
        cg->try_depth = 0;
        if (!ok) { sb_free(&inner); td_free(&td); return false; }
        if (td.hoist.len > 0) sb_append_n(body, td.hoist.data, td.hoist.len);
        sb_printf(body, "    FlTryFrame _fl_tf_%u;\n    _fl_tf_%u.prev = _fl_try_top;\n    _fl_tf_%u.saved_zone = _fl_cur_zone;\n    _fl_tf_%u.saved_tmp = _fl_tmp_len;\n    _fl_try_top = &_fl_tf_%u;\n", tid, tid, tid, tid, tid);
        sb_printf(body, "    if (setjmp(_fl_tf_%u.env) == 0) {\n", tid);
        if (inner.len > 0) sb_append_n(body, inner.data, inner.len);
        sb_printf(body, "        _fl_try_top = _fl_tf_%u.prev;\n    } else {\n", tid);
        sb_printf(body, "        FlStr _fl_se_%u = _fl_err_msg;\n        _fl_err_msg = FL_STR(\"\");\n", tid);
        cg->indent = 2;
        emit_td_defers(cg, &td, body);
        emit_td_releases(cg, &td, body);
        sb_printf(body, "        fl_throw(_fl_se_%u);\n    }\n", tid);
        sb_free(&inner); td_free(&td);
    } else {
        if (!ok) { sb_free(&inner); return false; }
        if (inner.len > 0) sb_append_n(body, inner.data, inner.len);
        sb_free(&inner);
    }

    if (fn->attrs.noreturn) {
        sb_append(body, "    for (;;) {}\n");
    } else if (fn->ret_type->kind != TY_NONE) {
        if (cg->freestanding) sb_append(body, "    for (;;) {}\n");
        else sb_printf(body, "    fprintf(stderr, \"Runtime error: function '%s' reached end without returning a value\\n\");\n    exit(1);\n", fn->name);
    }
    sb_append(body, "}\n\n");
    return true;
}

/* ---- Raw Struct Cycle Check ---- */

static bool check_raw_cycle_type(const CodeGen *cg, const Type *t, const int *stack, size_t depth,
                                 const char *err_file, int err_line, int err_col);

static bool check_raw_cycle_struct(const CodeGen *cg, int sidx, int *stack, size_t depth) {
    if (sidx < 0) return true;
    const StructDecl *st = &cg->structs[sidx];
    if (!st->is_raw) return true;
    for (size_t i = 0; i < depth; i++) {
        if (stack[i] == sidx) {
            fl_error(st->file, st->line, st->col, "Cyclic %s definition involving '%s'",
                     st->is_union ? "raw union" : "raw struct", st->name);
            return false;
        }
    }
    if (depth >= 64) return false;
    stack[depth] = sidx;
    for (size_t f = 0; f < st->field_count; f++) {
        if (!check_raw_cycle_type(cg, st->fields[f].type, stack, depth + 1,
                                  st->file, st->fields[f].line, st->fields[f].col)) return false;
    }
    return true;
}

static bool check_raw_cycle_type(const CodeGen *cg, const Type *t, const int *stack, size_t depth,
                                 const char *err_file, int err_line, int err_col) {
    (void)err_file; (void)err_line; (void)err_col;
    if (t->kind == TY_RAW_STRUCT) {
        int tmp[64];
        for (size_t i = 0; i < depth; i++) tmp[i] = stack[i];
        return check_raw_cycle_struct(cg, find_struct_idx(cg, t->name), tmp, depth);
    }
    if (t->kind == TY_FIXED_ARR) return check_raw_cycle_type(cg, t->elem, stack, depth, err_file, err_line, err_col);
    if (t->kind == TY_TUPLE) {
        for (size_t i = 0; i < t->param_count; i++) {
            if (!check_raw_cycle_type(cg, t->params[i], stack, depth, err_file, err_line, err_col)) return false;
        }
    }
    return true;
}

static void free_gen_insts(GenInst *arr, size_t count) {
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < arr[i].arg_count; j++) fl_type_free(arr[i].args[j]);
        free(arr[i].args);
    }
    free(arr);
}

static void free_cg(CodeGen *cg) {
    clear_labels(cg);
    while (cg->scope_count > 0) pop_scope(cg);
    free(cg->scopes);
    for (int i = 0; i < 8; i++) fl_type_free(cg->mem_stats_fields[i].type);
    for (size_t i = 0; i < cg->struct_count; i++) fl_struct_free(&cg->structs[i]);
    free(cg->structs);
    for (size_t i = 0; i < cg->func_count; i++) fl_func_free(&cg->funcs[i]);
    free(cg->funcs);
    free(cg->gen_structs);
    free(cg->gen_funcs);
    free_gen_insts(cg->gen_struct_insts, cg->gen_struct_inst_count);
    free_gen_insts(cg->gen_func_insts, cg->gen_func_inst_count);
    sb_free(&cg->lambda_defs);
    sb_free(&cg->static_assert_buf);
    for (size_t i = 0; i < cg->u16_lit_count; i++) free(cg->u16_lits[i].units);
    free(cg->u16_lits);
    if (cg->const_vals) {
        for (size_t i = 0; i < cg->prog->const_count; i++) { fl_type_free(cg->const_vals[i].type); free(cg->const_vals[i].sval); }
        free(cg->const_vals);
    }
    if (cg->global_inits) {
        for (size_t i = 0; i < cg->prog->global_count; i++) { fl_type_free(cg->global_inits[i].type); free(cg->global_inits[i].sval); }
        free(cg->global_inits);
    }
    free(cg->global_has_init);
    for (size_t i = 0; i < cg->list_count; i++) { fl_type_free(cg->lists[i].type); free(cg->lists[i].key); }
    free(cg->lists);
    for (size_t i = 0; i < cg->farr_count; i++) { fl_type_free(cg->farrs[i].type); free(cg->farrs[i].key); }
    free(cg->farrs);
    for (size_t i = 0; i < cg->map_count; i++) { fl_type_free(cg->maps[i].type); free(cg->maps[i].key); }
    free(cg->maps);
    for (size_t i = 0; i < cg->fntype_count; i++) { fl_type_free(cg->fntypes[i].type); free(cg->fntypes[i].key); }
    free(cg->fntypes);
    for (size_t i = 0; i < cg->tuple_count; i++) { fl_type_free(cg->tuples[i].type); free(cg->tuples[i].key); }
    free(cg->tuples);
    free(cg->alias_resolving);
    free(cg->alias_resolved);
    free(cg->enum_need_name);
    free(cg->struct_need_new);
    free(cg->struct_need_cons);
    free(cg->struct_emitted);
    free(cg->struct_methods_done);
    free(cg->func_body_done);
}

static bool gen_pending_worklist(CodeGen *cg, StrBuf *body) {
    bool progress = true;
    while (progress) {
        progress = false;
        size_t sc = cg->struct_count;
        for (size_t i = 0; i < sc; i++) {
            if (cg->struct_methods_done[i]) continue;
            cg->struct_methods_done[i] = true;
            progress = true;
            size_t mc = cg->structs[i].method_count;
            for (size_t m = 0; m < mc; m++) {
                StructDecl owner_copy = fl_struct_clone(&cg->structs[i]);
                FuncDecl method_copy = fl_func_clone(&cg->structs[i].methods[m]);
                bool ok = gen_func_body(cg, &method_copy, &owner_copy, body);
                fl_func_free(&method_copy);
                fl_struct_free(&owner_copy);
                if (!ok) return false;
            }
        }
        size_t fc = cg->func_count;
        for (size_t i = 0; i < fc; i++) {
            if (cg->func_body_done[i]) continue;
            cg->func_body_done[i] = true;
            progress = true;
            FuncDecl fn_copy = fl_func_clone(&cg->funcs[i]);
            bool ok = gen_func_body(cg, &fn_copy, NULL, body);
            if (!ok) {
                for (size_t gi = 0; gi < cg->gen_func_inst_count; gi++) {
                    if (cg->gen_func_insts[gi].concrete_idx == (int)i) {
                        const FuncDecl *tmpl = cg->gen_funcs[cg->gen_func_insts[gi].tmpl_idx];
                        fprintf(stderr, "  note: while instantiating generic function '%s' at %s:%d:%d\n",
                                tmpl->name,
                                cg->gen_func_insts[gi].inst_file ? cg->gen_func_insts[gi].inst_file : "<input>",
                                cg->gen_func_insts[gi].inst_line, cg->gen_func_insts[gi].inst_col);
                        break;
                    }
                }
                fl_func_free(&fn_copy);
                return false;
            }
            fl_func_free(&fn_copy);
        }
    }
    return true;
}

char *fl_codegen(const char *file, const Program *prog, bool freestanding,
                 FlTargetKind target_kind, bool *out_need_math, bool *out_need_threads) {
    return fl_codegen_ex(file, prog, freestanding, target_kind, false, out_need_math, out_need_threads, NULL);
}

static bool resolve_struct_inheritance_dfs(CodeGen *cg, size_t idx, unsigned char *state) {
    if (state[idx] == 2) return true;
    if (state[idx] == 1) {
        fl_error(cg->structs[idx].file, cg->structs[idx].line, cg->structs[idx].col,
                 "Cyclic inheritance detected for '%s'", cg->structs[idx].name);
        return false;
    }
    state[idx] = 1;
    if (cg->structs[idx].base_name) {
        int bidx = find_struct_idx(cg, cg->structs[idx].base_name);
        if (bidx < 0) {
            fl_error(cg->structs[idx].file, cg->structs[idx].line, cg->structs[idx].col,
                     "Unknown base type '%s' in 'extends' clause of '%s'",
                     cg->structs[idx].base_name, cg->structs[idx].name);
            return false;
        }
        if (cg->structs[bidx].is_union) {
            fl_error(cg->structs[idx].file, cg->structs[idx].line, cg->structs[idx].col,
                     "Cannot extend 'raw union' type '%s'", cg->structs[bidx].name);
            return false;
        }
        if (cg->structs[bidx].is_raw != cg->structs[idx].is_raw) {
            fl_error(cg->structs[idx].file, cg->structs[idx].line, cg->structs[idx].col,
                     "Cannot extend %s '%s' from %s '%s'",
                     cg->structs[idx].is_raw ? "raw struct" : "struct", cg->structs[idx].name,
                     cg->structs[bidx].is_raw ? "raw struct" : "struct", cg->structs[bidx].name);
            return false;
        }
        if (!resolve_struct_inheritance_dfs(cg, (size_t)bidx, state)) return false;

        StructDecl *child = &cg->structs[idx];
        const StructDecl *parent = &cg->structs[bidx];
        /* Prepend base fields so Child shares exact prefix layout with Parent */
        size_t new_fc = parent->field_count + child->field_count;
        if (new_fc > 0) {
            FieldDecl *nf = (FieldDecl *)fl_calloc(new_fc, sizeof(FieldDecl));
            for (size_t f = 0; f < parent->field_count; f++) {
                nf[f].name = parent->fields[f].name ? fl_strdup_n(parent->fields[f].name, strlen(parent->fields[f].name)) : NULL;
                nf[f].type = fl_type_clone(parent->fields[f].type);
                nf[f].is_weak = parent->fields[f].is_weak;
                nf[f].line = parent->fields[f].line;
                nf[f].col = parent->fields[f].col;
            }
            for (size_t f = 0; f < child->field_count; f++) {
                nf[parent->field_count + f] = child->fields[f];
            }
            free(child->fields);
            child->fields = nf;
            child->field_count = new_fc;
        }
        /* Inherit parent interfaces onto child (deduplicated) */
        for (size_t k = 0; k < parent->iface_count; k++) {
            bool dup = false;
            for (size_t j = 0; j < child->iface_count; j++) {
                if (strcmp(child->ifaces[j], parent->ifaces[k]) == 0) { dup = true; break; }
            }
            if (!dup) {
                child->ifaces = (char **)fl_realloc(child->ifaces, (child->iface_count + 1) * sizeof(char *));
                child->ifaces[child->iface_count++] = fl_strdup_n(parent->ifaces[k], strlen(parent->ifaces[k]));
            }
        }
        /* Inherit parent methods in exact slot order so vtables align across hierarchies */
        {
            size_t cap = parent->method_count + child->method_count;
            FuncDecl *nm = cap > 0 ? (FuncDecl *)fl_calloc(cap, sizeof(FuncDecl)) : NULL;
            size_t ncnt = 0;
            for (size_t m = 0; m < parent->method_count; m++) {
                nm[ncnt++] = fl_func_clone(&parent->methods[m]);
            }
            for (size_t c = 0; c < child->method_count; c++) {
                int slot = -1;
                for (size_t k = 0; k < ncnt; k++) {
                    if (strcmp(nm[k].name, child->methods[c].name) == 0) { slot = (int)k; break; }
                }
                if (slot >= 0) {
                    fl_func_free(&nm[slot]);
                    nm[slot] = child->methods[c];
                } else {
                    nm[ncnt++] = child->methods[c];
                }
            }
            free(child->methods);
            child->methods = nm;
            child->method_count = ncnt;
        }
    }
    state[idx] = 2;
    return true;
}

char *fl_codegen_ex(const char *file, const Program *prog, bool freestanding,
                    FlTargetKind target_kind, bool test_mode,
                    bool *out_need_math, bool *out_need_threads, size_t *out_test_count) {
    CodeGen cg = {0};
    cg.file = file;
    cg.prog = prog;
    cg.freestanding = freestanding;
    cg.test_mode = test_mode;
    cg.target_kind = target_kind;
    if (out_test_count) *out_test_count = 0;
    g_hosted_str = !freestanding;
    g_active_structs_ptr = &cg.structs;
    g_active_struct_count_ptr = &cg.struct_count;
    if (!freestanding) {
        static const char *const ms_names[8] = {
            "live_objects", "live_bytes", "zone_bytes", "total_allocs",
            "total_frees", "zone_resets", "promotions", "cycles_collected"
        };
        cg.mem_stats_decl.name = "MemStats";
        cg.mem_stats_decl.is_raw = true;
        cg.mem_stats_decl.fields = cg.mem_stats_fields;
        cg.mem_stats_decl.field_count = 8;
        for (int i = 0; i < 8; i++) {
            cg.mem_stats_fields[i].name = (char *)ms_names[i];
            cg.mem_stats_fields[i].type = fl_type_prim(TY_INT);
        }
    }
    cg.prog_has_try = program_has_try(prog) || (test_mode && !freestanding);
    if (test_mode && !freestanding) {
        cg.has_any_try = true;
        cg.need_throw = true;
    }
    if (prog->const_count > 0)  cg.const_vals       = (ConstVal *)fl_calloc(prog->const_count, sizeof(ConstVal));
    if (prog->global_count > 0) {
        cg.global_inits    = (ConstVal *)fl_calloc(prog->global_count, sizeof(ConstVal));
        cg.global_has_init = (bool *)fl_calloc(prog->global_count, sizeof(bool));
    }
    if (prog->alias_count > 0) {
        cg.alias_resolving = (bool *)fl_calloc(prog->alias_count, sizeof(bool));
        cg.alias_resolved  = (bool *)fl_calloc(prog->alias_count, sizeof(bool));
    }
    if (prog->enum_count > 0)   cg.enum_need_name   = (bool *)fl_calloc(prog->enum_count, sizeof(bool));

    StrBuf body = {0}, final_out = {0};

    if (freestanding && prog->top_stmts.count > 0) {
        const Stmt *ts = prog->top_stmts.items[0];
        fl_error(ts->file, ts->line, ts->col,
                 "Top-level executable statements are not allowed in freestanding mode (place code inside functions)");
        goto fail;
    }
    if (freestanding && prog->init_stmts.count > 0) {
        const Stmt *is_ = prog->init_stmts.items[0];
        fl_error(is_->file, is_->line, is_->col,
                 "init blocks are not available in freestanding mode");
        goto fail;
    }

    /* 0. Partition concrete vs generic structs/unions and functions */
    for (size_t i = 0; i < prog->struct_count; i++) {
        const StructDecl *st = &prog->structs[i];
        if (st->type_param_count > 0) {
            cg.gen_structs = (const StructDecl **)fl_realloc(cg.gen_structs, (cg.gen_struct_count + 1) * sizeof(const StructDecl *));
            cg.gen_structs[cg.gen_struct_count++] = st;
        } else {
            cg_add_struct(&cg, fl_struct_clone(st));
        }
    }
    for (size_t i = 0; i < prog->func_count; i++) {
        const FuncDecl *fn = &prog->funcs[i];
        if (fn->type_param_count > 0) {
            cg.gen_funcs = (const FuncDecl **)fl_realloc(cg.gen_funcs, (cg.gen_func_count + 1) * sizeof(const FuncDecl *));
            cg.gen_funcs[cg.gen_func_count++] = fn;
        } else {
            cg_add_func(&cg, fl_func_clone(fn));
        }
    }

    /* Validate generic template names & duplicates */
    for (size_t i = 0; i < cg.gen_struct_count; i++) {
        const StructDecl *st = cg.gen_structs[i];
        if (is_builtin_type_name(freestanding, st->name)) { fl_error(st->file, st->line, st->col, "Generic type name '%s' conflicts with built-in type", st->name); goto fail; }
        if (!st->is_raw && fs_disallow(&cg, st->file, st->line, st->col, "Heap structs are")) goto fail;
        if (is_builtin_name(st->name)) { fl_error(st->file, st->line, st->col, "Generic type name '%s' conflicts with a built-in function", st->name); goto fail; }
        if (find_enum_idx(&cg, st->name) >= 0 || find_const_idx(&cg, st->name) >= 0 || find_struct_idx(&cg, st->name) >= 0) {
            fl_error(st->file, st->line, st->col, "Generic type name '%s' conflicts with another declaration", st->name); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(st->name, cg.gen_structs[j]->name) == 0) {
            fl_error(st->file, st->line, st->col, "Duplicate generic type declaration '%s'", st->name); goto fail;
        }
    }
    for (size_t i = 0; i < cg.gen_func_count; i++) {
        const FuncDecl *fn = cg.gen_funcs[i];
        if (is_builtin_name(fn->name)) { fl_error(fn->file, fn->line, fn->col, "Cannot redefine built-in function '%s'", fn->name); goto fail; }
        if (find_enum_idx(&cg, fn->name) >= 0 || find_struct_idx(&cg, fn->name) >= 0 ||
            find_gen_struct_idx(&cg, fn->name) >= 0 || find_alias_idx(&cg, fn->name) >= 0 ||
            find_const_idx(&cg, fn->name) >= 0 || find_global_idx(&cg, fn->name) >= 0 ||
            find_extern_idx(&cg, fn->name) >= 0 || find_func_idx(&cg, fn->name) >= 0) {
            fl_error(fn->file, fn->line, fn->col, "Generic function name '%s' conflicts with another declaration", fn->name); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(fn->name, cg.gen_funcs[j]->name) == 0) {
            fl_error(fn->file, fn->line, fn->col, "Duplicate generic function declaration '%s'", fn->name); goto fail;
        }
    }

    /* 1. Enums first so const/global/struct fields can reference them */
    for (size_t i = 0; i < prog->enum_count; i++) {
        const EnumDecl *en = &prog->enums[i];
        if (is_builtin_type_name(freestanding, en->name)) { fl_error(en->file, en->line, en->col, "Enum name '%s' conflicts with built-in type", en->name); goto fail; }
        if (is_builtin_name(en->name)) { fl_error(en->file, en->line, en->col, "Enum name '%s' conflicts with a built-in function", en->name); goto fail; }
        for (size_t j = 0; j < i; j++) if (strcmp(en->name, prog->enums[j].name) == 0) { fl_error(en->file, en->line, en->col, "Duplicate enum declaration '%s'", en->name); goto fail; }
        for (size_t v = 0; v < en->variant_count; v++)
            for (size_t u = 0; u < v; u++)
                if (strcmp(en->variants[v].name, en->variants[u].name) == 0) {
                    fl_error(en->file, en->variants[v].line, en->variants[v].col, "Duplicate variant '%s' in enum '%s'", en->variants[v].name, en->name);
                    goto fail;
                }
    }

    /* 1.4. Validate interfaces and resolve interface method signatures */
    for (size_t i = 0; i < prog->iface_count; i++) {
        if (freestanding) { fl_error(prog->ifaces[i].file, prog->ifaces[i].line, prog->ifaces[i].col, "Interfaces are not available in freestanding mode"); goto fail; }
        for (size_t j = 0; j < i; j++) if (strcmp(prog->ifaces[i].name, prog->ifaces[j].name) == 0) {
            fl_error(prog->ifaces[i].file, prog->ifaces[i].line, prog->ifaces[i].col, "Duplicate interface declaration '%s'", prog->ifaces[i].name); goto fail;
        }
        for (size_t m = 0; m < prog->ifaces[i].method_count; m++) {
            FuncDecl *fn = &prog->ifaces[i].methods[m];
            for (size_t k = 0; k < m; k++) if (strcmp(fn->name, prog->ifaces[i].methods[k].name) == 0) {
                fl_error(fn->file, fn->line, fn->col, "Duplicate method '%s' in interface '%s'", fn->name, prog->ifaces[i].name); goto fail;
            }
            if (!resolve_type(&cg, fn->ret_type, fn->file, fn->line, fn->col)) goto fail;
            for (size_t p = 0; p < fn->param_count; p++) {
                if (!resolve_type(&cg, fn->params[p].type, fn->file, fn->params[p].line, fn->params[p].col)) goto fail;
            }
        }
    }

    /* 1.5. Type aliases (may instantiate generic structs!) */
    for (size_t i = 0; i < prog->alias_count; i++) {
        const TypeAliasDecl *ad = &prog->aliases[i];
        if (is_builtin_type_name(freestanding, ad->name)) { fl_error(ad->file, ad->line, ad->col, "Type alias '%s' conflicts with built-in type", ad->name); goto fail; }
        if (is_builtin_name(ad->name)) { fl_error(ad->file, ad->line, ad->col, "Type alias '%s' conflicts with a built-in function", ad->name); goto fail; }
        if (find_enum_idx(&cg, ad->name) >= 0 || find_struct_idx(&cg, ad->name) >= 0 || find_gen_struct_idx(&cg, ad->name) >= 0) {
            fl_error(ad->file, ad->line, ad->col, "Type alias '%s' conflicts with another type", ad->name); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(ad->name, prog->aliases[j].name) == 0) {
            fl_error(ad->file, ad->line, ad->col, "Duplicate type alias '%s'", ad->name); goto fail;
        }
    }
    for (size_t i = 0; i < prog->alias_count; i++) {
        TypeAliasDecl *ad = &prog->aliases[i];
        if (!cg.alias_resolved[i]) {
            cg.alias_resolving[i] = true;
            bool ok = resolve_type(&cg, ad->target, ad->file, ad->line, ad->col);
            cg.alias_resolving[i] = false;
            if (!ok) goto fail;
            cg.alias_resolved[i] = true;
        }
    }

    /* 2. Constants */
    for (size_t i = 0; i < prog->const_count; i++) {
        const ConstDecl *cd = &prog->consts[i];
        if (is_builtin_name(cd->name)) { fl_error(cd->file, cd->line, cd->col, "Constant name '%s' conflicts with a built-in function", cd->name); goto fail; }
        if (find_enum_idx(&cg, cd->name) >= 0 || find_alias_idx(&cg, cd->name) >= 0) { fl_error(cd->file, cd->line, cd->col, "Constant name '%s' conflicts with a type", cd->name); goto fail; }
        for (size_t j = 0; j < i; j++) if (strcmp(cd->name, prog->consts[j].name) == 0) { fl_error(cd->file, cd->line, cd->col, "Duplicate constant declaration '%s'", cd->name); goto fail; }
        if (cd->ann_type && !resolve_type(&cg, cd->ann_type, cd->file, cd->line, cd->col)) goto fail;
        if (!eval_const_expr(&cg, cd->value, i, &cg.const_vals[i])) goto fail;
        if (cd->ann_type) {
            ConstVal *cv = &cg.const_vals[i];
            if (is_int_type(cd->ann_type) && is_int_type(cv->type)) {
                bool neg = !is_unsigned_kind(cv->type->kind) && !cv->is_u64 && cv->ival < 0;
                uint64_t mag = neg ? (uint64_t)(0 - (uint64_t)cv->ival) : cv_to_u64(cv);
                if (!int_val_fits_kind(mag, neg, cd->ann_type->kind) && !int_widens(cv->type->kind, cd->ann_type->kind)) {
                    error_type_mismatch(&cg, cd->value->file, cd->value->line, cd->value->col, "Constant value out of range for declared type", cd->ann_type, cv->type);
                    goto fail;
                }
                TypeKind tk = cd->ann_type->kind; uint64_t raw = cv_to_u64(cv);
                fl_type_free(cv->type); cv_store_int_kind(cv, tk, raw);
            } else if (cd->ann_type->kind == TY_FLOAT && is_int_type(cv->type)) {
                double f = cv_to_f64(cv); fl_type_free(cv->type); cv->type = fl_type_prim(TY_FLOAT); cv->fval = f;
            } else if (!fl_type_eq(cd->ann_type, cv->type)) {
                error_type_mismatch(&cg, cd->value->file, cd->value->line, cd->value->col, "Constant type mismatch", cd->ann_type, cv->type);
                goto fail;
            }
        }
    }

    /* 3. Concrete structs & unions (heap, raw struct, raw union) */
    size_t initial_struct_count = cg.struct_count;
    if (initial_struct_count > 0) {
        unsigned char *inh_state = (unsigned char *)fl_calloc(initial_struct_count, 1);
        bool inh_ok = true;
        for (size_t i = 0; i < initial_struct_count; i++) {
            if (!resolve_struct_inheritance_dfs(&cg, i, inh_state)) { inh_ok = false; break; }
        }
        free(inh_state);
        if (!inh_ok) goto fail;
    }
    for (size_t i = 0; i < initial_struct_count; i++) {
        if (is_builtin_type_name(freestanding, cg.structs[i].name)) { fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col, "Type name '%s' conflicts with built-in type", cg.structs[i].name); goto fail; }
        if (!cg.structs[i].is_raw && fs_disallow(&cg, cg.structs[i].file, cg.structs[i].line, cg.structs[i].col, "Heap structs are")) goto fail;
        if (!validate_and_resolve_attrs(&cg, &cg.structs[i].attrs,
                                        cg.structs[i].is_raw ? (cg.structs[i].is_union ? "raw union" : "raw struct") : "struct",
                                        false, false, NULL, 0, prog->const_count)) goto fail;
        if (is_builtin_name(cg.structs[i].name)) { fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col, "Type name '%s' conflicts with a built-in function", cg.structs[i].name); goto fail; }
        if (find_enum_idx(&cg, cg.structs[i].name) >= 0 || find_const_idx(&cg, cg.structs[i].name) >= 0) { fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col, "Type name '%s' conflicts with another declaration", cg.structs[i].name); goto fail; }
        for (size_t j = 0; j < i; j++) if (strcmp(cg.structs[i].name, cg.structs[j].name) == 0) { fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col, "Duplicate type declaration '%s'", cg.structs[i].name); goto fail; }
        size_t fcount = cg.structs[i].field_count;
        for (size_t f = 0; f < fcount; f++) {
            for (size_t g = 0; g < f; g++)
                if (strcmp(cg.structs[i].fields[f].name, cg.structs[i].fields[g].name) == 0) {
                    fl_error(cg.structs[i].file, cg.structs[i].fields[f].line, cg.structs[i].fields[f].col,
                             "Duplicate field '%s' in '%s'", cg.structs[i].fields[f].name, cg.structs[i].name);
                    goto fail;
                }
            if (cg.structs[i].fields[f].is_weak) {
                if (fs_disallow(&cg, cg.structs[i].file, cg.structs[i].fields[f].line, cg.structs[i].fields[f].col, "'weak' fields are")) goto fail;
                if (cg.structs[i].is_raw) {
                    fl_error(cg.structs[i].file, cg.structs[i].fields[f].line, cg.structs[i].fields[f].col,
                             "'weak' field '%s' is not allowed inside %s '%s'",
                             cg.structs[i].fields[f].name, cg.structs[i].is_union ? "raw union" : "raw struct", cg.structs[i].name);
                    goto fail;
                }
            }
            const char *sf = cg.structs[i].file;
            int fline = cg.structs[i].fields[f].line, fcol = cg.structs[i].fields[f].col;
            Type *ft_copy = fl_type_clone(cg.structs[i].fields[f].type);
            if (!resolve_type(&cg, ft_copy, sf, fline, fcol)) { fl_type_free(ft_copy); goto fail; }
            fl_type_free(cg.structs[i].fields[f].type);
            cg.structs[i].fields[f].type = ft_copy;
            if (cg.structs[i].fields[f].is_weak && ft_copy->kind != TY_STRUCT) {
                char *fs = fl_type_to_str(ft_copy);
                fl_error(sf, fline, fcol, "'weak' field '%s' in struct '%s' must reference a heap struct, got %s",
                         cg.structs[i].fields[f].name, cg.structs[i].name, fs);
                free(fs); goto fail;
            }
            if (cg.structs[i].is_raw && !is_fixed_size_type(ft_copy)) {
                char *fs = fl_type_to_str(ft_copy);
                fl_error(sf, fline, fcol, "%s '%s' field '%s' must be a fixed-size type, got %s",
                         cg.structs[i].is_union ? "Raw union" : "Raw struct", cg.structs[i].name, cg.structs[i].fields[f].name, fs);
                free(fs); goto fail;
            }
        }
        size_t mcount = cg.structs[i].method_count;
        for (size_t m = 0; m < mcount; m++) {
            for (size_t k = 0; k < m; k++) if (strcmp(cg.structs[i].methods[m].name, cg.structs[i].methods[k].name) == 0) {
                fl_error(cg.structs[i].methods[m].file, cg.structs[i].methods[m].line, cg.structs[i].methods[m].col,
                         "Duplicate method '%s' in '%s'", cg.structs[i].methods[m].name, cg.structs[i].name); goto fail;
            }
            if (lookup_field(&cg.structs[i], cg.structs[i].methods[m].name)) {
                fl_error(cg.structs[i].methods[m].file, cg.structs[i].methods[m].line, cg.structs[i].methods[m].col,
                         "Method '%s' conflicts with field of the same name in '%s'", cg.structs[i].methods[m].name, cg.structs[i].name); goto fail;
            }
            const char *mf = cg.structs[i].methods[m].file;
            int ml = cg.structs[i].methods[m].line, mc = cg.structs[i].methods[m].col;
            Type *rt_copy = fl_type_clone(cg.structs[i].methods[m].ret_type);
            if (!resolve_type(&cg, rt_copy, mf, ml, mc)) { fl_type_free(rt_copy); goto fail; }
            fl_type_free(cg.structs[i].methods[m].ret_type);
            cg.structs[i].methods[m].ret_type = rt_copy;
            size_t pcount = cg.structs[i].methods[m].param_count;
            for (size_t p = 0; p < pcount; p++) {
                int pl = cg.structs[i].methods[m].params[p].line, pc = cg.structs[i].methods[m].params[p].col;
                Type *pt_copy = fl_type_clone(cg.structs[i].methods[m].params[p].type);
                if (!resolve_type(&cg, pt_copy, mf, pl, pc)) { fl_type_free(pt_copy); goto fail; }
                fl_type_free(cg.structs[i].methods[m].params[p].type);
                cg.structs[i].methods[m].params[p].type = pt_copy;
            }
            if (!validate_and_resolve_attrs(&cg, &cg.structs[i].methods[m].attrs, "fn", true, false,
                                            cg.structs[i].methods[m].ret_type, cg.structs[i].methods[m].param_count, prog->const_count)) goto fail;
        }
    }
    for (size_t i = 0; i < initial_struct_count; i++) {
        /* v2.2 validate override signatures match base struct */
        if (cg.structs[i].base_name && !cg.structs[i].is_raw) {
            int bi = find_struct_idx(&cg, cg.structs[i].base_name);
            if (bi >= 0) {
                const StructDecl *par = &cg.structs[bi];
                const StructDecl *ch = &cg.structs[i];
                for (size_t m = 0; m < par->method_count && m < ch->method_count; m++) {
                    const FuncDecl *pm = &par->methods[m];
                    const FuncDecl *cm = &ch->methods[m];
                    bool bad = (pm->param_count != cm->param_count) || !fl_type_eq(pm->ret_type, cm->ret_type);
                    if (!bad) {
                        for (size_t p = 0; p < pm->param_count; p++) {
                            if (!fl_type_eq(pm->params[p].type, cm->params[p].type)) { bad = true; break; }
                        }
                    }
                    if (bad) {
                        fl_error(cm->file, cm->line, cm->col,
                                 "Override signature mismatch for '%s.%s' (does not match '%s.%s')",
                                 ch->name, cm->name, par->name, pm->name);
                        goto fail;
                    }
                }
            }
        }
        int stk[64];
        if (!check_raw_cycle_struct(&cg, (int)i, stk, 0)) goto fail;
        /* v2.2 validate every interface declared in implements is satisfied */
        if (!cg.structs[i].is_raw) {
            for (size_t k = 0; k < cg.structs[i].iface_count; k++) {
                int ii = find_iface_idx(&cg, cg.structs[i].ifaces[k]);
                if (ii < 0) {
                    fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col,
                             "Unknown interface '%s' in 'implements' clause of '%s'",
                             cg.structs[i].ifaces[k], cg.structs[i].name);
                    goto fail;
                }
                for (size_t m = 0; m < prog->ifaces[ii].method_count; m++) {
                    const FuncDecl *req = &prog->ifaces[ii].methods[m];
                    int mi = find_method_idx(&cg.structs[i], req->name);
                    if (mi < 0) {
                        fl_error(cg.structs[i].file, cg.structs[i].line, cg.structs[i].col,
                                 "Struct '%s' does not implement required method '%s' of interface '%s'",
                                 cg.structs[i].name, req->name, prog->ifaces[ii].name);
                        goto fail;
                    }
                    const FuncDecl *got = &cg.structs[i].methods[mi];
                    bool bad = (got->param_count != req->param_count) || !fl_type_eq(got->ret_type, req->ret_type);
                    if (!bad) {
                        for (size_t p = 0; p < req->param_count; p++) {
                            if (!fl_type_eq(got->params[p].type, req->params[p].type)) { bad = true; break; }
                        }
                    }
                    if (bad) {
                        fl_error(got->file, got->line, got->col,
                                 "Method '%s.%s' signature does not match interface '%s.%s'",
                                 cg.structs[i].name, got->name, prog->ifaces[ii].name, req->name);
                        goto fail;
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < initial_struct_count; i++) {
        size_t sacount = cg.structs[i].static_assert_count;
        for (size_t sa = 0; sa < sacount; sa++) {
            Expr *sa_cond = fl_expr_clone(cg.structs[i].static_asserts[sa].cond);
            char *sa_msg = cg.structs[i].static_asserts[sa].msg
                           ? fl_strdup_n(cg.structs[i].static_asserts[sa].msg, strlen(cg.structs[i].static_asserts[sa].msg))
                           : NULL;
            const char *sa_file = cg.structs[i].static_asserts[sa].file;
            int sa_line = cg.structs[i].static_asserts[sa].line;
            int sa_col = cg.structs[i].static_asserts[sa].col;
            bool ok_sa = check_static_assert(&cg, sa_cond, sa_msg, sa_file, sa_line, sa_col,
                                             prog->const_count, NULL, true);
            fl_expr_free(sa_cond);
            free(sa_msg);
            if (!ok_sa) goto fail;
        }
    }

    /* 4. Resolve extern & concrete function signatures before globals so globals can hold fn pointers */
    for (size_t i = 0; i < prog->extern_count; i++) {
        const ExternDecl *ex = &prog->externs[i];
        if (is_builtin_name(ex->name)) { fl_error(ex->file, ex->line, ex->col, "Extern function '%s' conflicts with a built-in function", ex->name); goto fail; }
        if (find_enum_idx(&cg, ex->name) >= 0 || find_struct_idx(&cg, ex->name) >= 0 ||
            find_gen_struct_idx(&cg, ex->name) >= 0 || find_alias_idx(&cg, ex->name) >= 0 ||
            find_const_idx(&cg, ex->name) >= 0 || find_global_idx(&cg, ex->name) >= 0) {
            fl_error(ex->file, ex->line, ex->col, "Extern function '%s' conflicts with another declaration", ex->name); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(ex->name, prog->externs[j].name) == 0) { fl_error(ex->file, ex->line, ex->col, "Duplicate extern declaration '%s'", ex->name); goto fail; }
        if (!resolve_type(&cg, ex->ret_type, ex->file, ex->line, ex->col)) goto fail;
        for (size_t p = 0; p < ex->param_count; p++) if (!resolve_type(&cg, ex->params[p].type, ex->file, ex->line, ex->col)) goto fail;
        if (!validate_and_resolve_attrs(&cg, &((ExternDecl *)ex)->attrs, "extern", false, false,
                                        ex->ret_type, ex->param_count, prog->const_count)) goto fail;
    }

    size_t initial_func_count = cg.func_count;
    for (size_t i = 0; i < initial_func_count; i++) {
        const char *fname = cg.funcs[i].name;
        const char *ff = cg.funcs[i].file;
        int fl = cg.funcs[i].line, fc = cg.funcs[i].col;
        if (is_builtin_name(fname)) { fl_error(ff, fl, fc, "Cannot redefine built-in function '%s'", fname); goto fail; }
        if (find_enum_idx(&cg, fname) >= 0 || find_struct_idx(&cg, fname) >= 0 ||
            find_gen_struct_idx(&cg, fname) >= 0 || find_alias_idx(&cg, fname) >= 0 ||
            find_const_idx(&cg, fname) >= 0 || find_global_idx(&cg, fname) >= 0 || find_extern_idx(&cg, fname) >= 0) {
            fl_error(ff, fl, fc, "Function name '%s' conflicts with another declaration", fname); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(fname, cg.funcs[j].name) == 0) { fl_error(ff, fl, fc, "Duplicate function declaration '%s'", fname); goto fail; }
        Type *rt_copy = fl_type_clone(cg.funcs[i].ret_type);
        if (!resolve_type(&cg, rt_copy, ff, fl, fc)) { fl_type_free(rt_copy); goto fail; }
        fl_type_free(cg.funcs[i].ret_type);
        cg.funcs[i].ret_type = rt_copy;
        size_t pcount = cg.funcs[i].param_count;
        for (size_t p = 0; p < pcount; p++) {
            int pl = cg.funcs[i].params[p].line, pc = cg.funcs[i].params[p].col;
            Type *pt_copy = fl_type_clone(cg.funcs[i].params[p].type);
            if (!resolve_type(&cg, pt_copy, ff, pl, pc)) { fl_type_free(pt_copy); goto fail; }
            fl_type_free(cg.funcs[i].params[p].type);
            cg.funcs[i].params[p].type = pt_copy;
        }
        if (!validate_and_resolve_attrs(&cg, &cg.funcs[i].attrs, "fn", false, false,
                                        cg.funcs[i].ret_type, cg.funcs[i].param_count, prog->const_count)) goto fail;
        if (cg.funcs[i].attrs.export_name) {
            for (size_t j = 0; j < i; j++) {
                if (cg.funcs[j].attrs.export_name &&
                    strcmp(cg.funcs[j].attrs.export_name, cg.funcs[i].attrs.export_name) == 0) {
                    fl_error(cg.funcs[i].attrs.file, cg.funcs[i].attrs.line, cg.funcs[i].attrs.col,
                             "Duplicate '@export' symbol name '%s'", cg.funcs[i].attrs.export_name);
                    goto fail;
                }
            }
        }
    }

    /* Validate attributes on generic templates */
    for (size_t i = 0; i < cg.gen_struct_count; i++) {
        const StructDecl *gs = cg.gen_structs[i];
        FlAttrs copy = fl_attrs_clone(&gs->attrs);
        bool ok_a = validate_and_resolve_attrs(&cg, &copy, gs->is_raw ? (gs->is_union ? "raw union" : "raw struct") : "struct",
                                               false, true, NULL, 0, prog->const_count);
        fl_attrs_free(&copy);
        if (!ok_a) goto fail;
    }
    for (size_t i = 0; i < cg.gen_func_count; i++) {
        const FuncDecl *gf = cg.gen_funcs[i];
        FlAttrs copy = fl_attrs_clone(&gf->attrs);
        bool ok_a = validate_and_resolve_attrs(&cg, &copy, "fn", false, true, gf->ret_type, gf->param_count, prog->const_count);
        fl_attrs_free(&copy);
        if (!ok_a) goto fail;
    }

    /* 5. Globals (mutable top-level state) */
    for (size_t i = 0; i < prog->global_count; i++) {
        GlobalDecl *gd = &prog->globals[i];
        if (is_builtin_name(gd->name)) { fl_error(gd->file, gd->line, gd->col, "Global name '%s' conflicts with a built-in function", gd->name); goto fail; }
        if (find_enum_idx(&cg, gd->name) >= 0 || find_struct_idx(&cg, gd->name) >= 0 ||
            find_gen_struct_idx(&cg, gd->name) >= 0 || find_alias_idx(&cg, gd->name) >= 0 || find_const_idx(&cg, gd->name) >= 0) {
            fl_error(gd->file, gd->line, gd->col, "Global name '%s' conflicts with another declaration", gd->name); goto fail;
        }
        for (size_t j = 0; j < i; j++) if (strcmp(gd->name, prog->globals[j].name) == 0) { fl_error(gd->file, gd->line, gd->col, "Duplicate global declaration '%s'", gd->name); goto fail; }
        if (!validate_and_resolve_attrs(&cg, &gd->attrs, "global", false, false, NULL, 0, prog->const_count)) goto fail;
        if (gd->attrs.export_name) {
            for (size_t j = 0; j < initial_func_count; j++) {
                if (cg.funcs[j].attrs.export_name &&
                    strcmp(cg.funcs[j].attrs.export_name, gd->attrs.export_name) == 0) {
                    fl_error(gd->attrs.file, gd->attrs.line, gd->attrs.col,
                             "Duplicate '@export' symbol name '%s' (conflicts with function)", gd->attrs.export_name);
                    goto fail;
                }
            }
            for (size_t j = 0; j < i; j++) {
                if (prog->globals[j].attrs.export_name &&
                    strcmp(prog->globals[j].attrs.export_name, gd->attrs.export_name) == 0) {
                    fl_error(gd->attrs.file, gd->attrs.line, gd->attrs.col,
                             "Duplicate '@export' symbol name '%s'", gd->attrs.export_name);
                    goto fail;
                }
            }
        }
        if (gd->ann_type) {
            if (!resolve_type(&cg, gd->ann_type, gd->file, gd->line, gd->col)) goto fail;
            bool ok_g = is_fixed_size_type(gd->ann_type) || gd->ann_type->kind == TY_STR ||
                        (!freestanding && (gd->ann_type->kind == TY_STRUCT || gd->ann_type->kind == TY_IFACE ||
                                           gd->ann_type->kind == TY_LIST || gd->ann_type->kind == TY_MAP ||
                                           gd->ann_type->kind == TY_JSON || gd->ann_type->kind == TY_THREAD || gd->ann_type->kind == TY_MUTEX));
            if (!ok_g) {
                char *gs = fl_type_to_str(gd->ann_type);
                fl_error(gd->file, gd->line, gd->col, "Global variable type %s must be fixed-size or str", gs);
                free(gs); goto fail;
            }
        }
        if (gd->init) {
            if (!eval_const_expr(&cg, gd->init, prog->const_count, &cg.global_inits[i])) goto fail;
            cg.global_has_init[i] = true;
            if (!gd->ann_type) {
                gd->ann_type = fl_type_clone(cg.global_inits[i].type);
            } else {
                ConstVal *cv = &cg.global_inits[i];
                if (is_int_type(gd->ann_type) && is_int_type(cv->type)) {
                    bool neg = !is_unsigned_kind(cv->type->kind) && !cv->is_u64 && cv->ival < 0;
                    uint64_t mag = neg ? (uint64_t)(0 - (uint64_t)cv->ival) : cv_to_u64(cv);
                    if (!int_val_fits_kind(mag, neg, gd->ann_type->kind) && !int_widens(cv->type->kind, gd->ann_type->kind)) {
                        error_type_mismatch(&cg, gd->init->file, gd->init->line, gd->init->col, "Global initializer out of range", gd->ann_type, cv->type);
                        goto fail;
                    }
                    TypeKind tk = gd->ann_type->kind; uint64_t raw = cv_to_u64(cv);
                    fl_type_free(cv->type); cv_store_int_kind(cv, tk, raw);
                } else if (gd->ann_type->kind == TY_FLOAT && is_int_type(cv->type)) {
                    double f = cv_to_f64(cv); fl_type_free(cv->type); cv->type = fl_type_prim(TY_FLOAT); cv->fval = f;
                } else if (gd->ann_type->kind == TY_PTR && cv->type->kind == TY_TPTR) {
                    /* implicit *T -> ptr */
                } else if ((gd->ann_type->kind == TY_TPTR || gd->ann_type->kind == TY_FN ||
                            gd->ann_type->kind == TY_STRUCT || gd->ann_type->kind == TY_IFACE ||
                            gd->ann_type->kind == TY_LIST || gd->ann_type->kind == TY_MAP ||
                            gd->ann_type->kind == TY_JSON || gd->ann_type->kind == TY_THREAD || gd->ann_type->kind == TY_MUTEX) &&
                           gd->init->kind == EXPR_NULL) {
                    fl_type_free(cv->type); cv->type = fl_type_clone(gd->ann_type); cv->uval = 0; free(cv->sval); cv->sval = NULL;
                } else if (!fl_type_eq(gd->ann_type, cv->type)) {
                    error_type_mismatch(&cg, gd->init->file, gd->init->line, gd->init->col, "Global initializer type mismatch", gd->ann_type, cv->type);
                    goto fail;
                }
            }
        }
    }

    /* 5b. Top-level static_assert checks */
    for (size_t i = 0; i < prog->static_assert_count; i++) {
        const StaticAssertDecl *sa = &prog->static_asserts[i];
        if (!check_static_assert(&cg, sa->cond, sa->msg, sa->file, sa->line, sa->col, prog->const_count, NULL, true)) goto fail;
    }

    /* 6. Generate all concrete struct methods & functions (worklist handles monomorphizations) */
    if (!gen_pending_worklist(&cg, &body)) goto fail;

    /* 7. main() (hosted mode) or test runner (test_mode), followed by worklist for generics instantiated inside main() */
    if (!freestanding && test_mode) {
        size_t test_count = 0;
        for (size_t i = 0; i < initial_func_count; i++) {
            if (cg.funcs[i].attrs.is_test) test_count++;
        }
        if (out_test_count) *out_test_count = test_count;
        Type *t_none = fl_type_prim(TY_NONE);
        cg.current_ret = t_none; cg.current_struct = NULL; cg.in_func = false;
        cg.func_has_try = stmt_list_has_try(&prog->init_stmts);
        cg.try_depth = 0; cg.loop_depth = 0; cg.zone_depth = 0; cg.active_defer_count = 0; cg.indent = 1;
        clear_labels(&cg);
        StrBuf init_buf = {0};
        if (prog->init_stmts.count > 0) {
            push_scope(&cg);
            cg.indent++;
            bool iok = gen_stmt_list(&cg, &prog->init_stmts, &init_buf);
            if (iok) { emit_scope_unused_warnings(&cg, &cg.scopes[cg.scope_count - 1]); emit_scope_cleanup(&cg, &cg.scopes[cg.scope_count - 1], &init_buf); }
            cg.indent--;
            pop_scope(&cg);
            if (!iok) { sb_free(&init_buf); fl_type_free(t_none); goto fail; }
            if (!gen_pending_worklist(&cg, &body)) { sb_free(&init_buf); fl_type_free(t_none); goto fail; }
        }
        fl_type_free(t_none);
        sb_append(&body, "int main(void) {\n");
        if (cg.need_threads) sb_append(&body, "    fl_rt_init();\n");
        sb_append(&body, "    FlZone *_fl_fz = NULL; (void)_fl_fz;\n");
        {
            bool any_gl_init = false;
            for (size_t gi = 0; gi < prog->global_count; gi++) {
                const GlobalDecl *gd = &prog->globals[gi];
                if (!cg.global_has_init[gi] && (gd->ann_type->kind == TY_LIST || gd->ann_type->kind == TY_MAP)) {
                    if (!any_gl_init) { sb_append(&body, "    size_t _fl_gtm = _fl_tmp_len;\n"); any_gl_init = true; }
                    char *gct = c_type_str(gd->ann_type);
                    sb_append(&body, "    ");
                    emit_global_cname(gd, &body);
                    if (gd->ann_type->kind == TY_LIST) {
                        mark_list_op(&cg, gd->ann_type, LIST_OP_NEW);
                        int idx = register_list(&cg, gd->ann_type);
                        sb_printf(&body, " = (%s)fl_assign_obj_val(NULL, (FlObj *)fl_lnew_%s(), NULL);\n", gct, cg.lists[idx].key);
                    } else {
                        mark_map_op(&cg, gd->ann_type, MAP_OP_NEW);
                        int idx = register_map(&cg, gd->ann_type);
                        sb_printf(&body, " = (%s)fl_assign_obj_val(NULL, (FlObj *)fl_mnew_%s(), NULL);\n", gct, cg.maps[idx].key);
                    }
                    free(gct);
                }
            }
            if (any_gl_init) sb_append(&body, "    fl_tmp_drain(_fl_gtm);\n");
        }
        if (init_buf.len > 0) {
            sb_append(&body, "    {\n");
            sb_append_n(&body, init_buf.data, init_buf.len);
            sb_append(&body, "    }\n");
        }
        sb_free(&init_buf);
        sb_append(&body, "    int volatile _fl_passed = 0;\n    int volatile _fl_failed = 0;\n");
        for (size_t i = 0; i < initial_func_count; i++) {
            if (!cg.funcs[i].attrs.is_test) continue;
            StrBuf cname = {0};
            emit_func_cname(&cg, &cg.funcs[i], &cname);
            sb_append(&body,
                "    {\n"
                "        FlZone *_fl_tz_save = _fl_cur_zone;\n"
                "        size_t _fl_tt_save = _fl_tmp_len;\n"
                "        FlTryFrame _fl_ttf;\n"
                "        _fl_ttf.prev = _fl_try_top;\n"
                "        _fl_ttf.saved_zone = _fl_tz_save;\n"
                "        _fl_ttf.saved_tmp = _fl_tt_save;\n"
                "        _fl_try_top = &_fl_ttf;\n"
                "        if (setjmp(_fl_ttf.env) == 0) {\n");
            sb_printf(&body, "            %s();\n", cname.data);
            sb_append(&body,
                "            _fl_try_top = _fl_ttf.prev;\n"
                "            fl_tmp_drain(_fl_tt_save);\n"
                "            while (_fl_cur_zone != _fl_tz_save) fl_zone_exit(_fl_cur_zone);\n"
                "            _fl_passed++;\n");
            sb_append(&body, "            printf(\"  PASS ");
            sb_append_cstr_body(&body, cg.funcs[i].name, strlen(cg.funcs[i].name), true);
            sb_append(&body, "\\n\");\n"
                "        } else {\n"
                "            FlStr _fl_terr = _fl_err_msg;\n"
                "            _fl_err_msg = FL_STR(\"\");\n"
                "            fl_tmp_drain(_fl_tt_save);\n"
                "            while (_fl_cur_zone != _fl_tz_save) fl_zone_exit(_fl_cur_zone);\n"
                "            _fl_failed++;\n"
                "            printf(\"  FAIL ");
            sb_append_cstr_body(&body, cg.funcs[i].name, strlen(cg.funcs[i].name), true);
            sb_append(&body, ": %s\\n\", _fl_terr.data ? _fl_terr.data : \"unknown error\");\n"
                "            fl_str_release(_fl_terr);\n"
                "        }\n"
                "    }\n");
            sb_free(&cname);
        }
        sb_append(&body, "    printf(\"%d passed, %d failed\\n\", _fl_passed, _fl_failed);\n");
        sb_append(&body, "    return _fl_failed > 0 ? 1 : 0;\n}\n");
    } else if (!freestanding) {
        Type *t_none = fl_type_prim(TY_NONE);
        cg.current_ret = t_none; cg.current_struct = NULL; cg.in_func = false;
        cg.func_has_try = stmt_list_has_try(&prog->top_stmts);
        cg.try_depth = 0; cg.loop_depth = 0; cg.zone_depth = 0; cg.active_defer_count = 0; cg.indent = 1;
        clear_labels(&cg);
        if (!collect_labels_list(&cg, &prog->top_stmts, 0, 0, 0, 0)) { fl_type_free(t_none); goto fail; }

        StrBuf init_buf = {0};
        if (prog->init_stmts.count > 0) {
            push_scope(&cg);
            cg.indent++;
            bool iok = gen_stmt_list(&cg, &prog->init_stmts, &init_buf);
            if (iok) { emit_scope_unused_warnings(&cg, &cg.scopes[cg.scope_count - 1]); emit_scope_cleanup(&cg, &cg.scopes[cg.scope_count - 1], &init_buf); }
            cg.indent--;
            pop_scope(&cg);
            if (!iok) { sb_free(&init_buf); fl_type_free(t_none); goto fail; }
        }

        StrBuf main_buf = {0};
        push_scope(&cg);
        bool ok = gen_stmt_list(&cg, &prog->top_stmts, &main_buf);
        if (ok) { emit_scope_unused_warnings(&cg, &cg.scopes[cg.scope_count - 1]); emit_scope_cleanup(&cg, &cg.scopes[cg.scope_count - 1], &main_buf); }
        pop_scope(&cg);
        fl_type_free(t_none);
        if (!ok) { sb_free(&init_buf); sb_free(&main_buf); goto fail; }

        if (!gen_pending_worklist(&cg, &body)) { sb_free(&init_buf); sb_free(&main_buf); goto fail; }

        if (cg.need_args) sb_append(&body, "int main(int argc, char **argv) {\n    _fl_argc = argc;\n    _fl_argv = argv;\n");
        else sb_append(&body, "int main(void) {\n");
        if (cg.need_threads) sb_append(&body, "    fl_rt_init();\n");
        sb_append(&body, "    FlZone *_fl_fz = NULL; (void)_fl_fz;\n");
        {
            bool any_gl_init = false;
            for (size_t gi = 0; gi < prog->global_count; gi++) {
                const GlobalDecl *gd = &prog->globals[gi];
                if (!cg.global_has_init[gi] && (gd->ann_type->kind == TY_LIST || gd->ann_type->kind == TY_MAP)) {
                    if (!any_gl_init) { sb_append(&body, "    size_t _fl_gtm = _fl_tmp_len;\n"); any_gl_init = true; }
                    char *gct = c_type_str(gd->ann_type);
                    sb_append(&body, "    ");
                    emit_global_cname(gd, &body);
                    if (gd->ann_type->kind == TY_LIST) {
                        mark_list_op(&cg, gd->ann_type, LIST_OP_NEW);
                        int idx = register_list(&cg, gd->ann_type);
                        sb_printf(&body, " = (%s)fl_assign_obj_val(NULL, (FlObj *)fl_lnew_%s(), NULL);\n", gct, cg.lists[idx].key);
                    } else {
                        mark_map_op(&cg, gd->ann_type, MAP_OP_NEW);
                        int idx = register_map(&cg, gd->ann_type);
                        sb_printf(&body, " = (%s)fl_assign_obj_val(NULL, (FlObj *)fl_mnew_%s(), NULL);\n", gct, cg.maps[idx].key);
                    }
                    free(gct);
                }
            }
            if (any_gl_init) sb_append(&body, "    fl_tmp_drain(_fl_gtm);\n");
        }
        if (init_buf.len > 0) {
            sb_append(&body, "    {\n");
            sb_append_n(&body, init_buf.data, init_buf.len);
            sb_append(&body, "    }\n");
        }
        sb_free(&init_buf);
        if (main_buf.len > 0) sb_append_n(&body, main_buf.data, main_buf.len);
        sb_append(&body, "    return 0;\n}\n");
        sb_free(&main_buf);
    }

    if (cg.need_threads) {
        Type *tfn = fl_type_fn(NULL, 0, fl_type_prim(TY_NONE));
        int fi = register_fntype(&cg, tfn);
        cg.fntypes[fi].need_chk = true;
        fl_type_free(tfn);
    }
    emit_helpers(&cg, &final_out);
    if (cg.lambda_defs.len > 0) sb_append_n(&final_out, cg.lambda_defs.data, cg.lambda_defs.len);
    sb_append_n(&final_out, body.data, body.len);
    if (out_need_math) *out_need_math = cg.need_math;
    if (out_need_threads) *out_need_threads = cg.need_threads;
    sb_free(&body); free_cg(&cg);
    g_hosted_str = false;
    g_active_structs_ptr = NULL;
    g_active_struct_count_ptr = NULL;
    return final_out.data;

fail:
    sb_free(&body); sb_free(&final_out); free_cg(&cg);
    g_hosted_str = false;
    g_active_structs_ptr = NULL;
    g_active_struct_count_ptr = NULL;
    return NULL;
}
