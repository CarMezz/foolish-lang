#include "foolish.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Type Helpers ---- */

Type *fl_type_prim(TypeKind kind) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = kind;
    return t;
}

Type *fl_type_named(TypeKind kind, const char *name) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = kind;
    t->name = fl_strdup_n(name, strlen(name));
    return t;
}

Type *fl_type_tptr(Type *elem) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_TPTR;
    t->elem = elem;
    return t;
}

Type *fl_type_fn(Type **params, size_t param_count, Type *ret) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_FN;
    t->params = params;
    t->param_count = param_count;
    t->elem = ret;
    return t;
}

Type *fl_type_tuple(Type **elems, size_t count) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_TUPLE;
    t->params = elems;
    t->param_count = count;
    return t;
}

Type *fl_type_list(Type *elem) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_LIST;
    t->elem = elem;
    return t;
}

Type *fl_type_fixed_arr(Type *elem, Expr *len_expr, size_t resolved_len) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_FIXED_ARR;
    t->elem = elem;
    t->arr_len_expr = len_expr;
    t->arr_len = resolved_len;
    return t;
}

Type *fl_type_map(Type *key, Type *val) {
    Type *t = (Type *)fl_calloc(1, sizeof(Type));
    t->kind = TY_MAP;
    t->key = key;
    t->elem = val;
    return t;
}

Type *fl_type_clone(const Type *t) {
    if (!t) return NULL;
    Type *c = (Type *)fl_calloc(1, sizeof(Type));
    c->kind = t->kind;
    c->abi = t->abi;
    c->arr_len = t->arr_len;
    if (t->arr_len_expr) c->arr_len_expr = fl_expr_clone(t->arr_len_expr);
    if (t->name) c->name = fl_strdup_n(t->name, strlen(t->name));
    if (t->key) c->key = fl_type_clone(t->key);
    if (t->elem) c->elem = fl_type_clone(t->elem);
    if (t->param_count > 0 && t->params) {
        c->param_count = t->param_count;
        c->params = (Type **)fl_calloc(t->param_count, sizeof(Type *));
        for (size_t i = 0; i < t->param_count; i++) {
            c->params[i] = fl_type_clone(t->params[i]);
        }
    }
    if (t->type_arg_count > 0 && t->type_args) {
        c->type_arg_count = t->type_arg_count;
        c->type_args = (Type **)fl_calloc(t->type_arg_count, sizeof(Type *));
        for (size_t i = 0; i < t->type_arg_count; i++) {
            c->type_args[i] = fl_type_clone(t->type_args[i]);
        }
    }
    return c;
}

void fl_type_free(Type *t) {
    if (!t) return;
    free(t->name);
    fl_type_free(t->key);
    fl_type_free(t->elem);
    fl_expr_free(t->arr_len_expr);
    if (t->params) {
        for (size_t i = 0; i < t->param_count; i++) fl_type_free(t->params[i]);
        free(t->params);
    }
    if (t->type_args) {
        for (size_t i = 0; i < t->type_arg_count; i++) fl_type_free(t->type_args[i]);
        free(t->type_args);
    }
    free(t);
}

bool fl_type_eq(const Type *a, const Type *b) {
    if (!a || !b) return a == b;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
    case TY_ENUM:
    case TY_STRUCT:
    case TY_RAW_STRUCT:
    case TY_IFACE:
        if (!a->name || !b->name || strcmp(a->name, b->name) != 0) return false;
        if (a->type_arg_count != b->type_arg_count) return false;
        for (size_t i = 0; i < a->type_arg_count; i++) {
            if (!fl_type_eq(a->type_args[i], b->type_args[i])) return false;
        }
        return true;
    case TY_TPTR:
    case TY_LIST:
        return fl_type_eq(a->elem, b->elem);
    case TY_FIXED_ARR:
        return a->arr_len == b->arr_len && fl_type_eq(a->elem, b->elem);
    case TY_MAP:
        return fl_type_eq(a->key, b->key) && fl_type_eq(a->elem, b->elem);
    case TY_FN:
        if (a->abi != b->abi || a->param_count != b->param_count || !fl_type_eq(a->elem, b->elem)) return false;
        for (size_t i = 0; i < a->param_count; i++) {
            if (!fl_type_eq(a->params[i], b->params[i])) return false;
        }
        return true;
    case TY_TUPLE:
        if (a->param_count != b->param_count) return false;
        for (size_t i = 0; i < a->param_count; i++) {
            if (!fl_type_eq(a->params[i], b->params[i])) return false;
        }
        return true;
    default:
        return true;
    }
}

char *fl_type_to_str(const Type *t) {
    if (!t) return fl_strdup_n("void", 4);
    switch (t->kind) {
    case TY_NONE:  return fl_strdup_n("void", 4);
    case TY_INT:   return fl_strdup_n("int", 3);
    case TY_I8:    return fl_strdup_n("i8", 2);
    case TY_I16:   return fl_strdup_n("i16", 3);
    case TY_I32:   return fl_strdup_n("i32", 3);
    case TY_U8:    return fl_strdup_n("u8", 2);
    case TY_U16:   return fl_strdup_n("u16", 3);
    case TY_U32:   return fl_strdup_n("u32", 3);
    case TY_U64:   return fl_strdup_n("u64", 3);
    case TY_FLOAT: return fl_strdup_n("float", 5);
    case TY_BOOL:  return fl_strdup_n("bool", 4);
    case TY_STR:   return fl_strdup_n("str", 3);
    case TY_PTR:   return fl_strdup_n("ptr", 3);
    case TY_TPTR: {
        char *e = fl_type_to_str(t->elem);
        size_t len = strlen(e) + 2;
        char *res = (char *)fl_malloc(len);
        snprintf(res, len, "*%s", e);
        free(e);
        return res;
    }
    case TY_FN: {
        char *ret = (t->elem && t->elem->kind != TY_NONE) ? fl_type_to_str(t->elem) : NULL;
        const char *abi_pfx = t->abi == FL_ABI_MS ? "@abi(\"ms\") " : (t->abi == FL_ABI_SYSV ? "@abi(\"sysv\") " : "");
        size_t cap = strlen(abi_pfx) + 32 + (ret ? strlen(ret) + 4 : 0);
        char **ps = NULL;
        if (t->param_count > 0) {
            ps = (char **)fl_calloc(t->param_count, sizeof(char *));
            for (size_t i = 0; i < t->param_count; i++) {
                ps[i] = fl_type_to_str(t->params[i]);
                cap += strlen(ps[i]) + 2;
            }
        }
        char *res = (char *)fl_malloc(cap);
        strcpy(res, abi_pfx);
        strcat(res, "fn(");
        for (size_t i = 0; i < t->param_count; i++) {
            if (i > 0) strcat(res, ", ");
            strcat(res, ps[i]);
            free(ps[i]);
        }
        free(ps);
        strcat(res, ")");
        if (ret) { strcat(res, " -> "); strcat(res, ret); free(ret); }
        return res;
    }
    case TY_TUPLE: {
        size_t cap = 8;
        char **es = (char **)fl_calloc(t->param_count, sizeof(char *));
        for (size_t i = 0; i < t->param_count; i++) {
            es[i] = fl_type_to_str(t->params[i]);
            cap += strlen(es[i]) + 2;
        }
        char *res = (char *)fl_malloc(cap);
        strcpy(res, "(");
        for (size_t i = 0; i < t->param_count; i++) {
            if (i > 0) strcat(res, ", ");
            strcat(res, es[i]);
            free(es[i]);
        }
        free(es);
        strcat(res, ")");
        return res;
    }
    case TY_ENUM:
    case TY_STRUCT:
    case TY_RAW_STRUCT:
    case TY_IFACE:
        if (t->type_arg_count == 0) return fl_strdup_n(t->name, strlen(t->name));
        {
            size_t cap = strlen(t->name) + 4;
            char **as = (char **)fl_calloc(t->type_arg_count, sizeof(char *));
            for (size_t i = 0; i < t->type_arg_count; i++) {
                as[i] = fl_type_to_str(t->type_args[i]);
                cap += strlen(as[i]) + 2;
            }
            char *res = (char *)fl_malloc(cap);
            strcpy(res, t->name);
            strcat(res, "[");
            for (size_t i = 0; i < t->type_arg_count; i++) {
                if (i > 0) strcat(res, ", ");
                strcat(res, as[i]);
                free(as[i]);
            }
            free(as);
            strcat(res, "]");
            return res;
        }
    case TY_JSON:   return fl_strdup_n("Json", 4);
    case TY_THREAD: return fl_strdup_n("Thread", 6);
    case TY_MUTEX:  return fl_strdup_n("Mutex", 5);
    case TY_LIST: {
        char *e = fl_type_to_str(t->elem);
        size_t len = strlen(e) + 3;
        char *res = (char *)fl_malloc(len);
        snprintf(res, len, "%s[]", e);
        free(e);
        return res;
    }
    case TY_FIXED_ARR: {
        char *e = fl_type_to_str(t->elem);
        size_t len = strlen(e) + 32;
        char *res = (char *)fl_malloc(len);
        snprintf(res, len, "[%s; %lu]", e, (unsigned long)t->arr_len);
        free(e);
        return res;
    }
    case TY_MAP: {
        char *k = fl_type_to_str(t->key);
        char *v = fl_type_to_str(t->elem);
        size_t len = strlen(k) + strlen(v) + 8;
        char *res = (char *)fl_malloc(len);
        snprintf(res, len, "map[%s, %s]", k, v);
        free(k);
        free(v);
        return res;
    }
    }
    return fl_strdup_n("unknown", 7);
}

/* ---- Parser Core ---- */

enum {
    STOP_ELSE  = 1u << 0,
    STOP_CASE  = 1u << 1,
    STOP_CATCH = 1u << 2,
    STOP_FINALLY = 1u << 3
};

typedef struct {
    const char *file;
    const TokenList *tokens;
    size_t pos;
    bool had_error;
    bool silent;
    int sync_id;
} Parser;

static const Token *peek(const Parser *p) {
    return &p->tokens->items[p->pos];
}

static const Token *peek_n(const Parser *p, size_t offset) {
    size_t idx = p->pos + offset;
    if (idx >= p->tokens->count) {
        return &p->tokens->items[p->tokens->count - 1];
    }
    return &p->tokens->items[idx];
}

static const Token *advance(Parser *p) {
    const Token *t = &p->tokens->items[p->pos];
    if (t->kind != TOK_EOF) {
        p->pos++;
    }
    return t;
}

static bool check(const Parser *p, TokKind kind) {
    return peek(p)->kind == kind;
}

static bool tok_is_ident_kw(const Token *t, const char *kw) {
    size_t klen = strlen(kw);
    return t->kind == TOK_IDENT && t->len == klen && memcmp(t->start, kw, klen) == 0;
}

static bool match(Parser *p, TokKind kind) {
    if (check(p, kind)) {
        advance(p);
        return true;
    }
    return false;
}

static const Token *expect(Parser *p, TokKind kind, const char *what) {
    const Token *t = peek(p);
    if (t->kind != kind) {
        if (!p->silent) fl_error(p->file, t->line, t->col, "Expected %s, got %s", what, fl_tok_name(t->kind));
        p->had_error = true;
        return NULL;
    }
    return advance(p);
}

static void skip_newlines(Parser *p) {
    while (match(p, TOK_NEWLINE)) {
    }
}

static bool expect_stmt_end(Parser *p) {
    const Token *t = peek(p);
    if (t->kind == TOK_NEWLINE) {
        advance(p);
        return true;
    }
    if (t->kind == TOK_EOF) {
        return true;
    }
    if (t->kind == TOK_SEMI) {
        fl_error(p->file, t->line, t->col, "Unexpected ';' (Foolish does not use semicolons)");
        p->had_error = true;
        return false;
    }
    fl_error(p->file, t->line, t->col, "Expected newline at end of statement, got %s", fl_tok_name(t->kind));
    p->had_error = true;
    return false;
}

static Expr *new_expr(const Parser *p, ExprKind kind, int line, int col) {
    Expr *e = (Expr *)fl_calloc(1, sizeof(Expr));
    e->kind = kind;
    e->file = p->file;
    e->line = line;
    e->col = col;
    return e;
}

static Stmt *new_stmt(const Parser *p, StmtKind kind, int line, int col) {
    Stmt *s = (Stmt *)fl_calloc(1, sizeof(Stmt));
    s->kind = kind;
    s->file = p->file;
    s->line = line;
    s->col = col;
    return s;
}

static void stmt_list_push(StmtList *list, Stmt *stmt) {
    if (list->count >= list->cap) {
        size_t new_cap = list->cap == 0 ? 16 : list->cap * 2;
        list->items = (Stmt **)fl_realloc(list->items, new_cap * sizeof(Stmt *));
        list->cap = new_cap;
    }
    list->items[list->count++] = stmt;
}

/* ---- Free Helpers ---- */

static void free_stmt_list(StmtList *list);

void fl_expr_free(Expr *e) {
    if (!e) return;
    switch (e->kind) {
    case EXPR_STRING:
        for (size_t i = 0; i < e->as.str.part_count; i++) {
            if (e->as.str.parts[i].is_expr) {
                fl_expr_free(e->as.str.parts[i].expr);
            } else {
                free(e->as.str.parts[i].text);
            }
        }
        free(e->as.str.parts);
        break;
    case EXPR_U16_STRING:
        free(e->as.u16_str.units);
        break;
    case EXPR_IDENT:
        free(e->as.ident);
        break;
    case EXPR_UNARY:
        fl_expr_free(e->as.unary.operand);
        break;
    case EXPR_BINARY:
        fl_expr_free(e->as.binary.left);
        fl_expr_free(e->as.binary.right);
        break;
    case EXPR_CAST:
        fl_expr_free(e->as.cast.expr);
        fl_type_free(e->as.cast.target_type);
        break;
    case EXPR_IS:
        fl_expr_free(e->as.is_expr.expr);
        fl_type_free(e->as.is_expr.target_type);
        break;
    case EXPR_SIZEOF:
        fl_type_free(e->as.sizeof_expr.target_type);
        break;
    case EXPR_CALL:
        free(e->as.call.name);
        for (size_t i = 0; i < e->as.call.type_arg_count; i++) {
            fl_type_free(e->as.call.type_args[i]);
        }
        free(e->as.call.type_args);
        for (size_t i = 0; i < e->as.call.arg_count; i++) {
            fl_expr_free(e->as.call.args[i]);
        }
        free(e->as.call.args);
        break;
    case EXPR_CALL_EXPR:
        fl_expr_free(e->as.call_expr.callee);
        for (size_t i = 0; i < e->as.call_expr.arg_count; i++) {
            fl_expr_free(e->as.call_expr.args[i]);
        }
        free(e->as.call_expr.args);
        break;
    case EXPR_TUPLE:
        for (size_t i = 0; i < e->as.tuple.item_count; i++) {
            fl_expr_free(e->as.tuple.items[i]);
        }
        free(e->as.tuple.items);
        break;
    case EXPR_LIST:
        for (size_t i = 0; i < e->as.list.item_count; i++) {
            fl_expr_free(e->as.list.items[i]);
        }
        free(e->as.list.items);
        break;
    case EXPR_INDEX:
        fl_expr_free(e->as.index.target);
        fl_expr_free(e->as.index.index);
        break;
    case EXPR_FIELD:
        fl_expr_free(e->as.field.target);
        free(e->as.field.field);
        break;
    case EXPR_METHOD_CALL:
        fl_expr_free(e->as.mcall.target);
        free(e->as.mcall.method);
        for (size_t i = 0; i < e->as.mcall.arg_count; i++) {
            fl_expr_free(e->as.mcall.args[i]);
        }
        free(e->as.mcall.args);
        break;
    case EXPR_ZONE:
        free_stmt_list(&e->as.zone_expr.body);
        break;
    case EXPR_LAMBDA:
        for (size_t i = 0; i < e->as.lambda.param_count; i++) {
            free(e->as.lambda.params[i].name);
            fl_type_free(e->as.lambda.params[i].type);
        }
        free(e->as.lambda.params);
        fl_type_free(e->as.lambda.ret_type);
        free_stmt_list(&e->as.lambda.body);
        break;
    default:
        break;
    }
    free(e);
}

static void free_expr(Expr *e) {
    fl_expr_free(e);
}

static void free_stmt(Stmt *s);

static void free_stmt_list(StmtList *list) {
    for (size_t i = 0; i < list->count; i++) {
        free_stmt(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

void fl_stmt_free(Stmt *s) {
    free_stmt(s);
}

static void free_stmt(Stmt *s) {
    if (!s) return;
    switch (s->kind) {
    case STMT_VAR_DECL:
        free(s->as.var_decl.name);
        fl_type_free(s->as.var_decl.ann_type);
        free_expr(s->as.var_decl.init);
        break;
    case STMT_ASSIGN:
        free(s->as.assign.name);
        free_expr(s->as.assign.value);
        break;
    case STMT_COMPOUND_ASSIGN:
        free_expr(s->as.compound.target);
        free_expr(s->as.compound.value);
        break;
    case STMT_LVALUE_ASSIGN:
        free_expr(s->as.lvalue_assign.target);
        free_expr(s->as.lvalue_assign.value);
        break;
    case STMT_TUPLE_UNPACK:
        for (size_t i = 0; i < s->as.unpack.name_count; i++) free(s->as.unpack.names[i]);
        free(s->as.unpack.names);
        free(s->as.unpack.name_lines);
        free(s->as.unpack.name_cols);
        free_expr(s->as.unpack.value);
        break;
    case STMT_SHOW:
        free_expr(s->as.show.value);
        break;
    case STMT_ASK:
        free(s->as.ask.name);
        break;
    case STMT_LABEL:
        free(s->as.label.name);
        break;
    case STMT_GOTO:
        free(s->as.goto_stmt.name);
        break;
    case STMT_STOP:
    case STMT_BREAK:
    case STMT_CONTINUE:
        break;
    case STMT_RETURN:
        free_expr(s->as.ret.value);
        break;
    case STMT_THROW:
        free_expr(s->as.throw_stmt.value);
        break;
    case STMT_DEFER:
        free_stmt(s->as.defer_stmt.stmt);
        break;
    case STMT_ASM:
        free(s->as.asm_stmt.instr);
        for (size_t i = 0; i < s->as.asm_stmt.operand_count; i++) {
            free(s->as.asm_stmt.operands[i].constraint);
            free_expr(s->as.asm_stmt.operands[i].expr);
        }
        free(s->as.asm_stmt.operands);
        for (size_t i = 0; i < s->as.asm_stmt.clobber_count; i++) {
            free(s->as.asm_stmt.clobbers[i]);
        }
        free(s->as.asm_stmt.clobbers);
        break;
    case STMT_ASSERT:
        free_expr(s->as.assert_stmt.cond);
        free_expr(s->as.assert_stmt.msg);
        break;
    case STMT_STATIC_ASSERT:
        free_expr(s->as.static_assert_stmt.cond);
        free(s->as.static_assert_stmt.msg);
        break;
    case STMT_ZONE:
        free_stmt_list(&s->as.zone_stmt.body);
        break;
    case STMT_KEEP:
        free_expr(s->as.keep_stmt.value);
        break;
    case STMT_IF:
        for (size_t i = 0; i < s->as.if_stmt.branch_count; i++) {
            free_expr(s->as.if_stmt.branches[i].cond);
            free_stmt_list(&s->as.if_stmt.branches[i].body);
        }
        free(s->as.if_stmt.branches);
        free_stmt_list(&s->as.if_stmt.else_body);
        break;
    case STMT_MATCH:
        free_expr(s->as.match_stmt.subject);
        for (size_t i = 0; i < s->as.match_stmt.case_count; i++) {
            free_expr(s->as.match_stmt.cases[i].pattern);
            free_stmt_list(&s->as.match_stmt.cases[i].body);
        }
        free(s->as.match_stmt.cases);
        free_stmt_list(&s->as.match_stmt.else_body);
        break;
    case STMT_TRY:
        free_stmt_list(&s->as.try_stmt.try_body);
        free(s->as.try_stmt.err_var);
        free_stmt_list(&s->as.try_stmt.catch_body);
        free_stmt_list(&s->as.try_stmt.finally_body);
        break;
    case STMT_REPEAT:
        free_expr(s->as.repeat_stmt.count);
        free_stmt_list(&s->as.repeat_stmt.body);
        break;
    case STMT_FOR:
        free(s->as.for_stmt.idx_var);
        free(s->as.for_stmt.var);
        free_expr(s->as.for_stmt.start);
        free_expr(s->as.for_stmt.end);
        free_expr(s->as.for_stmt.step);
        free_stmt_list(&s->as.for_stmt.body);
        break;
    case STMT_WHILE:
        free_expr(s->as.while_stmt.cond);
        free_stmt_list(&s->as.while_stmt.body);
        break;
    case STMT_EXPR:
        free_expr(s->as.expr_stmt.expr);
        break;
    }
    free(s);
}

static char *dup_opt_str(const char *s);

void fl_attrs_free(FlAttrs *a) {
    if (!a) return;
    free_expr(a->align_expr);
    free(a->section);
    free(a->export_name);
    memset(a, 0, sizeof(*a));
}

FlAttrs fl_attrs_clone(const FlAttrs *a) {
    FlAttrs c = {0};
    if (!a) return c;
    c.abi = a->abi;
    c.align = a->align;
    c.align_expr = fl_expr_clone(a->align_expr);
    c.has_align = a->has_align;
    c.section = dup_opt_str(a->section);
    c.export_name = dup_opt_str(a->export_name);
    c.noreturn = a->noreturn;
    c.used = a->used;
    c.is_test = a->is_test;
    c.file = a->file;
    c.line = a->line;
    c.col = a->col;
    return c;
}

void fl_func_free(FuncDecl *fn) {
    if (!fn) return;
    free(fn->name);
    for (size_t j = 0; j < fn->type_param_count; j++) free(fn->type_params[j]);
    free(fn->type_params);
    for (size_t j = 0; j < fn->param_count; j++) {
        free(fn->params[j].name);
        fl_type_free(fn->params[j].type);
    }
    free(fn->params);
    fl_type_free(fn->ret_type);
    free_stmt_list(&fn->body);
    fl_attrs_free(&fn->attrs);
    memset(fn, 0, sizeof(*fn));
}

static void free_func_decl(FuncDecl *fn) {
    fl_func_free(fn);
}

void fl_struct_free(StructDecl *st) {
    if (!st) return;
    free(st->name);
    free(st->base_name);
    for (size_t j = 0; j < st->iface_count; j++) free(st->ifaces[j]);
    free(st->ifaces);
    for (size_t j = 0; j < st->type_param_count; j++) free(st->type_params[j]);
    free(st->type_params);
    free(st->gen_template_name);
    for (size_t j = 0; j < st->gen_type_arg_count; j++) fl_type_free(st->gen_type_args[j]);
    free(st->gen_type_args);
    for (size_t j = 0; j < st->field_count; j++) {
        free(st->fields[j].name);
        fl_type_free(st->fields[j].type);
    }
    free(st->fields);
    for (size_t j = 0; j < st->method_count; j++) {
        free_func_decl(&st->methods[j]);
    }
    free(st->methods);
    for (size_t j = 0; j < st->static_assert_count; j++) {
        free_expr(st->static_asserts[j].cond);
        free(st->static_asserts[j].msg);
    }
    free(st->static_asserts);
    fl_attrs_free(&st->attrs);
    memset(st, 0, sizeof(*st));
}

static char *dup_opt_str(const char *s) {
    return s ? fl_strdup_n(s, strlen(s)) : NULL;
}

Expr *fl_expr_clone(const Expr *e) {
    if (!e) return NULL;
    Expr *c = (Expr *)fl_calloc(1, sizeof(Expr));
    c->kind = e->kind;
    c->file = e->file;
    c->line = e->line;
    c->col = e->col;
    switch (e->kind) {
    case EXPR_INT:
        c->as.int_lit = e->as.int_lit;
        break;
    case EXPR_FLOAT:
        c->as.float_val = e->as.float_val;
        break;
    case EXPR_BOOL:
        c->as.bool_val = e->as.bool_val;
        break;
    case EXPR_NULL:
        break;
    case EXPR_STRING:
        c->as.str.has_interp = e->as.str.has_interp;
        c->as.str.part_count = e->as.str.part_count;
        if (e->as.str.part_count > 0) {
            c->as.str.parts = (StrPart *)fl_calloc(e->as.str.part_count, sizeof(StrPart));
            for (size_t i = 0; i < e->as.str.part_count; i++) {
                const StrPart *sp = &e->as.str.parts[i];
                StrPart *dp = &c->as.str.parts[i];
                dp->is_expr = sp->is_expr;
                dp->line = sp->line;
                dp->col = sp->col;
                if (sp->is_expr) {
                    dp->expr = fl_expr_clone(sp->expr);
                } else {
                    dp->len = sp->len;
                    dp->text = fl_strdup_n(sp->text ? sp->text : "", sp->len);
                }
            }
        }
        break;
    case EXPR_U16_STRING:
        c->as.u16_str.unit_count = e->as.u16_str.unit_count;
        if (e->as.u16_str.unit_count > 0) {
            c->as.u16_str.units = (uint16_t *)fl_malloc(e->as.u16_str.unit_count * sizeof(uint16_t));
            memcpy(c->as.u16_str.units, e->as.u16_str.units, e->as.u16_str.unit_count * sizeof(uint16_t));
        }
        break;
    case EXPR_IDENT:
        c->as.ident = dup_opt_str(e->as.ident);
        break;
    case EXPR_UNARY:
        c->as.unary.op = e->as.unary.op;
        c->as.unary.operand = fl_expr_clone(e->as.unary.operand);
        break;
    case EXPR_BINARY:
        c->as.binary.op = e->as.binary.op;
        c->as.binary.left = fl_expr_clone(e->as.binary.left);
        c->as.binary.right = fl_expr_clone(e->as.binary.right);
        break;
    case EXPR_CAST:
        c->as.cast.expr = fl_expr_clone(e->as.cast.expr);
        c->as.cast.target_type = fl_type_clone(e->as.cast.target_type);
        break;
    case EXPR_IS:
        c->as.is_expr.expr = fl_expr_clone(e->as.is_expr.expr);
        c->as.is_expr.target_type = fl_type_clone(e->as.is_expr.target_type);
        break;
    case EXPR_SIZEOF:
        c->as.sizeof_expr.target_type = fl_type_clone(e->as.sizeof_expr.target_type);
        break;
    case EXPR_CALL:
        c->as.call.name = dup_opt_str(e->as.call.name);
        c->as.call.type_arg_count = e->as.call.type_arg_count;
        if (e->as.call.type_arg_count > 0) {
            c->as.call.type_args = (Type **)fl_calloc(e->as.call.type_arg_count, sizeof(Type *));
            for (size_t i = 0; i < e->as.call.type_arg_count; i++)
                c->as.call.type_args[i] = fl_type_clone(e->as.call.type_args[i]);
        }
        c->as.call.arg_count = e->as.call.arg_count;
        if (e->as.call.arg_count > 0) {
            c->as.call.args = (Expr **)fl_calloc(e->as.call.arg_count, sizeof(Expr *));
            for (size_t i = 0; i < e->as.call.arg_count; i++)
                c->as.call.args[i] = fl_expr_clone(e->as.call.args[i]);
        }
        break;
    case EXPR_CALL_EXPR:
        c->as.call_expr.callee = fl_expr_clone(e->as.call_expr.callee);
        c->as.call_expr.arg_count = e->as.call_expr.arg_count;
        if (e->as.call_expr.arg_count > 0) {
            c->as.call_expr.args = (Expr **)fl_calloc(e->as.call_expr.arg_count, sizeof(Expr *));
            for (size_t i = 0; i < e->as.call_expr.arg_count; i++)
                c->as.call_expr.args[i] = fl_expr_clone(e->as.call_expr.args[i]);
        }
        break;
    case EXPR_TUPLE:
        c->as.tuple.item_count = e->as.tuple.item_count;
        if (e->as.tuple.item_count > 0) {
            c->as.tuple.items = (Expr **)fl_calloc(e->as.tuple.item_count, sizeof(Expr *));
            for (size_t i = 0; i < e->as.tuple.item_count; i++)
                c->as.tuple.items[i] = fl_expr_clone(e->as.tuple.items[i]);
        }
        break;
    case EXPR_LIST:
        c->as.list.item_count = e->as.list.item_count;
        if (e->as.list.item_count > 0) {
            c->as.list.items = (Expr **)fl_calloc(e->as.list.item_count, sizeof(Expr *));
            for (size_t i = 0; i < e->as.list.item_count; i++)
                c->as.list.items[i] = fl_expr_clone(e->as.list.items[i]);
        }
        break;
    case EXPR_INDEX:
        c->as.index.target = fl_expr_clone(e->as.index.target);
        c->as.index.index = fl_expr_clone(e->as.index.index);
        break;
    case EXPR_FIELD:
        c->as.field.target = fl_expr_clone(e->as.field.target);
        c->as.field.field = dup_opt_str(e->as.field.field);
        break;
    case EXPR_METHOD_CALL:
        c->as.mcall.target = fl_expr_clone(e->as.mcall.target);
        c->as.mcall.method = dup_opt_str(e->as.mcall.method);
        c->as.mcall.arg_count = e->as.mcall.arg_count;
        if (e->as.mcall.arg_count > 0) {
            c->as.mcall.args = (Expr **)fl_calloc(e->as.mcall.arg_count, sizeof(Expr *));
            for (size_t i = 0; i < e->as.mcall.arg_count; i++)
                c->as.mcall.args[i] = fl_expr_clone(e->as.mcall.args[i]);
        }
        break;
    case EXPR_ZONE:
        c->as.zone_expr.body = fl_stmt_list_clone(&e->as.zone_expr.body);
        break;
    case EXPR_LAMBDA:
        c->as.lambda.param_count = e->as.lambda.param_count;
        if (e->as.lambda.param_count > 0) {
            c->as.lambda.params = (Param *)fl_calloc(e->as.lambda.param_count, sizeof(Param));
            for (size_t i = 0; i < e->as.lambda.param_count; i++) {
                c->as.lambda.params[i].name = dup_opt_str(e->as.lambda.params[i].name);
                c->as.lambda.params[i].type = fl_type_clone(e->as.lambda.params[i].type);
                c->as.lambda.params[i].line = e->as.lambda.params[i].line;
                c->as.lambda.params[i].col = e->as.lambda.params[i].col;
            }
        }
        c->as.lambda.ret_type = fl_type_clone(e->as.lambda.ret_type);
        c->as.lambda.body = fl_stmt_list_clone(&e->as.lambda.body);
        break;
    }
    return c;
}

StmtList fl_stmt_list_clone(const StmtList *src) {
    StmtList out = {0};
    if (!src || src->count == 0) return out;
    out.count = src->count;
    out.cap = src->count;
    out.items = (Stmt **)fl_calloc(src->count, sizeof(Stmt *));
    for (size_t i = 0; i < src->count; i++) out.items[i] = fl_stmt_clone(src->items[i]);
    return out;
}

Stmt *fl_stmt_clone(const Stmt *s) {
    if (!s) return NULL;
    Stmt *c = (Stmt *)fl_calloc(1, sizeof(Stmt));
    c->kind = s->kind;
    c->file = s->file;
    c->line = s->line;
    c->col = s->col;
    switch (s->kind) {
    case STMT_VAR_DECL:
        c->as.var_decl.name = dup_opt_str(s->as.var_decl.name);
        c->as.var_decl.ann_type = fl_type_clone(s->as.var_decl.ann_type);
        c->as.var_decl.init = fl_expr_clone(s->as.var_decl.init);
        break;
    case STMT_ASSIGN:
        c->as.assign.name = dup_opt_str(s->as.assign.name);
        c->as.assign.value = fl_expr_clone(s->as.assign.value);
        break;
    case STMT_COMPOUND_ASSIGN:
        c->as.compound.target = fl_expr_clone(s->as.compound.target);
        c->as.compound.op = s->as.compound.op;
        c->as.compound.value = fl_expr_clone(s->as.compound.value);
        break;
    case STMT_LVALUE_ASSIGN:
        c->as.lvalue_assign.target = fl_expr_clone(s->as.lvalue_assign.target);
        c->as.lvalue_assign.value = fl_expr_clone(s->as.lvalue_assign.value);
        break;
    case STMT_TUPLE_UNPACK:
        c->as.unpack.name_count = s->as.unpack.name_count;
        if (s->as.unpack.name_count > 0) {
            size_t n = s->as.unpack.name_count;
            c->as.unpack.names = (char **)fl_calloc(n, sizeof(char *));
            c->as.unpack.name_lines = (int *)fl_calloc(n, sizeof(int));
            c->as.unpack.name_cols = (int *)fl_calloc(n, sizeof(int));
            for (size_t i = 0; i < n; i++) {
                c->as.unpack.names[i] = dup_opt_str(s->as.unpack.names[i]);
                c->as.unpack.name_lines[i] = s->as.unpack.name_lines[i];
                c->as.unpack.name_cols[i] = s->as.unpack.name_cols[i];
            }
        }
        c->as.unpack.value = fl_expr_clone(s->as.unpack.value);
        break;
    case STMT_SHOW:
        c->as.show.value = fl_expr_clone(s->as.show.value);
        break;
    case STMT_ASK:
        c->as.ask.name = dup_opt_str(s->as.ask.name);
        break;
    case STMT_LABEL:
        c->as.label.name = dup_opt_str(s->as.label.name);
        break;
    case STMT_GOTO:
        c->as.goto_stmt.name = dup_opt_str(s->as.goto_stmt.name);
        break;
    case STMT_STOP:
    case STMT_BREAK:
    case STMT_CONTINUE:
        break;
    case STMT_RETURN:
        c->as.ret.value = fl_expr_clone(s->as.ret.value);
        break;
    case STMT_THROW:
        c->as.throw_stmt.value = fl_expr_clone(s->as.throw_stmt.value);
        break;
    case STMT_DEFER:
        c->as.defer_stmt.stmt = fl_stmt_clone(s->as.defer_stmt.stmt);
        break;
    case STMT_ASM:
        c->as.asm_stmt.instr = dup_opt_str(s->as.asm_stmt.instr);
        c->as.asm_stmt.extended = s->as.asm_stmt.extended;
        c->as.asm_stmt.operand_count = s->as.asm_stmt.operand_count;
        if (s->as.asm_stmt.operand_count > 0) {
            c->as.asm_stmt.operands = (AsmOperand *)fl_calloc(s->as.asm_stmt.operand_count, sizeof(AsmOperand));
            for (size_t i = 0; i < s->as.asm_stmt.operand_count; i++) {
                c->as.asm_stmt.operands[i].kind = s->as.asm_stmt.operands[i].kind;
                c->as.asm_stmt.operands[i].constraint = dup_opt_str(s->as.asm_stmt.operands[i].constraint);
                c->as.asm_stmt.operands[i].expr = fl_expr_clone(s->as.asm_stmt.operands[i].expr);
            }
        }
        c->as.asm_stmt.clobber_count = s->as.asm_stmt.clobber_count;
        if (s->as.asm_stmt.clobber_count > 0) {
            c->as.asm_stmt.clobbers = (char **)fl_calloc(s->as.asm_stmt.clobber_count, sizeof(char *));
            for (size_t i = 0; i < s->as.asm_stmt.clobber_count; i++) {
                c->as.asm_stmt.clobbers[i] = dup_opt_str(s->as.asm_stmt.clobbers[i]);
            }
        }
        break;
    case STMT_ASSERT:
        c->as.assert_stmt.cond = fl_expr_clone(s->as.assert_stmt.cond);
        c->as.assert_stmt.msg = fl_expr_clone(s->as.assert_stmt.msg);
        break;
    case STMT_STATIC_ASSERT:
        c->as.static_assert_stmt.cond = fl_expr_clone(s->as.static_assert_stmt.cond);
        c->as.static_assert_stmt.msg = dup_opt_str(s->as.static_assert_stmt.msg);
        break;
    case STMT_ZONE:
        c->as.zone_stmt.body = fl_stmt_list_clone(&s->as.zone_stmt.body);
        break;
    case STMT_KEEP:
        c->as.keep_stmt.value = fl_expr_clone(s->as.keep_stmt.value);
        break;
    case STMT_IF:
        c->as.if_stmt.branch_count = s->as.if_stmt.branch_count;
        c->as.if_stmt.has_else = s->as.if_stmt.has_else;
        if (s->as.if_stmt.branch_count > 0) {
            c->as.if_stmt.branches = (IfBranch *)fl_calloc(s->as.if_stmt.branch_count, sizeof(IfBranch));
            for (size_t i = 0; i < s->as.if_stmt.branch_count; i++) {
                c->as.if_stmt.branches[i].cond = fl_expr_clone(s->as.if_stmt.branches[i].cond);
                c->as.if_stmt.branches[i].body = fl_stmt_list_clone(&s->as.if_stmt.branches[i].body);
                c->as.if_stmt.branches[i].line = s->as.if_stmt.branches[i].line;
                c->as.if_stmt.branches[i].col = s->as.if_stmt.branches[i].col;
            }
        }
        c->as.if_stmt.else_body = fl_stmt_list_clone(&s->as.if_stmt.else_body);
        break;
    case STMT_MATCH:
        c->as.match_stmt.subject = fl_expr_clone(s->as.match_stmt.subject);
        c->as.match_stmt.case_count = s->as.match_stmt.case_count;
        c->as.match_stmt.has_else = s->as.match_stmt.has_else;
        if (s->as.match_stmt.case_count > 0) {
            c->as.match_stmt.cases = (MatchCase *)fl_calloc(s->as.match_stmt.case_count, sizeof(MatchCase));
            for (size_t i = 0; i < s->as.match_stmt.case_count; i++) {
                c->as.match_stmt.cases[i].pattern = fl_expr_clone(s->as.match_stmt.cases[i].pattern);
                c->as.match_stmt.cases[i].body = fl_stmt_list_clone(&s->as.match_stmt.cases[i].body);
                c->as.match_stmt.cases[i].line = s->as.match_stmt.cases[i].line;
                c->as.match_stmt.cases[i].col = s->as.match_stmt.cases[i].col;
            }
        }
        c->as.match_stmt.else_body = fl_stmt_list_clone(&s->as.match_stmt.else_body);
        break;
    case STMT_TRY:
        c->as.try_stmt.try_body = fl_stmt_list_clone(&s->as.try_stmt.try_body);
        c->as.try_stmt.has_catch = s->as.try_stmt.has_catch;
        c->as.try_stmt.err_var = dup_opt_str(s->as.try_stmt.err_var);
        c->as.try_stmt.err_line = s->as.try_stmt.err_line;
        c->as.try_stmt.err_col = s->as.try_stmt.err_col;
        c->as.try_stmt.catch_body = fl_stmt_list_clone(&s->as.try_stmt.catch_body);
        c->as.try_stmt.has_finally = s->as.try_stmt.has_finally;
        c->as.try_stmt.finally_body = fl_stmt_list_clone(&s->as.try_stmt.finally_body);
        break;
    case STMT_REPEAT:
        c->as.repeat_stmt.count = fl_expr_clone(s->as.repeat_stmt.count);
        c->as.repeat_stmt.body = fl_stmt_list_clone(&s->as.repeat_stmt.body);
        break;
    case STMT_FOR:
        c->as.for_stmt.idx_var = dup_opt_str(s->as.for_stmt.idx_var);
        c->as.for_stmt.idx_line = s->as.for_stmt.idx_line;
        c->as.for_stmt.idx_col = s->as.for_stmt.idx_col;
        c->as.for_stmt.var = dup_opt_str(s->as.for_stmt.var);
        c->as.for_stmt.var_line = s->as.for_stmt.var_line;
        c->as.for_stmt.var_col = s->as.for_stmt.var_col;
        c->as.for_stmt.is_each = s->as.for_stmt.is_each;
        c->as.for_stmt.start = fl_expr_clone(s->as.for_stmt.start);
        c->as.for_stmt.end = fl_expr_clone(s->as.for_stmt.end);
        c->as.for_stmt.step = fl_expr_clone(s->as.for_stmt.step);
        c->as.for_stmt.body = fl_stmt_list_clone(&s->as.for_stmt.body);
        break;
    case STMT_WHILE:
        c->as.while_stmt.cond = fl_expr_clone(s->as.while_stmt.cond);
        c->as.while_stmt.body = fl_stmt_list_clone(&s->as.while_stmt.body);
        break;
    case STMT_EXPR:
        c->as.expr_stmt.expr = fl_expr_clone(s->as.expr_stmt.expr);
        break;
    }
    return c;
}

FuncDecl fl_func_clone(const FuncDecl *fn) {
    FuncDecl c = {0};
    c.name = dup_opt_str(fn->name);
    c.type_param_count = fn->type_param_count;
    if (fn->type_param_count > 0) {
        c.type_params = (char **)fl_calloc(fn->type_param_count, sizeof(char *));
        for (size_t i = 0; i < fn->type_param_count; i++) c.type_params[i] = dup_opt_str(fn->type_params[i]);
    }
    c.param_count = fn->param_count;
    if (fn->param_count > 0) {
        c.params = (Param *)fl_calloc(fn->param_count, sizeof(Param));
        for (size_t i = 0; i < fn->param_count; i++) {
            c.params[i].name = dup_opt_str(fn->params[i].name);
            c.params[i].type = fl_type_clone(fn->params[i].type);
            c.params[i].line = fn->params[i].line;
            c.params[i].col = fn->params[i].col;
        }
    }
    c.ret_type = fl_type_clone(fn->ret_type);
    c.body = fl_stmt_list_clone(&fn->body);
    c.is_internal = fn->is_internal;
    c.attrs = fl_attrs_clone(&fn->attrs);
    c.file = fn->file;
    c.line = fn->line;
    c.col = fn->col;
    return c;
}

StructDecl fl_struct_clone(const StructDecl *st) {
    StructDecl c = {0};
    c.name = dup_opt_str(st->name);
    c.base_name = dup_opt_str(st->base_name);
    c.iface_count = st->iface_count;
    if (st->iface_count > 0) {
        c.ifaces = (char **)fl_calloc(st->iface_count, sizeof(char *));
        for (size_t i = 0; i < st->iface_count; i++) c.ifaces[i] = dup_opt_str(st->ifaces[i]);
    }
    c.is_raw = st->is_raw;
    c.is_packed = st->is_packed;
    c.is_union = st->is_union;
    c.type_param_count = st->type_param_count;
    if (st->type_param_count > 0) {
        c.type_params = (char **)fl_calloc(st->type_param_count, sizeof(char *));
        for (size_t i = 0; i < st->type_param_count; i++) c.type_params[i] = dup_opt_str(st->type_params[i]);
    }
    c.gen_template_name = dup_opt_str(st->gen_template_name);
    c.gen_type_arg_count = st->gen_type_arg_count;
    if (st->gen_type_arg_count > 0) {
        c.gen_type_args = (Type **)fl_calloc(st->gen_type_arg_count, sizeof(Type *));
        for (size_t i = 0; i < st->gen_type_arg_count; i++) c.gen_type_args[i] = fl_type_clone(st->gen_type_args[i]);
    }
    c.field_count = st->field_count;
    if (st->field_count > 0) {
        c.fields = (FieldDecl *)fl_calloc(st->field_count, sizeof(FieldDecl));
        for (size_t i = 0; i < st->field_count; i++) {
            c.fields[i].name = dup_opt_str(st->fields[i].name);
            c.fields[i].type = fl_type_clone(st->fields[i].type);
            c.fields[i].is_weak = st->fields[i].is_weak;
            c.fields[i].line = st->fields[i].line;
            c.fields[i].col = st->fields[i].col;
        }
    }
    c.method_count = st->method_count;
    if (st->method_count > 0) {
        c.methods = (FuncDecl *)fl_calloc(st->method_count, sizeof(FuncDecl));
        for (size_t i = 0; i < st->method_count; i++) c.methods[i] = fl_func_clone(&st->methods[i]);
    }
    c.static_assert_count = st->static_assert_count;
    if (st->static_assert_count > 0) {
        c.static_asserts = (StaticAssertDecl *)fl_calloc(st->static_assert_count, sizeof(StaticAssertDecl));
        for (size_t i = 0; i < st->static_assert_count; i++) {
            c.static_asserts[i].cond = fl_expr_clone(st->static_asserts[i].cond);
            c.static_asserts[i].msg = dup_opt_str(st->static_asserts[i].msg);
            c.static_asserts[i].file = st->static_asserts[i].file;
            c.static_asserts[i].line = st->static_asserts[i].line;
            c.static_asserts[i].col = st->static_asserts[i].col;
        }
    }
    c.attrs = fl_attrs_clone(&st->attrs);
    c.file = st->file;
    c.line = st->line;
    c.col = st->col;
    return c;
}

void fl_program_free(Program *prog) {
    if (!prog) return;
    for (size_t i = 0; i < prog->import_count; i++) {
        free(prog->imports[i].path);
    }
    free(prog->imports);

    for (size_t i = 0; i < prog->alias_count; i++) {
        free(prog->aliases[i].name);
        fl_type_free(prog->aliases[i].target);
    }
    free(prog->aliases);

    for (size_t i = 0; i < prog->const_count; i++) {
        free(prog->consts[i].name);
        fl_type_free(prog->consts[i].ann_type);
        free_expr(prog->consts[i].value);
    }
    free(prog->consts);

    for (size_t i = 0; i < prog->global_count; i++) {
        free(prog->globals[i].name);
        fl_type_free(prog->globals[i].ann_type);
        free_expr(prog->globals[i].init);
        fl_attrs_free(&prog->globals[i].attrs);
    }
    free(prog->globals);

    for (size_t i = 0; i < prog->extern_count; i++) {
        ExternDecl *ex = &prog->externs[i];
        free(ex->name);
        free(ex->header);
        for (size_t j = 0; j < ex->param_count; j++) {
            free(ex->params[j].name);
            fl_type_free(ex->params[j].type);
        }
        free(ex->params);
        fl_type_free(ex->ret_type);
        fl_attrs_free(&ex->attrs);
    }
    free(prog->externs);

    for (size_t i = 0; i < prog->enum_count; i++) {
        free(prog->enums[i].name);
        for (size_t j = 0; j < prog->enums[i].variant_count; j++) {
            free(prog->enums[i].variants[j].name);
        }
        free(prog->enums[i].variants);
    }
    free(prog->enums);

    for (size_t i = 0; i < prog->struct_count; i++) {
        fl_struct_free(&prog->structs[i]);
    }
    free(prog->structs);

    for (size_t i = 0; i < prog->iface_count; i++) {
        free(prog->ifaces[i].name);
        for (size_t m = 0; m < prog->ifaces[i].method_count; m++) {
            free_func_decl(&prog->ifaces[i].methods[m]);
        }
        free(prog->ifaces[i].methods);
    }
    free(prog->ifaces);

    for (size_t i = 0; i < prog->func_count; i++) {
        free_func_decl(&prog->funcs[i]);
    }
    free(prog->funcs);

    for (size_t i = 0; i < prog->static_assert_count; i++) {
        free_expr(prog->static_asserts[i].cond);
        free(prog->static_asserts[i].msg);
    }
    free(prog->static_asserts);

    free_stmt_list(&prog->init_stmts);
    free_stmt_list(&prog->top_stmts);
    free(prog);
}

/* ---- Type Parsing ---- */

static Expr *parse_expr(Parser *p);
static Type *parse_type(Parser *p);
static Expr *parse_string_expr(Parser *p, const Token *tok);

static char *parse_plain_string(Parser *p, const char *ctx) {
    const Token *st = expect(p, TOK_STRING, ctx);
    if (!st) return NULL;
    Expr *se = parse_string_expr(p, st);
    if (!se) return NULL;
    if (se->as.str.has_interp) {
        fl_error(p->file, st->line, st->col, "String literal here cannot contain interpolation");
        free_expr(se);
        p->had_error = true;
        return NULL;
    }
    char *res = fl_strdup_n(se->as.str.parts[0].text, se->as.str.parts[0].len);
    free_expr(se);
    return res;
}

static bool parse_abi_attr_arg(Parser *p, int line, int col, FlAbi *out_abi) {
    if (!expect(p, TOK_LPAREN, "'(' after '@abi'")) return false;
    char *s = parse_plain_string(p, "ABI string (\"ms\" or \"sysv\")");
    if (!s) return false;
    if (!expect(p, TOK_RPAREN, "')' after '@abi' string")) { free(s); return false; }
    if (strcmp(s, "ms") == 0) *out_abi = FL_ABI_MS;
    else if (strcmp(s, "sysv") == 0) *out_abi = FL_ABI_SYSV;
    else {
        fl_error(p->file, line, col, "Unknown ABI '%s' (expected \"ms\" or \"sysv\")", s);
        free(s); p->had_error = true; return false;
    }
    free(s);
    return true;
}

static bool parse_attrs(Parser *p, FlAttrs *out, bool allow_newlines_after) {
    memset(out, 0, sizeof(*out));
    while (check(p, TOK_AT)) {
        const Token *at = advance(p);
        if (!out->file) { out->file = p->file; out->line = at->line; out->col = at->col; }
        const Token *nt = expect(p, TOK_IDENT, "attribute name after '@'");
        if (!nt) { fl_attrs_free(out); return false; }
        char *aname = fl_strdup_n(nt->start, nt->len);
        if (strcmp(aname, "abi") == 0) {
            if (out->abi != FL_ABI_DEFAULT) {
                fl_error(p->file, at->line, at->col, "Duplicate '@abi' attribute");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            if (!parse_abi_attr_arg(p, at->line, at->col, &out->abi)) {
                free(aname); fl_attrs_free(out); return false;
            }
        } else if (strcmp(aname, "align") == 0) {
            if (out->has_align) {
                fl_error(p->file, at->line, at->col, "Duplicate '@align' attribute");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            if (!expect(p, TOK_LPAREN, "'(' after '@align'")) {
                free(aname); fl_attrs_free(out); return false;
            }
            Expr *ae = parse_expr(p);
            if (!ae) { free(aname); fl_attrs_free(out); return false; }
            if (!expect(p, TOK_RPAREN, "')' after '@align' argument")) {
                free_expr(ae); free(aname); fl_attrs_free(out); return false;
            }
            out->align_expr = ae;
            out->has_align = true;
        } else if (strcmp(aname, "section") == 0) {
            if (out->section) {
                fl_error(p->file, at->line, at->col, "Duplicate '@section' attribute");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            if (!expect(p, TOK_LPAREN, "'(' after '@section'")) {
                free(aname); fl_attrs_free(out); return false;
            }
            char *sec = parse_plain_string(p, "section name string");
            if (!sec) { free(aname); fl_attrs_free(out); return false; }
            if (!expect(p, TOK_RPAREN, "')' after '@section' string")) {
                free(sec); free(aname); fl_attrs_free(out); return false;
            }
            if (sec[0] == '\0') {
                fl_error(p->file, at->line, at->col, "'@section' name cannot be empty");
                free(sec); free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            out->section = sec;
        } else if (strcmp(aname, "export") == 0) {
            if (out->export_name) {
                fl_error(p->file, at->line, at->col, "Duplicate '@export' attribute");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            if (!expect(p, TOK_LPAREN, "'(' after '@export'")) {
                free(aname); fl_attrs_free(out); return false;
            }
            char *ex = parse_plain_string(p, "export symbol string");
            if (!ex) { free(aname); fl_attrs_free(out); return false; }
            if (!expect(p, TOK_RPAREN, "')' after '@export' string")) {
                free(ex); free(aname); fl_attrs_free(out); return false;
            }
            bool valid = ex[0] != '\0' && (isalpha((unsigned char)ex[0]) || ex[0] == '_');
            for (size_t i = 1; valid && ex[i]; i++) valid = isalnum((unsigned char)ex[i]) || ex[i] == '_';
            if (!valid) {
                fl_error(p->file, at->line, at->col, "Invalid '@export' symbol name '%s'", ex);
                free(ex); free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            out->export_name = ex;
        } else if (strcmp(aname, "noreturn") == 0) {
            if (check(p, TOK_LPAREN)) {
                fl_error(p->file, at->line, at->col, "'@noreturn' does not take arguments");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            out->noreturn = true;
        } else if (strcmp(aname, "used") == 0) {
            if (check(p, TOK_LPAREN)) {
                fl_error(p->file, at->line, at->col, "'@used' does not take arguments");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            out->used = true;
        } else if (strcmp(aname, "test") == 0) {
            if (check(p, TOK_LPAREN)) {
                fl_error(p->file, at->line, at->col, "'@test' does not take arguments");
                free(aname); fl_attrs_free(out); p->had_error = true; return false;
            }
            out->is_test = true;
        } else {
            fl_error(p->file, at->line, at->col, "Unknown attribute '@%s'", aname);
            free(aname); fl_attrs_free(out); p->had_error = true; return false;
        }
        free(aname);
        if (allow_newlines_after) skip_newlines(p);
    }
    return true;
}

static Type *parse_type_single(Parser *p) {
    const Token *t = peek(p);
    Type *base = NULL;
    FlAbi fn_abi = FL_ABI_DEFAULT;

    if (t->kind == TOK_AT) {
        FlAttrs ta = {0};
        if (!parse_attrs(p, &ta, false)) return NULL;
        if (ta.has_align || ta.section || ta.export_name || ta.noreturn || ta.used || ta.is_test) {
            fl_error(p->file, ta.line, ta.col, "Only '@abi(...)' is allowed on function types");
            fl_attrs_free(&ta); p->had_error = true; return NULL;
        }
        fn_abi = ta.abi;
        fl_attrs_free(&ta);
        t = peek(p);
        if (t->kind != TOK_KW_FN) {
            fl_error(p->file, t->line, t->col, "Expected 'fn' after '@abi(...)' in type");
            p->had_error = true; return NULL;
        }
    }

    switch (t->kind) {
    case TOK_KW_INT:   base = fl_type_prim(TY_INT);   advance(p); break;
    case TOK_KW_I8:    base = fl_type_prim(TY_I8);    advance(p); break;
    case TOK_KW_I16:   base = fl_type_prim(TY_I16);   advance(p); break;
    case TOK_KW_I32:   base = fl_type_prim(TY_I32);   advance(p); break;
    case TOK_KW_U8:    base = fl_type_prim(TY_U8);    advance(p); break;
    case TOK_KW_U16:   base = fl_type_prim(TY_U16);   advance(p); break;
    case TOK_KW_U32:   base = fl_type_prim(TY_U32);   advance(p); break;
    case TOK_KW_U64:   base = fl_type_prim(TY_U64);   advance(p); break;
    case TOK_KW_FLOAT: base = fl_type_prim(TY_FLOAT); advance(p); break;
    case TOK_KW_BOOL:  base = fl_type_prim(TY_BOOL);  advance(p); break;
    case TOK_KW_STR:   base = fl_type_prim(TY_STR);   advance(p); break;
    case TOK_KW_PTR:   base = fl_type_prim(TY_PTR);   advance(p); break;
    case TOK_STAR: {
        advance(p);
        Type *inner = parse_type_single(p);
        if (!inner) return NULL;
        base = fl_type_tptr(inner);
        break;
    }
    case TOK_KW_FN: {
        advance(p);
        if (!expect(p, TOK_LPAREN, "'(' after 'fn' in function type")) return NULL;
        Type **params = NULL;
        size_t param_count = 0, param_cap = 0;
        if (!check(p, TOK_RPAREN)) {
            for (;;) {
                Type *pt = parse_type(p);
                if (!pt) {
                    for (size_t i = 0; i < param_count; i++) fl_type_free(params[i]);
                    free(params);
                    return NULL;
                }
                if (param_count >= param_cap) {
                    param_cap = param_cap == 0 ? 4 : param_cap * 2;
                    params = (Type **)fl_realloc(params, param_cap * sizeof(Type *));
                }
                params[param_count++] = pt;
                if (!match(p, TOK_COMMA)) break;
            }
        }
        if (!expect(p, TOK_RPAREN, "')' after function type parameters")) {
            for (size_t i = 0; i < param_count; i++) fl_type_free(params[i]);
            free(params);
            return NULL;
        }
        Type *ret = fl_type_prim(TY_NONE);
        if (match(p, TOK_ARROW)) {
            fl_type_free(ret);
            ret = parse_type(p);
            if (!ret) {
                for (size_t i = 0; i < param_count; i++) fl_type_free(params[i]);
                free(params);
                return NULL;
            }
        }
        base = fl_type_fn(params, param_count, ret);
        base->abi = fn_abi;
        break;
    }
    case TOK_LPAREN: {
        advance(p);
        Type **elems = NULL;
        size_t count = 0, cap = 0;
        if (!check(p, TOK_RPAREN)) {
            for (;;) {
                Type *et = parse_type(p);
                if (!et) {
                    for (size_t i = 0; i < count; i++) fl_type_free(elems[i]);
                    free(elems);
                    return NULL;
                }
                if (count >= cap) {
                    cap = cap == 0 ? 4 : cap * 2;
                    elems = (Type **)fl_realloc(elems, cap * sizeof(Type *));
                }
                elems[count++] = et;
                if (!match(p, TOK_COMMA)) break;
            }
        }
        if (!expect(p, TOK_RPAREN, "')' to close tuple type")) {
            for (size_t i = 0; i < count; i++) fl_type_free(elems[i]);
            free(elems);
            return NULL;
        }
        if (count < 2 || count > 8) {
            if (!p->silent) fl_error(p->file, t->line, t->col, "Tuple type must have between 2 and 8 elements, got %lu", (unsigned long)count);
            for (size_t i = 0; i < count; i++) fl_type_free(elems[i]);
            free(elems);
            p->had_error = true;
            return NULL;
        }
        base = fl_type_tuple(elems, count);
        break;
    }
    case TOK_LBRACKET: {
        advance(p);
        Type *elem = parse_type(p);
        if (!elem) return NULL;
        if (!expect(p, TOK_SEMI, "';' in fixed array type [T; N]")) {
            fl_type_free(elem);
            return NULL;
        }
        Expr *len_expr = parse_expr(p);
        if (!len_expr) {
            fl_type_free(elem);
            return NULL;
        }
        if (!expect(p, TOK_RBRACKET, "']' to close fixed array type [T; N]")) {
            fl_type_free(elem);
            free_expr(len_expr);
            return NULL;
        }
        base = fl_type_fixed_arr(elem, len_expr, 0);
        break;
    }
    case TOK_KW_MAP: {
        advance(p);
        if (!expect(p, TOK_LBRACKET, "'[' after 'map'")) return NULL;
        Type *kt = parse_type(p);
        if (!kt) return NULL;
        if (!expect(p, TOK_COMMA, "',' between map key and value types")) {
            fl_type_free(kt);
            return NULL;
        }
        Type *vt = parse_type(p);
        if (!vt) {
            fl_type_free(kt);
            return NULL;
        }
        if (!expect(p, TOK_RBRACKET, "']' after map value type")) {
            fl_type_free(kt);
            fl_type_free(vt);
            return NULL;
        }
        base = fl_type_map(kt, vt);
        break;
    }
    case TOK_IDENT: {
        char *name = fl_strdup_n(t->start, t->len);
        advance(p);
        base = fl_type_named(TY_STRUCT, name); /* resolved to alias, TY_ENUM, TY_RAW_STRUCT, TY_STRUCT, Json/Thread/Mutex, or generic in codegen */
        free(name);
        if (check(p, TOK_LBRACKET) && peek_n(p, 1)->kind != TOK_RBRACKET) {
            advance(p); /* '[' */
            Type **targs = NULL;
            size_t tcount = 0, tcap = 0;
            if (check(p, TOK_RBRACKET)) {
                if (!p->silent) fl_error(p->file, peek(p)->line, peek(p)->col, "Expected type argument in '[...]'");
                p->had_error = true;
                fl_type_free(base);
                return NULL;
            }
            for (;;) {
                Type *ta = parse_type(p);
                if (!ta) {
                    for (size_t i = 0; i < tcount; i++) fl_type_free(targs[i]);
                    free(targs);
                    fl_type_free(base);
                    return NULL;
                }
                if (tcount >= tcap) {
                    tcap = tcap == 0 ? 4 : tcap * 2;
                    targs = (Type **)fl_realloc(targs, tcap * sizeof(Type *));
                }
                targs[tcount++] = ta;
                if (!match(p, TOK_COMMA)) break;
            }
            if (!expect(p, TOK_RBRACKET, "']' after generic type arguments")) {
                for (size_t i = 0; i < tcount; i++) fl_type_free(targs[i]);
                free(targs);
                fl_type_free(base);
                return NULL;
            }
            base->type_args = targs;
            base->type_arg_count = tcount;
        }
        break;
    }
    default:
        if (!p->silent) fl_error(p->file, t->line, t->col, "Expected type name, got %s", fl_tok_name(t->kind));
        p->had_error = true;
        return NULL;
    }
    return base;
}

static Type *parse_type(Parser *p) {
    Type *base = parse_type_single(p);
    if (!base) return NULL;
    while (match(p, TOK_LBRACKET)) {
        if (!expect(p, TOK_RBRACKET, "']' in list type")) {
            fl_type_free(base);
            return NULL;
        }
        base = fl_type_list(base);
    }
    return base;
}

/* ---- String & Interpolation Parsing ---- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} CharVec;

static void cv_push(CharVec *v, char c) {
    if (v->len + 1 >= v->cap) {
        size_t new_cap = v->cap == 0 ? 32 : v->cap * 2;
        v->data = (char *)fl_realloc(v->data, new_cap);
        v->cap = new_cap;
    }
    v->data[v->len++] = c;
    v->data[v->len] = '\0';
}

typedef struct {
    StrPart *items;
    size_t count;
    size_t cap;
} PartVec;

static void pv_push(PartVec *pv, StrPart part) {
    if (pv->count >= pv->cap) {
        size_t new_cap = pv->cap == 0 ? 4 : pv->cap * 2;
        pv->items = (StrPart *)fl_realloc(pv->items, new_cap * sizeof(StrPart));
        pv->cap = new_cap;
    }
    pv->items[pv->count++] = part;
}

static void pv_free(PartVec *pv) {
    for (size_t i = 0; i < pv->count; i++) {
        if (pv->items[i].is_expr) {
            free_expr(pv->items[i].expr);
        } else {
            free(pv->items[i].text);
        }
    }
    free(pv->items);
}

static bool skip_nested_string(const char *s, size_t *pos, size_t end, bool multiline) {
    size_t i = *pos;
    int depth = 0;
    while (i < end) {
        char c = s[i];
        if (depth == 0) {
            if (c == '\\') { i += 2; continue; }
            if (c == '{') {
                if (i + 1 < end && s[i + 1] == '{') { i += 2; continue; }
                depth = 1; i++; continue;
            }
            if (c == '}') {
                if (i + 1 < end && s[i + 1] == '}') { i += 2; continue; }
                i++; continue;
            }
            if (multiline) {
                if (i + 2 < end && c == '"' && s[i + 1] == '"' && s[i + 2] == '"') {
                    *pos = i + 3;
                    return true;
                }
                i++; continue;
            }
            if (c == '"') { *pos = i + 1; return true; }
            i++;
        } else {
            if (c == '"') {
                bool inner_ml = (i + 2 < end && s[i + 1] == '"' && s[i + 2] == '"');
                i += inner_ml ? 3 : 1;
                if (!skip_nested_string(s, &i, end, inner_ml)) return false;
                continue;
            }
            if (c == '{') depth++;
            else if (c == '}') depth--;
            i++;
        }
    }
    return false;
}

static bool find_interp_end(const char *s, size_t expr_start, size_t end, size_t *out_close) {
    size_t i = expr_start;
    int depth = 1;
    while (i < end) {
        char c = s[i];
        if (c == '"') {
            bool inner_ml = (i + 2 < end && s[i + 1] == '"' && s[i + 2] == '"');
            i += inner_ml ? 3 : 1;
            if (!skip_nested_string(s, &i, end, inner_ml)) return false;
            continue;
        }
        if (c == '{') { depth++; i++; continue; }
        if (c == '}') {
            depth--;
            if (depth == 0) {
                *out_close = i;
                return true;
            }
            i++;
            continue;
        }
        i++;
    }
    return false;
}


static Expr *parse_string_expr(Parser *p, const Token *tok) {
    PartVec pv = {0};
    CharVec lit = {0};
    bool has_interp = false;
    bool ml = tok->is_multiline;
    size_t delim_len = ml ? 3 : 1;
    int line = tok->line;
    int col = tok->col + (int)delim_len;
    int lit_line = line;
    int lit_col = col;
    size_t i = delim_len;
    size_t end = tok->len - delim_len;

    while (i < end) {
        char c = tok->start[i];
        if (ml && (c == '\n' || c == '\r')) {
            if (lit.len == 0) { lit_line = line; lit_col = col; }
            cv_push(&lit, '\n');
            if (c == '\r' && i + 1 < end && tok->start[i + 1] == '\n') i += 2;
            else i++;
            line++; col = 1;
            continue;
        }
        if (c == '\\') {
            int esc_col = col;
            i++; col++;
            if (i >= end) {
                fl_error(p->file, line, esc_col, "Incomplete escape sequence in string literal");
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            char esc = tok->start[i];
            char decoded;
            switch (esc) {
            case 'n':  decoded = '\n'; break;
            case 't':  decoded = '\t'; break;
            case 'r':  decoded = '\r'; break;
            case '\\': decoded = '\\'; break;
            case '"':  decoded = '"';  break;
            default:
                fl_error(p->file, line, esc_col, "Unknown escape sequence '\\%c'", esc);
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            if (lit.len == 0) { lit_line = line; lit_col = esc_col; }
            cv_push(&lit, decoded);
            i++; col++;
            continue;
        }

        if (c == '{') {
            if (i + 1 < end && tok->start[i + 1] == '{') {
                if (lit.len == 0) { lit_line = line; lit_col = col; }
                cv_push(&lit, '{');
                i += 2; col += 2;
                continue;
            }
            if (lit.len > 0) {
                StrPart lp = {0};
                lp.is_expr = false;
                lp.text = fl_strdup_n(lit.data, lit.len);
                lp.len = lit.len;
                lp.line = lit_line;
                lp.col = lit_col;
                pv_push(&pv, lp);
                lit.len = 0;
            }
            int brace_line = line;
            int brace_col = col;
            size_t expr_start = i + 1;
            int expr_col = col + 1;
            size_t close_pos = 0;
            if (!find_interp_end(tok->start, expr_start, end, &close_pos)) {
                fl_error(p->file, brace_line, brace_col, "Unclosed '{' in string interpolation");
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            size_t expr_len = close_pos - expr_start;
            char *sub_src = fl_strdup_n(tok->start + expr_start, expr_len);
            TokenList sub_tokens = {0};
            if (!fl_lex_at(p->file, sub_src, brace_line, expr_col, &sub_tokens)) {
                free(sub_src);
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            if (sub_tokens.count == 0 || sub_tokens.items[0].kind == TOK_EOF) {
                fl_tokens_free(&sub_tokens);
                free(sub_src);
                fl_error(p->file, brace_line, brace_col, "Expected expression inside '{}' interpolation");
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            Parser sub = {0};
            sub.file = p->file;
            sub.tokens = &sub_tokens;
            sub.pos = 0;
            Expr *sub_expr = parse_expr(&sub);
            if (!sub_expr) {
                fl_tokens_free(&sub_tokens);
                free(sub_src);
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            if (!check(&sub, TOK_EOF)) {
                const Token *extra = peek(&sub);
                fl_error(p->file, extra->line, extra->col,
                         "Unexpected %s in string interpolation", fl_tok_name(extra->kind));
                free_expr(sub_expr);
                fl_tokens_free(&sub_tokens);
                free(sub_src);
                p->had_error = true;
                free(lit.data);
                pv_free(&pv);
                return NULL;
            }
            fl_tokens_free(&sub_tokens);
            free(sub_src);

            StrPart ep = {0};
            ep.is_expr = true;
            ep.expr = sub_expr;
            ep.line = brace_line;
            ep.col = expr_col;
            pv_push(&pv, ep);
            has_interp = true;
            for (size_t k = i; k <= close_pos; k++) {
                char kc = tok->start[k];
                if (kc == '\r' && k + 1 <= close_pos && tok->start[k + 1] == '\n') {
                    k++; line++; col = 1;
                } else if (kc == '\n' || kc == '\r') {
                    line++; col = 1;
                } else {
                    col++;
                }
            }
            i = close_pos + 1;
            continue;
        }

        if (c == '}') {
            if (i + 1 < end && tok->start[i + 1] == '}') {
                if (lit.len == 0) { lit_line = line; lit_col = col; }
                cv_push(&lit, '}');
                i += 2; col += 2;
                continue;
            }
            fl_error(p->file, line, col, "Unmatched '}' in string literal (use '}}' for a literal brace)");
            p->had_error = true;
            free(lit.data);
            pv_free(&pv);
            return NULL;
        }

        if (lit.len == 0) { lit_line = line; lit_col = col; }
        cv_push(&lit, c);
        i++; col++;
    }

    if (lit.len > 0 || pv.count == 0) {
        StrPart lp = {0};
        lp.is_expr = false;
        lp.text = lit.len > 0 ? fl_strdup_n(lit.data, lit.len) : fl_strdup_n("", 0);
        lp.len = lit.len;
        lp.line = lit_line;
        lp.col = lit_col;
        pv_push(&pv, lp);
    }
    free(lit.data);

    Expr *e = new_expr(p, EXPR_STRING, tok->line, tok->col);
    e->as.str.parts = pv.items;
    e->as.str.part_count = pv.count;
    e->as.str.has_interp = has_interp;
    return e;
}

/* ---- Expression Parsing ---- */

static bool parse_arg_list(Parser *p, Expr ***out_args, size_t *out_count) {
    Expr **args = NULL;
    size_t count = 0;
    size_t cap = 0;
    if (!check(p, TOK_RPAREN)) {
        for (;;) {
            Expr *arg = parse_expr(p);
            if (!arg) {
                for (size_t i = 0; i < count; i++) free_expr(args[i]);
                free(args);
                return false;
            }
            if (count >= cap) {
                cap = cap == 0 ? 4 : cap * 2;
                args = (Expr **)fl_realloc(args, cap * sizeof(Expr *));
            }
            args[count++] = arg;
            if (!match(p, TOK_COMMA)) break;
        }
    }
    if (!expect(p, TOK_RPAREN, "')' after argument list")) {
        for (size_t i = 0; i < count; i++) free_expr(args[i]);
        free(args);
        return false;
    }
    *out_args = args;
    *out_count = count;
    return true;
}

static bool parse_block(Parser *p, StmtList *out, unsigned int stop_flags);

static bool try_parse_generic_call(Parser *p, Type ***out_targs, size_t *out_count) {
    if (!check(p, TOK_LBRACKET)) return false;
    size_t saved_pos = p->pos;
    bool saved_err = p->had_error;
    bool saved_silent = p->silent;
    p->silent = true;

    advance(p); /* '[' */
    Type **targs = NULL;
    size_t count = 0, cap = 0;
    if (check(p, TOK_RBRACKET)) goto nope;
    for (;;) {
        Type *ta = parse_type(p);
        if (!ta) goto nope;
        /* Fixed array length expr inside generic type args must not swallow errors silently if invalid */
        if (count >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            targs = (Type **)fl_realloc(targs, cap * sizeof(Type *));
        }
        targs[count++] = ta;
        if (!match(p, TOK_COMMA)) break;
    }
    if (!match(p, TOK_RBRACKET)) goto nope;
    if (!check(p, TOK_LPAREN)) goto nope;

    p->silent = saved_silent;
    p->had_error = saved_err;
    *out_targs = targs;
    *out_count = count;
    return true;

nope:
    for (size_t i = 0; i < count; i++) fl_type_free(targs[i]);
    free(targs);
    p->pos = saved_pos;
    p->had_error = saved_err;
    p->silent = saved_silent;
    return false;
}

static bool parse_param_list(Parser *p, Param **out_params, size_t *out_count) {
    Param *params = NULL;
    size_t param_count = 0, param_cap = 0;
    if (!check(p, TOK_RPAREN)) {
        for (;;) {
            const Token *pname = expect(p, TOK_IDENT, "parameter name");
            if (!pname) goto fail;
            if (!expect(p, TOK_COLON, "':' after parameter name")) goto fail;
            Type *ptype = parse_type(p);
            if (!ptype) goto fail;
            if (param_count >= param_cap) {
                param_cap = param_cap == 0 ? 4 : param_cap * 2;
                params = (Param *)fl_realloc(params, param_cap * sizeof(Param));
            }
            params[param_count].name = fl_strdup_n(pname->start, pname->len);
            params[param_count].type = ptype;
            params[param_count].line = pname->line;
            params[param_count].col = pname->col;
            param_count++;
            if (!match(p, TOK_COMMA)) break;
        }
    }
    if (!expect(p, TOK_RPAREN, "')' after parameter list")) goto fail;
    *out_params = params;
    *out_count = param_count;
    return true;
fail:
    for (size_t i = 0; i < param_count; i++) {
        free(params[i].name);
        fl_type_free(params[i].type);
    }
    free(params);
    return false;
}

static int u16_hex4(const char *s, const char *end) {
    if (s + 4 > end) return -1;
    int v = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)s[i];
        int d = (c >= '0' && c <= '9') ? (c - '0')
              : (c >= 'a' && c <= 'f') ? (c - 'a' + 10)
              : (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;
        if (d < 0) return -1;
        v = (v << 4) | d;
    }
    return v;
}

static void u16_push(uint16_t **arr, size_t *count, size_t *cap, uint16_t u) {
    if (*count >= *cap) {
        *cap = *cap == 0 ? 16 : *cap * 2;
        *arr = (uint16_t *)fl_realloc(*arr, *cap * sizeof(uint16_t));
    }
    (*arr)[(*count)++] = u;
}

static Expr *parse_u16_string_expr(Parser *p, const Token *tok) {
    const char *s = tok->start + 2; /* skip u" */
    const char *end = tok->start + tok->len - 1; /* skip trailing " */
    uint16_t *units = NULL;
    size_t count = 0, cap = 0;

    while (s < end) {
        unsigned char c = (unsigned char)*s;
        if (c == '\\') {
            s++;
            if (s >= end) {
                free(units);
                fl_error(p->file, tok->line, tok->col, "Unterminated escape in UTF-16 string literal");
                p->had_error = true; return NULL;
            }
            char e = *s++;
            if (e == 'n') u16_push(&units, &count, &cap, '\n');
            else if (e == 'r') u16_push(&units, &count, &cap, '\r');
            else if (e == 't') u16_push(&units, &count, &cap, '\t');
            else if (e == '0') u16_push(&units, &count, &cap, 0);
            else if (e == '\\') u16_push(&units, &count, &cap, '\\');
            else if (e == '"') u16_push(&units, &count, &cap, '"');
            else if (e == 'u') {
                int hi = u16_hex4(s, end);
                if (hi < 0) {
                    free(units);
                    fl_error(p->file, tok->line, tok->col, "Invalid '\\uXXXX' escape in UTF-16 string literal");
                    p->had_error = true; return NULL;
                }
                s += 4;
                if (hi >= 0xD800 && hi <= 0xDBFF) {
                    if (s + 2 > end || s[0] != '\\' || s[1] != 'u') {
                        free(units);
                        fl_error(p->file, tok->line, tok->col, "Missing low surrogate after high '\\u' escape in UTF-16 string");
                        p->had_error = true; return NULL;
                    }
                    s += 2;
                    int lo = u16_hex4(s, end);
                    if (lo < 0xDC00 || lo > 0xDFFF) {
                        free(units);
                        fl_error(p->file, tok->line, tok->col, "Invalid low surrogate in UTF-16 string literal");
                        p->had_error = true; return NULL;
                    }
                    s += 4;
                    u16_push(&units, &count, &cap, (uint16_t)hi);
                    u16_push(&units, &count, &cap, (uint16_t)lo);
                } else if (hi >= 0xDC00 && hi <= 0xDFFF) {
                    free(units);
                    fl_error(p->file, tok->line, tok->col, "Unexpected lone low surrogate in UTF-16 string literal");
                    p->had_error = true; return NULL;
                } else {
                    u16_push(&units, &count, &cap, (uint16_t)hi);
                }
            } else {
                free(units);
                fl_error(p->file, tok->line, tok->col, "Unknown escape sequence '\\%c' in UTF-16 string literal", e);
                p->had_error = true; return NULL;
            }
        } else if (c < 0x80u) {
            u16_push(&units, &count, &cap, (uint16_t)c);
            s++;
        } else {
            uint32_t cp = 0;
            size_t need = 0;
            uint32_t min_cp = 0;
            if ((c & 0xE0u) == 0xC0u) { cp = c & 0x1Fu; need = 1; min_cp = 0x80u; }
            else if ((c & 0xF0u) == 0xE0u) { cp = c & 0x0Fu; need = 2; min_cp = 0x800u; }
            else if ((c & 0xF8u) == 0xF0u) { cp = c & 0x07u; need = 3; min_cp = 0x10000u; }
            else {
                free(units);
                fl_error(p->file, tok->line, tok->col, "Invalid UTF-8 byte in UTF-16 string literal");
                p->had_error = true; return NULL;
            }
            if (s + 1 + need > end) {
                free(units);
                fl_error(p->file, tok->line, tok->col, "Truncated UTF-8 sequence in UTF-16 string literal");
                p->had_error = true; return NULL;
            }
            for (size_t k = 1; k <= need; k++) {
                unsigned char cc = (unsigned char)s[k];
                if ((cc & 0xC0u) != 0x80u) {
                    free(units);
                    fl_error(p->file, tok->line, tok->col, "Invalid UTF-8 continuation byte in UTF-16 string literal");
                    p->had_error = true; return NULL;
                }
                cp = (cp << 6) | (cc & 0x3Fu);
            }
            s += 1 + need;
            if (cp < min_cp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
                free(units);
                fl_error(p->file, tok->line, tok->col, "Invalid Unicode code point in UTF-16 string literal");
                p->had_error = true; return NULL;
            }
            if (cp <= 0xFFFFu) {
                u16_push(&units, &count, &cap, (uint16_t)cp);
            } else {
                uint32_t v = cp - 0x10000u;
                u16_push(&units, &count, &cap, (uint16_t)(0xD800u + (v >> 10)));
                u16_push(&units, &count, &cap, (uint16_t)(0xDC00u + (v & 0x3FFu)));
            }
        }
    }

    Expr *e = new_expr(p, EXPR_U16_STRING, tok->line, tok->col);
    e->as.u16_str.units = units;
    e->as.u16_str.unit_count = count;
    return e;
}

static Expr *parse_primary(Parser *p) {
    const Token *t = peek(p);
    switch (t->kind) {
    case TOK_INT: {
        advance(p);
        Expr *e = new_expr(p, EXPR_INT, t->line, t->col);
        e->as.int_lit.val = t->int_val;
        e->as.int_lit.is_u64 = t->int_is_u64;
        e->as.int_lit.is_char = t->int_is_char;
        return e;
    }
    case TOK_KW_FN: {
        advance(p);
        if (!expect(p, TOK_LPAREN, "'(' after 'fn' in lambda expression")) return NULL;
        Param *params = NULL;
        size_t param_count = 0;
        if (!parse_param_list(p, &params, &param_count)) return NULL;
        Type *ret_type = fl_type_prim(TY_NONE);
        if (match(p, TOK_ARROW)) {
            fl_type_free(ret_type);
            ret_type = parse_type(p);
            if (!ret_type) {
                for (size_t i = 0; i < param_count; i++) { free(params[i].name); fl_type_free(params[i].type); }
                free(params);
                return NULL;
            }
        }
        Expr *e = new_expr(p, EXPR_LAMBDA, t->line, t->col);
        e->as.lambda.params = params;
        e->as.lambda.param_count = param_count;
        e->as.lambda.ret_type = ret_type;
        if (match(p, TOK_EQ)) {
            const Token *eq_tok = peek(p);
            if (ret_type->kind == TY_NONE) {
                fl_error(p->file, eq_tok->line, eq_tok->col,
                         "Short lambda form '= <expr>' requires a return type (-> type)");
                p->had_error = true;
                free_expr(e);
                return NULL;
            }
            Expr *body_expr = parse_expr(p);
            if (!body_expr) {
                free_expr(e);
                return NULL;
            }
            Stmt *ret = new_stmt(p, STMT_RETURN, body_expr->line, body_expr->col);
            ret->as.ret.value = body_expr;
            stmt_list_push(&e->as.lambda.body, ret);
        } else {
            if (!expect(p, TOK_NEWLINE, "newline or '=' after lambda header") ||
                !parse_block(p, &e->as.lambda.body, 0) ||
                !expect(p, TOK_KW_END, "'end' to close lambda body")) {
                free_expr(e);
                return NULL;
            }
        }
        return e;
    }
    case TOK_KW_ZONE: {
        advance(p);
        if (!expect(p, TOK_NEWLINE, "newline after 'zone'")) return NULL;
        Expr *e = new_expr(p, EXPR_ZONE, t->line, t->col);
        if (!parse_block(p, &e->as.zone_expr.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'zone' expression")) {
            free_expr(e);
            return NULL;
        }
        return e;
    }
    case TOK_KW_NULL: {
        advance(p);
        return new_expr(p, EXPR_NULL, t->line, t->col);
    }
    case TOK_FLOAT: {
        advance(p);
        Expr *e = new_expr(p, EXPR_FLOAT, t->line, t->col);
        e->as.float_val = t->float_val;
        return e;
    }
    case TOK_KW_TRUE: {
        advance(p);
        Expr *e = new_expr(p, EXPR_BOOL, t->line, t->col);
        e->as.bool_val = true;
        return e;
    }
    case TOK_KW_FALSE: {
        advance(p);
        Expr *e = new_expr(p, EXPR_BOOL, t->line, t->col);
        e->as.bool_val = false;
        return e;
    }
    case TOK_STRING: {
        advance(p);
        return parse_string_expr(p, t);
    }
    case TOK_U16_STRING: {
        advance(p);
        return parse_u16_string_expr(p, t);
    }
    case TOK_IDENT: {
        advance(p);
        char *name = fl_strdup_n(t->start, t->len);
        if (strcmp(name, "sizeof") == 0 && match(p, TOK_LPAREN)) {
            free(name);
            Type *tt = parse_type(p);
            if (!tt) return NULL;
            if (!expect(p, TOK_RPAREN, "')' after type in 'sizeof'")) {
                fl_type_free(tt);
                return NULL;
            }
            Expr *e = new_expr(p, EXPR_SIZEOF, t->line, t->col);
            e->as.sizeof_expr.target_type = tt;
            return e;
        }
        if (match(p, TOK_LPAREN)) {
            Expr **args = NULL;
            size_t arg_count = 0;
            if (!parse_arg_list(p, &args, &arg_count)) {
                free(name);
                return NULL;
            }
            Expr *e = new_expr(p, EXPR_CALL, t->line, t->col);
            e->as.call.name = name;
            e->as.call.args = args;
            e->as.call.arg_count = arg_count;
            return e;
        }
        {
            Type **targs = NULL;
            size_t tcount = 0;
            if (try_parse_generic_call(p, &targs, &tcount)) {
                advance(p); /* '(' */
                Expr **args = NULL;
                size_t arg_count = 0;
                if (!parse_arg_list(p, &args, &arg_count)) {
                    for (size_t i = 0; i < tcount; i++) fl_type_free(targs[i]);
                    free(targs);
                    free(name);
                    return NULL;
                }
                Expr *e = new_expr(p, EXPR_CALL, t->line, t->col);
                e->as.call.name = name;
                e->as.call.type_args = targs;
                e->as.call.type_arg_count = tcount;
                e->as.call.args = args;
                e->as.call.arg_count = arg_count;
                return e;
            }
        }
        Expr *e = new_expr(p, EXPR_IDENT, t->line, t->col);
        e->as.ident = name;
        return e;
    }
    case TOK_LBRACKET: {
        advance(p);
        Expr **items = NULL;
        size_t item_count = 0;
        size_t item_cap = 0;
        if (!check(p, TOK_RBRACKET)) {
            for (;;) {
                Expr *item = parse_expr(p);
                if (!item) {
                    for (size_t i = 0; i < item_count; i++) free_expr(items[i]);
                    free(items);
                    return NULL;
                }
                if (item_count >= item_cap) {
                    item_cap = item_cap == 0 ? 4 : item_cap * 2;
                    items = (Expr **)fl_realloc(items, item_cap * sizeof(Expr *));
                }
                items[item_count++] = item;
                if (!match(p, TOK_COMMA)) break;
            }
        }
        if (!expect(p, TOK_RBRACKET, "']' to close list literal")) {
            for (size_t i = 0; i < item_count; i++) free_expr(items[i]);
            free(items);
            return NULL;
        }
        Expr *e = new_expr(p, EXPR_LIST, t->line, t->col);
        e->as.list.items = items;
        e->as.list.item_count = item_count;
        return e;
    }
    case TOK_LPAREN: {
        advance(p);
        Expr *first = parse_expr(p);
        if (!first) return NULL;
        if (match(p, TOK_COMMA)) {
            Expr **items = (Expr **)fl_calloc(4, sizeof(Expr *));
            size_t count = 1, cap = 4;
            items[0] = first;
            for (;;) {
                Expr *item = parse_expr(p);
                if (!item) {
                    for (size_t i = 0; i < count; i++) free_expr(items[i]);
                    free(items);
                    return NULL;
                }
                if (count >= cap) {
                    cap *= 2;
                    items = (Expr **)fl_realloc(items, cap * sizeof(Expr *));
                }
                items[count++] = item;
                if (!match(p, TOK_COMMA)) break;
            }
            if (!expect(p, TOK_RPAREN, "')' to close tuple literal")) {
                for (size_t i = 0; i < count; i++) free_expr(items[i]);
                free(items);
                return NULL;
            }
            if (count > 8) {
                fl_error(p->file, t->line, t->col, "Tuple literal supports at most 8 elements, got %lu", (unsigned long)count);
                for (size_t i = 0; i < count; i++) free_expr(items[i]);
                free(items);
                p->had_error = true;
                return NULL;
            }
            Expr *e = new_expr(p, EXPR_TUPLE, t->line, t->col);
            e->as.tuple.items = items;
            e->as.tuple.item_count = count;
            return e;
        }
        if (!expect(p, TOK_RPAREN, "')'")) {
            free_expr(first);
            return NULL;
        }
        return first;
    }
    default:
        fl_error(p->file, t->line, t->col, "Expected expression, got %s", fl_tok_name(t->kind));
        p->had_error = true;
        return NULL;
    }
}

static Expr *parse_postfix(Parser *p) {
    Expr *e = parse_primary(p);
    if (!e) return NULL;
    for (;;) {
        if (check(p, TOK_LBRACKET)) {
            const Token *lb = advance(p);
            Expr *idx = parse_expr(p);
            if (!idx) {
                free_expr(e);
                return NULL;
            }
            if (!expect(p, TOK_RBRACKET, "']' after index expression")) {
                free_expr(e);
                free_expr(idx);
                return NULL;
            }
            Expr *node = new_expr(p, EXPR_INDEX, lb->line, lb->col);
            node->as.index.target = e;
            node->as.index.index = idx;
            e = node;
        } else if (check(p, TOK_LPAREN)) {
            const Token *lp = advance(p);
            Expr **args = NULL;
            size_t arg_count = 0;
            if (!parse_arg_list(p, &args, &arg_count)) {
                free_expr(e);
                return NULL;
            }
            Expr *node = new_expr(p, EXPR_CALL_EXPR, lp->line, lp->col);
            node->as.call_expr.callee = e;
            node->as.call_expr.args = args;
            node->as.call_expr.arg_count = arg_count;
            e = node;
        } else if (check(p, TOK_DOT)) {
            const Token *dot = advance(p);
            if (check(p, TOK_INT) && !peek(p)->int_is_char && !peek(p)->int_is_u64 &&
                !(peek(p)->len >= 2 && peek(p)->start[0] == '0' &&
                  (peek(p)->start[1] == 'x' || peek(p)->start[1] == 'X' ||
                   peek(p)->start[1] == 'b' || peek(p)->start[1] == 'B'))) {
                const Token *it = advance(p);
                char buf[32];
                snprintf(buf, sizeof(buf), "%lu", (unsigned long)it->int_val);
                Expr *node = new_expr(p, EXPR_FIELD, dot->line, dot->col);
                node->as.field.target = e;
                node->as.field.field = fl_strdup_n(buf, strlen(buf));
                e = node;
            } else {
                const Token *id = expect(p, TOK_IDENT, "field, tuple index, or method name after '.'");
                if (!id) {
                    free_expr(e);
                    return NULL;
                }
                char *member = fl_strdup_n(id->start, id->len);
                if (match(p, TOK_LPAREN)) {
                    Expr **args = NULL;
                    size_t arg_count = 0;
                    if (!parse_arg_list(p, &args, &arg_count)) {
                        free(member);
                        free_expr(e);
                        return NULL;
                    }
                    Expr *node = new_expr(p, EXPR_METHOD_CALL, dot->line, dot->col);
                    node->as.mcall.target = e;
                    node->as.mcall.method = member;
                    node->as.mcall.args = args;
                    node->as.mcall.arg_count = arg_count;
                    e = node;
                } else {
                    Expr *node = new_expr(p, EXPR_FIELD, dot->line, dot->col);
                    node->as.field.target = e;
                    node->as.field.field = member;
                    e = node;
                }
            }
        } else {
            break;
        }
    }
    return e;
}

static Expr *parse_unary_num(Parser *p) {
    if (check(p, TOK_MINUS) || check(p, TOK_TILDE) || check(p, TOK_STAR)) {
        const Token *op = advance(p);
        Expr *operand = parse_unary_num(p);
        if (!operand) return NULL;
        Expr *e = new_expr(p, EXPR_UNARY, op->line, op->col);
        e->as.unary.op = op->kind;
        e->as.unary.operand = operand;
        return e;
    }
    return parse_postfix(p);
}

static Expr *parse_cast(Parser *p) {
    Expr *e = parse_unary_num(p);
    if (!e) return NULL;
    while (check(p, TOK_KW_AS)) {
        const Token *as_tok = advance(p);
        Type *target = parse_type(p);
        if (!target) { free_expr(e); return NULL; }
        Expr *node = new_expr(p, EXPR_CAST, as_tok->line, as_tok->col);
        node->as.cast.expr = e;
        node->as.cast.target_type = target;
        e = node;
    }
    return e;
}

static Expr *parse_mul(Parser *p) {
    Expr *left = parse_cast(p);
    if (!left) return NULL;
    while (check(p, TOK_STAR) || check(p, TOK_SLASH) || check(p, TOK_PERCENT)) {
        const Token *op = advance(p);
        Expr *right = parse_cast(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_add(Parser *p) {
    Expr *left = parse_mul(p);
    if (!left) return NULL;
    while (check(p, TOK_PLUS) || check(p, TOK_MINUS)) {
        const Token *op = advance(p);
        Expr *right = parse_mul(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_shift(Parser *p) {
    Expr *left = parse_add(p);
    if (!left) return NULL;
    while (check(p, TOK_SHL) || check(p, TOK_SHR)) {
        const Token *op = advance(p);
        Expr *right = parse_add(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_bitand(Parser *p) {
    Expr *left = parse_shift(p);
    if (!left) return NULL;
    while (check(p, TOK_AMP)) {
        const Token *op = advance(p);
        Expr *right = parse_shift(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_bitxor(Parser *p) {
    Expr *left = parse_bitand(p);
    if (!left) return NULL;
    while (check(p, TOK_CARET)) {
        const Token *op = advance(p);
        Expr *right = parse_bitand(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_bitor(Parser *p) {
    Expr *left = parse_bitxor(p);
    if (!left) return NULL;
    while (check(p, TOK_PIPE)) {
        const Token *op = advance(p);
        Expr *right = parse_bitxor(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = op->kind;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_cmp(Parser *p) {
    Expr *left = parse_bitor(p);
    if (!left) return NULL;
    while (check(p, TOK_EQEQ) || check(p, TOK_NEQ) ||
           check(p, TOK_LT) || check(p, TOK_LE) ||
           check(p, TOK_GT) || check(p, TOK_GE) ||
           tok_is_ident_kw(peek(p), "is")) {
        if (tok_is_ident_kw(peek(p), "is")) {
            const Token *op = advance(p);
            Type *tt = parse_type(p);
            if (!tt) { free_expr(left); return NULL; }
            Expr *ise = new_expr(p, EXPR_IS, op->line, op->col);
            ise->as.is_expr.expr = left;
            ise->as.is_expr.target_type = tt;
            left = ise;
        } else {
            const Token *op = advance(p);
            Expr *right = parse_bitor(p);
            if (!right) { free_expr(left); return NULL; }
            Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
            bin->as.binary.op = op->kind;
            bin->as.binary.left = left;
            bin->as.binary.right = right;
            left = bin;
        }
    }
    return left;
}

static Expr *parse_not(Parser *p) {
    if (check(p, TOK_KW_NOT)) {
        const Token *op = advance(p);
        Expr *operand = parse_not(p);
        if (!operand) return NULL;
        Expr *e = new_expr(p, EXPR_UNARY, op->line, op->col);
        e->as.unary.op = TOK_KW_NOT;
        e->as.unary.operand = operand;
        return e;
    }
    return parse_cmp(p);
}

static Expr *parse_and(Parser *p) {
    Expr *left = parse_not(p);
    if (!left) return NULL;
    while (check(p, TOK_KW_AND)) {
        const Token *op = advance(p);
        Expr *right = parse_not(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = TOK_KW_AND;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

static Expr *parse_expr(Parser *p) {
    Expr *left = parse_and(p);
    if (!left) return NULL;
    while (check(p, TOK_KW_OR)) {
        const Token *op = advance(p);
        Expr *right = parse_and(p);
        if (!right) { free_expr(left); return NULL; }
        Expr *bin = new_expr(p, EXPR_BINARY, op->line, op->col);
        bin->as.binary.op = TOK_KW_OR;
        bin->as.binary.left = left;
        bin->as.binary.right = right;
        left = bin;
    }
    return left;
}

/* ---- Statement Parsing ---- */

static Stmt *parse_simple_stmt(Parser *p, bool allow_short_if);
static bool parse_block(Parser *p, StmtList *out, unsigned int stop_flags);

static Stmt *parse_if_stmt(Parser *p, bool allow_block) {
    const Token *if_tok = advance(p);
    Expr *cond = parse_expr(p);
    if (!cond) return NULL;

    if (match(p, TOK_ARROW)) {
        Stmt *inline_stmt = parse_simple_stmt(p, true);
        if (!inline_stmt) {
            free_expr(cond);
            return NULL;
        }
        Stmt *s = new_stmt(p, STMT_IF, if_tok->line, if_tok->col);
        s->as.if_stmt.branches = (IfBranch *)fl_calloc(1, sizeof(IfBranch));
        s->as.if_stmt.branch_count = 1;
        s->as.if_stmt.branches[0].cond = cond;
        s->as.if_stmt.branches[0].line = if_tok->line;
        s->as.if_stmt.branches[0].col = if_tok->col;
        stmt_list_push(&s->as.if_stmt.branches[0].body, inline_stmt);
        s->as.if_stmt.has_else = false;
        return s;
    }

    if (!allow_block) {
        const Token *t = peek(p);
        fl_error(p->file, t->line, t->col, "Expected '->' for inline 'if' statement");
        p->had_error = true;
        free_expr(cond);
        return NULL;
    }

    if (!expect(p, TOK_NEWLINE, "newline or '->' after 'if' condition")) {
        free_expr(cond);
        return NULL;
    }

    Stmt *s = new_stmt(p, STMT_IF, if_tok->line, if_tok->col);
    s->as.if_stmt.branches = (IfBranch *)fl_calloc(1, sizeof(IfBranch));
    s->as.if_stmt.branch_count = 1;
    s->as.if_stmt.branches[0].cond = cond;
    s->as.if_stmt.branches[0].line = if_tok->line;
    s->as.if_stmt.branches[0].col = if_tok->col;

    if (!parse_block(p, &s->as.if_stmt.branches[0].body, STOP_ELSE)) {
        free_stmt(s);
        return NULL;
    }

    while (check(p, TOK_KW_ELSE)) {
        advance(p);
        if (check(p, TOK_KW_IF)) {
            const Token *elif_tok = advance(p);
            Expr *elif_cond = parse_expr(p);
            if (!elif_cond) {
                free_stmt(s);
                return NULL;
            }
            if (!expect(p, TOK_NEWLINE, "newline after 'else if' condition")) {
                free_expr(elif_cond);
                free_stmt(s);
                return NULL;
            }
            size_t idx = s->as.if_stmt.branch_count++;
            s->as.if_stmt.branches = (IfBranch *)fl_realloc(
                s->as.if_stmt.branches, s->as.if_stmt.branch_count * sizeof(IfBranch));
            memset(&s->as.if_stmt.branches[idx], 0, sizeof(IfBranch));
            s->as.if_stmt.branches[idx].cond = elif_cond;
            s->as.if_stmt.branches[idx].line = elif_tok->line;
            s->as.if_stmt.branches[idx].col = elif_tok->col;
            if (!parse_block(p, &s->as.if_stmt.branches[idx].body, STOP_ELSE)) {
                free_stmt(s);
                return NULL;
            }
        } else {
            if (!expect(p, TOK_NEWLINE, "newline or 'if' after 'else'")) {
                free_stmt(s);
                return NULL;
            }
            s->as.if_stmt.has_else = true;
            if (!parse_block(p, &s->as.if_stmt.else_body, 0)) {
                free_stmt(s);
                return NULL;
            }
            break;
        }
    }

    if (!expect(p, TOK_KW_END, "'end' to close 'if' block")) {
        free_stmt(s);
        return NULL;
    }
    return s;
}

static TokKind compound_to_bin(TokKind k) {
    switch (k) {
    case TOK_PLUSEQ:    return TOK_PLUS;
    case TOK_MINUSEQ:   return TOK_MINUS;
    case TOK_STAREQ:    return TOK_STAR;
    case TOK_SLASHEQ:   return TOK_SLASH;
    case TOK_PERCENTEQ: return TOK_PERCENT;
    case TOK_AMPEQ:     return TOK_AMP;
    case TOK_PIPEEQ:    return TOK_PIPE;
    case TOK_CARETEQ:   return TOK_CARET;
    case TOK_SHLEQ:     return TOK_SHL;
    case TOK_SHREQ:     return TOK_SHR;
    default:            return TOK_EOF;
    }
}

static Stmt *parse_simple_stmt(Parser *p, bool allow_short_if) {
    const Token *t = peek(p);

    if (t->kind == TOK_SEMI) {
        fl_error(p->file, t->line, t->col, "Unexpected ';' (Foolish does not use semicolons)");
        p->had_error = true;
        return NULL;
    }

    if (t->kind == TOK_KW_DEFER) {
        advance(p);
        const Token *dt = peek(p);
        if (dt->kind == TOK_KW_RETURN || dt->kind == TOK_KW_BREAK ||
            dt->kind == TOK_KW_CONTINUE || dt->kind == TOK_KW_GOTO ||
            dt->kind == TOK_KW_STOP || dt->kind == TOK_KW_THROW ||
            dt->kind == TOK_KW_DEFER || dt->kind == TOK_KW_ASK ||
            dt->kind == TOK_KW_KEEP) {
            fl_error(p->file, dt->line, dt->col, "%s is not allowed inside 'defer'", fl_tok_name(dt->kind));
            p->had_error = true;
            return NULL;
        }
        Stmt *inner = parse_simple_stmt(p, true);
        if (!inner) return NULL;
        Stmt *s = new_stmt(p, STMT_DEFER, t->line, t->col);
        s->as.defer_stmt.stmt = inner;
        return s;
    }

    if (t->kind == TOK_KW_ASM) {
        advance(p);
        if (match(p, TOK_LPAREN)) {
            char *instr = parse_plain_string(p, "asm template string after 'asm('");
            if (!instr) return NULL;
            AsmOperand *ops = NULL;
            size_t op_count = 0, op_cap = 0;
            char **clobbers = NULL;
            size_t cl_count = 0, cl_cap = 0;
            while (match(p, TOK_COMMA)) {
                const Token *kt = peek(p);
                char *kw = NULL;
                if (kt->kind == TOK_KW_IN) {
                    advance(p);
                    kw = fl_strdup_n("in", 2);
                } else {
                    kt = expect(p, TOK_IDENT, "out, inout, in, or clobber in asm(...)");
                    if (!kt) goto asm_fail;
                    kw = fl_strdup_n(kt->start, kt->len);
                }
                if (!expect(p, TOK_LPAREN, "'(' after asm operand specifier")) { free(kw); goto asm_fail; }
                if (strcmp(kw, "clobber") == 0) {
                    char *cl = parse_plain_string(p, "clobber string");
                    free(kw);
                    if (!cl) goto asm_fail;
                    if (!expect(p, TOK_RPAREN, "')' after clobber string")) { free(cl); goto asm_fail; }
                    if (cl_count >= cl_cap) {
                        cl_cap = cl_cap == 0 ? 4 : cl_cap * 2;
                        clobbers = (char **)fl_realloc(clobbers, cl_cap * sizeof(char *));
                    }
                    clobbers[cl_count++] = cl;
                } else if (strcmp(kw, "out") == 0 || strcmp(kw, "inout") == 0 || strcmp(kw, "in") == 0) {
                    AsmOpKind okind = (kw[0] == 'o') ? ASM_OP_OUT : (kw[2] == 'o' ? ASM_OP_INOUT : ASM_OP_IN);
                    free(kw);
                    char *con = parse_plain_string(p, "constraint string in asm operand");
                    if (!con) goto asm_fail;
                    if (!expect(p, TOK_COMMA, "',' after constraint string")) { free(con); goto asm_fail; }
                    Expr *ex = parse_expr(p);
                    if (!ex) { free(con); goto asm_fail; }
                    if (!expect(p, TOK_RPAREN, "')' after asm operand")) { free(con); free_expr(ex); goto asm_fail; }
                    if (op_count >= op_cap) {
                        op_cap = op_cap == 0 ? 4 : op_cap * 2;
                        ops = (AsmOperand *)fl_realloc(ops, op_cap * sizeof(AsmOperand));
                    }
                    ops[op_count].kind = okind;
                    ops[op_count].constraint = con;
                    ops[op_count].expr = ex;
                    op_count++;
                } else {
                    fl_error(p->file, kt->line, kt->col, "Unknown asm specifier '%s' (expected out, inout, in, or clobber)", kw);
                    free(kw); p->had_error = true; goto asm_fail;
                }
            }
            if (!expect(p, TOK_RPAREN, "')' to close asm(...)")) goto asm_fail;
            Stmt *s = new_stmt(p, STMT_ASM, t->line, t->col);
            s->as.asm_stmt.instr = instr;
            s->as.asm_stmt.operands = ops;
            s->as.asm_stmt.operand_count = op_count;
            s->as.asm_stmt.clobbers = clobbers;
            s->as.asm_stmt.clobber_count = cl_count;
            s->as.asm_stmt.extended = true;
            return s;
        asm_fail:
            free(instr);
            for (size_t i = 0; i < op_count; i++) { free(ops[i].constraint); free_expr(ops[i].expr); }
            free(ops);
            for (size_t i = 0; i < cl_count; i++) free(clobbers[i]);
            free(clobbers);
            return NULL;
        }
        const Token *at = expect(p, TOK_STRING, "string instruction after 'asm'");
        if (!at) return NULL;
        Expr *ae = parse_string_expr(p, at);
        if (!ae) return NULL;
        if (ae->as.str.has_interp) {
            fl_error(p->file, at->line, at->col, "Inline asm string cannot contain interpolation");
            free_expr(ae);
            p->had_error = true;
            return NULL;
        }
        char *instr = fl_strdup_n(ae->as.str.parts[0].text, ae->as.str.parts[0].len);
        free_expr(ae);
        Stmt *s = new_stmt(p, STMT_ASM, t->line, t->col);
        s->as.asm_stmt.instr = instr;
        return s;
    }

    if (t->kind == TOK_KW_KEEP) {
        advance(p);
        Expr *val = parse_expr(p);
        if (!val) return NULL;
        Stmt *s = new_stmt(p, STMT_KEEP, t->line, t->col);
        s->as.keep_stmt.value = val;
        return s;
    }

    if (t->kind == TOK_KW_ASSERT) {
        advance(p);
        Expr *cond = parse_expr(p);
        if (!cond) return NULL;
        Expr *msg = NULL;
        if (match(p, TOK_COMMA)) {
            msg = parse_expr(p);
            if (!msg) { free_expr(cond); return NULL; }
        }
        Stmt *s = new_stmt(p, STMT_ASSERT, t->line, t->col);
        s->as.assert_stmt.cond = cond;
        s->as.assert_stmt.msg = msg;
        return s;
    }

    if (tok_is_ident_kw(t, "static_assert")) {
        advance(p);
        Expr *cond = parse_expr(p);
        if (!cond) return NULL;
        char *msg = NULL;
        if (match(p, TOK_COMMA)) {
            msg = parse_plain_string(p, "message string in 'static_assert'");
            if (!msg) { free_expr(cond); return NULL; }
        }
        Stmt *s = new_stmt(p, STMT_STATIC_ASSERT, t->line, t->col);
        s->as.static_assert_stmt.cond = cond;
        s->as.static_assert_stmt.msg = msg;
        return s;
    }

    if (t->kind == TOK_KW_SHOW) {
        advance(p);
        Expr *val = parse_expr(p);
        if (!val) return NULL;
        Stmt *s = new_stmt(p, STMT_SHOW, t->line, t->col);
        s->as.show.value = val;
        return s;
    }

    if (t->kind == TOK_KW_ASK) {
        advance(p);
        const Token *id = expect(p, TOK_IDENT, "variable name after 'ask'");
        if (!id) return NULL;
        Stmt *s = new_stmt(p, STMT_ASK, t->line, t->col);
        s->as.ask.name = fl_strdup_n(id->start, id->len);
        return s;
    }

    if (t->kind == TOK_KW_GOTO) {
        advance(p);
        const Token *id = expect(p, TOK_IDENT, "label name after 'goto'");
        if (!id) return NULL;
        Stmt *s = new_stmt(p, STMT_GOTO, t->line, t->col);
        s->as.goto_stmt.name = fl_strdup_n(id->start, id->len);
        return s;
    }

    if (t->kind == TOK_KW_STOP) {
        advance(p);
        return new_stmt(p, STMT_STOP, t->line, t->col);
    }

    if (t->kind == TOK_KW_BREAK) {
        advance(p);
        return new_stmt(p, STMT_BREAK, t->line, t->col);
    }

    if (t->kind == TOK_KW_CONTINUE) {
        advance(p);
        return new_stmt(p, STMT_CONTINUE, t->line, t->col);
    }

    if (t->kind == TOK_KW_THROW) {
        advance(p);
        Expr *val = parse_expr(p);
        if (!val) return NULL;
        Stmt *s = new_stmt(p, STMT_THROW, t->line, t->col);
        s->as.throw_stmt.value = val;
        return s;
    }

    if (t->kind == TOK_KW_RETURN) {
        advance(p);
        Stmt *s = new_stmt(p, STMT_RETURN, t->line, t->col);
        if (!check(p, TOK_NEWLINE) && !check(p, TOK_EOF)) {
            Expr *val = parse_expr(p);
            if (!val) {
                free_stmt(s);
                return NULL;
            }
            s->as.ret.value = val;
        }
        return s;
    }

    if (t->kind == TOK_KW_IF && allow_short_if) {
        return parse_if_stmt(p, false);
    }

    if (t->kind == TOK_IDENT) {
        const Token *next = peek_n(p, 1);
        if (next->kind == TOK_COMMA) {
            char **names = NULL;
            int *nlines = NULL, *ncols = NULL;
            size_t count = 0, cap = 0;
            for (;;) {
                const Token *nt = expect(p, TOK_IDENT, "variable name or '_' in tuple unpack");
                if (!nt) {
                    for (size_t i = 0; i < count; i++) free(names[i]);
                    free(names); free(nlines); free(ncols);
                    return NULL;
                }
                if (count >= cap) {
                    cap = cap == 0 ? 4 : cap * 2;
                    names = (char **)fl_realloc(names, cap * sizeof(char *));
                    nlines = (int *)fl_realloc(nlines, cap * sizeof(int));
                    ncols = (int *)fl_realloc(ncols, cap * sizeof(int));
                }
                names[count] = fl_strdup_n(nt->start, nt->len);
                nlines[count] = nt->line;
                ncols[count] = nt->col;
                count++;
                if (!match(p, TOK_COMMA)) break;
            }
            if (count < 2 || count > 8) {
                fl_error(p->file, t->line, t->col, "Tuple unpack must have between 2 and 8 targets, got %lu", (unsigned long)count);
                for (size_t i = 0; i < count; i++) free(names[i]);
                free(names); free(nlines); free(ncols);
                p->had_error = true;
                return NULL;
            }
            if (!expect(p, TOK_EQ, "'=' in tuple unpack assignment")) {
                for (size_t i = 0; i < count; i++) free(names[i]);
                free(names); free(nlines); free(ncols);
                return NULL;
            }
            Expr *val = parse_expr(p);
            if (!val) {
                for (size_t i = 0; i < count; i++) free(names[i]);
                free(names); free(nlines); free(ncols);
                return NULL;
            }
            Stmt *s = new_stmt(p, STMT_TUPLE_UNPACK, t->line, t->col);
            s->as.unpack.names = names;
            s->as.unpack.name_lines = nlines;
            s->as.unpack.name_cols = ncols;
            s->as.unpack.name_count = count;
            s->as.unpack.value = val;
            return s;
        }
        if (next->kind == TOK_COLON) {
            advance(p); /* name */
            advance(p); /* ':' */
            Type *dt = parse_type(p);
            if (!dt) return NULL;
            Expr *init = NULL;
            if (match(p, TOK_EQ)) {
                init = parse_expr(p);
                if (!init) {
                    fl_type_free(dt);
                    return NULL;
                }
            }
            Stmt *s = new_stmt(p, STMT_VAR_DECL, t->line, t->col);
            s->as.var_decl.name = fl_strdup_n(t->start, t->len);
            s->as.var_decl.ann_type = dt;
            s->as.var_decl.init = init;
            return s;
        }
        if (next->kind == TOK_EQ) {
            advance(p); /* name */
            advance(p); /* '=' */
            Expr *val = parse_expr(p);
            if (!val) return NULL;
            Stmt *s = new_stmt(p, STMT_ASSIGN, t->line, t->col);
            s->as.assign.name = fl_strdup_n(t->start, t->len);
            s->as.assign.value = val;
            return s;
        }

        if (compound_to_bin(next->kind) != TOK_EOF) {
            TokKind cop = compound_to_bin(next->kind);
            advance(p); /* name */
            advance(p); /* op= */
            Expr *val = parse_expr(p);
            if (!val) return NULL;
            Expr *tgt = new_expr(p, EXPR_IDENT, t->line, t->col);
            tgt->as.ident = fl_strdup_n(t->start, t->len);
            Stmt *s = new_stmt(p, STMT_COMPOUND_ASSIGN, next->line, next->col);
            s->as.compound.target = tgt;
            s->as.compound.op = cop;
            s->as.compound.value = val;
            return s;
        }

        Expr *lhs = parse_postfix(p);
        if (!lhs) return NULL;

        if (compound_to_bin(peek(p)->kind) != TOK_EOF) {
            const Token *ot = advance(p);
            if (lhs->kind != EXPR_FIELD && lhs->kind != EXPR_INDEX) {
                fl_error(p->file, lhs->line, lhs->col, "Invalid compound assignment target");
                p->had_error = true;
                free_expr(lhs);
                return NULL;
            }
            Expr *val = parse_expr(p);
            if (!val) {
                free_expr(lhs);
                return NULL;
            }
            Stmt *s = new_stmt(p, STMT_COMPOUND_ASSIGN, ot->line, ot->col);
            s->as.compound.target = lhs;
            s->as.compound.op = compound_to_bin(ot->kind);
            s->as.compound.value = val;
            return s;
        }

        if (match(p, TOK_EQ)) {
            if (lhs->kind != EXPR_FIELD && lhs->kind != EXPR_INDEX) {
                fl_error(p->file, lhs->line, lhs->col, "Invalid assignment target");
                p->had_error = true;
                free_expr(lhs);
                return NULL;
            }
            Expr *val = parse_expr(p);
            if (!val) {
                free_expr(lhs);
                return NULL;
            }
            Stmt *s = new_stmt(p, STMT_LVALUE_ASSIGN, t->line, t->col);
            s->as.lvalue_assign.target = lhs;
            s->as.lvalue_assign.value = val;
            return s;
        }

        if (lhs->kind != EXPR_CALL && lhs->kind != EXPR_METHOD_CALL && lhs->kind != EXPR_CALL_EXPR) {
            fl_error(p->file, lhs->line, lhs->col,
                     "Expected statement (assignment, declaration, or call)");
            p->had_error = true;
            free_expr(lhs);
            return NULL;
        }
        Stmt *s = new_stmt(p, STMT_EXPR, t->line, t->col);
        s->as.expr_stmt.expr = lhs;
        return s;
    }

    if (t->kind == TOK_STAR || t->kind == TOK_LPAREN) {
        Expr *lhs = (t->kind == TOK_STAR) ? parse_unary_num(p) : parse_postfix(p);
        if (!lhs) return NULL;
        bool is_lval = (lhs->kind == EXPR_FIELD || lhs->kind == EXPR_INDEX ||
                        (lhs->kind == EXPR_UNARY && lhs->as.unary.op == TOK_STAR));
        if (compound_to_bin(peek(p)->kind) != TOK_EOF) {
            const Token *ot = advance(p);
            if (!is_lval) {
                fl_error(p->file, lhs->line, lhs->col, "Invalid compound assignment target");
                p->had_error = true; free_expr(lhs); return NULL;
            }
            Expr *val = parse_expr(p);
            if (!val) { free_expr(lhs); return NULL; }
            Stmt *s = new_stmt(p, STMT_COMPOUND_ASSIGN, ot->line, ot->col);
            s->as.compound.target = lhs;
            s->as.compound.op = compound_to_bin(ot->kind);
            s->as.compound.value = val;
            return s;
        }
        if (match(p, TOK_EQ)) {
            if (!is_lval) {
                fl_error(p->file, lhs->line, lhs->col, "Invalid assignment target");
                p->had_error = true; free_expr(lhs); return NULL;
            }
            Expr *val = parse_expr(p);
            if (!val) { free_expr(lhs); return NULL; }
            Stmt *s = new_stmt(p, STMT_LVALUE_ASSIGN, t->line, t->col);
            s->as.lvalue_assign.target = lhs;
            s->as.lvalue_assign.value = val;
            return s;
        }
        if (lhs->kind == EXPR_CALL || lhs->kind == EXPR_METHOD_CALL || lhs->kind == EXPR_CALL_EXPR) {
            Stmt *s = new_stmt(p, STMT_EXPR, t->line, t->col);
            s->as.expr_stmt.expr = lhs;
            return s;
        }
        fl_error(p->file, lhs->line, lhs->col, "Expected statement (assignment, declaration, or call)");
        p->had_error = true;
        free_expr(lhs);
        return NULL;
    }

    fl_error(p->file, t->line, t->col, "Unexpected %s where a statement was expected", fl_tok_name(t->kind));
    p->had_error = true;
    return NULL;
}

static Stmt *parse_match_stmt(Parser *p) {
    const Token *mt = advance(p); /* consume 'match' */
    Expr *subject = parse_expr(p);
    if (!subject) return NULL;
    if (!expect(p, TOK_NEWLINE, "newline after 'match' subject")) {
        free_expr(subject);
        return NULL;
    }

    Stmt *s = new_stmt(p, STMT_MATCH, mt->line, mt->col);
    s->as.match_stmt.subject = subject;

    size_t cap = 0;
    skip_newlines(p);
    while (check(p, TOK_KW_CASE)) {
        const Token *ct = advance(p);
        Expr *pat = parse_expr(p);
        if (!pat) {
            free_stmt(s);
            return NULL;
        }
        if (s->as.match_stmt.case_count >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            s->as.match_stmt.cases = (MatchCase *)fl_realloc(
                s->as.match_stmt.cases, cap * sizeof(MatchCase));
        }
        MatchCase *mc = &s->as.match_stmt.cases[s->as.match_stmt.case_count++];
        memset(mc, 0, sizeof(MatchCase));
        mc->pattern = pat;
        mc->line = ct->line;
        mc->col = ct->col;

        if (match(p, TOK_ARROW)) {
            Stmt *inline_stmt = parse_simple_stmt(p, true);
            if (!inline_stmt) {
                free_stmt(s);
                return NULL;
            }
            stmt_list_push(&mc->body, inline_stmt);
            if (!expect_stmt_end(p)) {
                free_stmt(s);
                return NULL;
            }
        } else {
            if (!expect(p, TOK_NEWLINE, "newline or '->' after 'case' pattern")) {
                free_stmt(s);
                return NULL;
            }
            if (!parse_block(p, &mc->body, STOP_CASE | STOP_ELSE)) {
                free_stmt(s);
                return NULL;
            }
        }
        skip_newlines(p);
    }

    if (match(p, TOK_KW_ELSE)) {
        s->as.match_stmt.has_else = true;
        if (match(p, TOK_ARROW)) {
            Stmt *inline_stmt = parse_simple_stmt(p, true);
            if (!inline_stmt) {
                free_stmt(s);
                return NULL;
            }
            stmt_list_push(&s->as.match_stmt.else_body, inline_stmt);
            if (!expect_stmt_end(p)) {
                free_stmt(s);
                return NULL;
            }
        } else {
            if (!expect(p, TOK_NEWLINE, "newline or '->' after 'else'")) {
                free_stmt(s);
                return NULL;
            }
            if (!parse_block(p, &s->as.match_stmt.else_body, 0)) {
                free_stmt(s);
                return NULL;
            }
        }
        skip_newlines(p);
    }

    if (!expect(p, TOK_KW_END, "'end' to close 'match' block")) {
        free_stmt(s);
        return NULL;
    }
    return s;
}

static Stmt *parse_try_stmt(Parser *p) {
    const Token *tt = advance(p); /* consume 'try' */
    if (!expect(p, TOK_NEWLINE, "newline after 'try'")) return NULL;

    Stmt *s = new_stmt(p, STMT_TRY, tt->line, tt->col);
    if (!parse_block(p, &s->as.try_stmt.try_body, STOP_CATCH | STOP_FINALLY)) {
        free_stmt(s);
        return NULL;
    }
    if (check(p, TOK_KW_CATCH)) {
        advance(p);
        s->as.try_stmt.has_catch = true;
        const Token *err_tok = expect(p, TOK_IDENT, "error variable name after 'catch'");
        if (!err_tok) { free_stmt(s); return NULL; }
        s->as.try_stmt.err_var = fl_strdup_n(err_tok->start, err_tok->len);
        s->as.try_stmt.err_line = err_tok->line;
        s->as.try_stmt.err_col = err_tok->col;
        if (!expect(p, TOK_NEWLINE, "newline after 'catch' header")) { free_stmt(s); return NULL; }
        if (!parse_block(p, &s->as.try_stmt.catch_body, STOP_FINALLY)) { free_stmt(s); return NULL; }
    }
    if (tok_is_ident_kw(peek(p), "finally")) {
        advance(p);
        if (!expect(p, TOK_NEWLINE, "newline after 'finally'")) { free_stmt(s); return NULL; }
        s->as.try_stmt.has_finally = true;
        if (!parse_block(p, &s->as.try_stmt.finally_body, 0)) { free_stmt(s); return NULL; }
    } else if (!s->as.try_stmt.has_catch) {
        const Token *bad = peek(p);
        fl_error(p->file, bad->line, bad->col, "Expected 'catch' or 'finally' after 'try' block");
        p->had_error = true;
        free_stmt(s);
        return NULL;
    }
    if (!expect(p, TOK_KW_END, "'end' to close 'try' block")) {
        free_stmt(s);
        return NULL;
    }
    return s;
}

static Stmt *parse_stmt(Parser *p) {
    const Token *t = peek(p);
    Stmt *s = NULL;

    if (t->kind == TOK_AT) {
        fl_error(p->file, t->line, t->col, "Attributes ('@...') can only precede top-level declarations or methods");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_FN) {
        fl_error(p->file, t->line, t->col, "Functions can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_STRUCT) {
        fl_error(p->file, t->line, t->col, "Structs can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_ENUM) {
        fl_error(p->file, t->line, t->col, "Enums can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_IMPORT) {
        fl_error(p->file, t->line, t->col, "Imports are only allowed at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_CONST) {
        fl_error(p->file, t->line, t->col, "Constants can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_EXTERN) {
        fl_error(p->file, t->line, t->col, "Extern declarations are only allowed at top level");
        p->had_error = true;
        return NULL;
    }
    if (t->kind == TOK_KW_GLOBAL) {
        fl_error(p->file, t->line, t->col, "Global variables can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if (tok_is_ident_kw(t, "type") && peek_n(p, 1)->kind == TOK_IDENT && peek_n(p, 2)->kind == TOK_EQ) {
        fl_error(p->file, t->line, t->col, "Type aliases can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if ((tok_is_ident_kw(t, "raw") && peek_n(p, 1)->kind == TOK_KW_STRUCT) ||
        (tok_is_ident_kw(t, "packed") && tok_is_ident_kw(peek_n(p, 1), "raw") &&
         peek_n(p, 2)->kind == TOK_KW_STRUCT)) {
        fl_error(p->file, t->line, t->col, "Raw structs can only be declared at top level");
        p->had_error = true;
        return NULL;
    }
    if ((tok_is_ident_kw(t, "raw") && tok_is_ident_kw(peek_n(p, 1), "union")) ||
        (tok_is_ident_kw(t, "packed") && tok_is_ident_kw(peek_n(p, 1), "raw") &&
         tok_is_ident_kw(peek_n(p, 2), "union"))) {
        fl_error(p->file, t->line, t->col, "Raw unions can only be declared at top level");
        p->had_error = true;
        return NULL;
    }

    if (t->kind == TOK_KW_LABEL) {
        advance(p);
        const Token *id = expect(p, TOK_IDENT, "label name after 'label'");
        if (!id) return NULL;
        if (!expect_stmt_end(p)) return NULL;
        s = new_stmt(p, STMT_LABEL, t->line, t->col);
        s->as.label.name = fl_strdup_n(id->start, id->len);
        return s;
    }

    if (t->kind == TOK_KW_IF) {
        s = parse_if_stmt(p, true);
        if (!s || !expect_stmt_end(p)) { free_stmt(s); return NULL; }
        return s;
    }

    if (t->kind == TOK_KW_MATCH) {
        s = parse_match_stmt(p);
        if (!s || !expect_stmt_end(p)) { free_stmt(s); return NULL; }
        return s;
    }

    if (t->kind == TOK_KW_ZONE) {
        advance(p);
        if (!expect(p, TOK_NEWLINE, "newline after 'zone'")) return NULL;
        s = new_stmt(p, STMT_ZONE, t->line, t->col);
        if (!parse_block(p, &s->as.zone_stmt.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'zone' block") ||
            !expect_stmt_end(p)) {
            free_stmt(s);
            return NULL;
        }
        return s;
    }

    if (tok_is_ident_kw(t, "synchronized") && peek_n(p, 1)->kind == TOK_LPAREN) {
        advance(p); /* consume 'synchronized' */
        advance(p); /* consume '(' */
        Expr *mtx_expr = parse_expr(p);
        if (!mtx_expr) return NULL;
        if (!expect(p, TOK_RPAREN, "')' after mutex expression in 'synchronized'")) { free_expr(mtx_expr); return NULL; }
        if (!expect(p, TOK_NEWLINE, "newline after 'synchronized(...)'")) { free_expr(mtx_expr); return NULL; }
        StmtList sync_body = {0};
        if (!parse_block(p, &sync_body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'synchronized' block") ||
            !expect_stmt_end(p)) {
            free_expr(mtx_expr);
            free_stmt_list(&sync_body);
            return NULL;
        }
        /* Desugar to scoped block:
         * if true: _fl_smtx_N = <mtx>; mutex_lock(_fl_smtx_N); try <body> finally mutex_unlock(_fl_smtx_N) end end */
        char mname[64];
        snprintf(mname, sizeof(mname), "_fl_smtx_%d", ++p->sync_id);

        Stmt *vd = new_stmt(p, STMT_VAR_DECL, t->line, t->col);
        vd->as.var_decl.name = fl_strdup_n(mname, strlen(mname));
        vd->as.var_decl.ann_type = fl_type_named(TY_STRUCT, "Mutex");
        vd->as.var_decl.init = mtx_expr;

        Expr *id1 = new_expr(p, EXPR_IDENT, t->line, t->col);
        id1->as.ident = fl_strdup_n(mname, strlen(mname));
        Expr *lock_call = new_expr(p, EXPR_CALL, t->line, t->col);
        lock_call->as.call.name = fl_strdup_n("mutex_lock", 10);
        lock_call->as.call.args = (Expr **)fl_calloc(1, sizeof(Expr *));
        lock_call->as.call.args[0] = id1;
        lock_call->as.call.arg_count = 1;
        Stmt *lock_st = new_stmt(p, STMT_EXPR, t->line, t->col);
        lock_st->as.expr_stmt.expr = lock_call;

        Expr *id2 = new_expr(p, EXPR_IDENT, t->line, t->col);
        id2->as.ident = fl_strdup_n(mname, strlen(mname));
        Expr *unlock_call = new_expr(p, EXPR_CALL, t->line, t->col);
        unlock_call->as.call.name = fl_strdup_n("mutex_unlock", 12);
        unlock_call->as.call.args = (Expr **)fl_calloc(1, sizeof(Expr *));
        unlock_call->as.call.args[0] = id2;
        unlock_call->as.call.arg_count = 1;
        Stmt *unlock_st = new_stmt(p, STMT_EXPR, t->line, t->col);
        unlock_st->as.expr_stmt.expr = unlock_call;

        Stmt *ts = new_stmt(p, STMT_TRY, t->line, t->col);
        ts->as.try_stmt.try_body = sync_body;
        ts->as.try_stmt.has_catch = false;
        ts->as.try_stmt.has_finally = true;
        stmt_list_push(&ts->as.try_stmt.finally_body, unlock_st);

        Expr *cond = new_expr(p, EXPR_BOOL, t->line, t->col);
        cond->as.bool_val = true;
        s = new_stmt(p, STMT_IF, t->line, t->col);
        s->as.if_stmt.branches = (IfBranch *)fl_calloc(1, sizeof(IfBranch));
        s->as.if_stmt.branch_count = 1;
        s->as.if_stmt.branches[0].cond = cond;
        stmt_list_push(&s->as.if_stmt.branches[0].body, vd);
        stmt_list_push(&s->as.if_stmt.branches[0].body, lock_st);
        stmt_list_push(&s->as.if_stmt.branches[0].body, ts);
        return s;
    }

    if (t->kind == TOK_KW_TRY) {
        s = parse_try_stmt(p);
        if (!s || !expect_stmt_end(p)) { free_stmt(s); return NULL; }
        return s;
    }

    if (t->kind == TOK_KW_REPEAT) {
        advance(p);
        Expr *count = parse_expr(p);
        if (!count) return NULL;
        if (!expect(p, TOK_NEWLINE, "newline after 'repeat' count")) {
            free_expr(count);
            return NULL;
        }
        s = new_stmt(p, STMT_REPEAT, t->line, t->col);
        s->as.repeat_stmt.count = count;
        if (!parse_block(p, &s->as.repeat_stmt.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'repeat' block") ||
            !expect_stmt_end(p)) {
            free_stmt(s);
            return NULL;
        }
        return s;
    }

    if (t->kind == TOK_KW_FOR) {
        advance(p);
        const Token *first_var = expect(p, TOK_IDENT, "loop variable name after 'for'");
        if (!first_var) return NULL;
        const Token *idx_tok = NULL;
        const Token *var = first_var;
        if (match(p, TOK_COMMA)) {
            idx_tok = first_var;
            var = expect(p, TOK_IDENT, "element variable name after ',' in 'for'");
            if (!var) return NULL;
        }
        if (!expect(p, TOK_KW_IN, "'in' after loop variable")) return NULL;
        Expr *first_expr = parse_expr(p);
        if (!first_expr) return NULL;
        bool is_each = true;
        Expr *end_expr = NULL;
        Expr *step_expr = NULL;
        if (match(p, TOK_DOTDOT)) {
            if (idx_tok) {
                fl_error(p->file, idx_tok->line, idx_tok->col, "Indexed 'for i, x in' cannot be used with a range");
                free_expr(first_expr);
                p->had_error = true;
                return NULL;
            }
            is_each = false;
            end_expr = parse_expr(p);
            if (!end_expr) {
                free_expr(first_expr);
                return NULL;
            }
            if (check(p, TOK_IDENT) && peek(p)->len == 4 && memcmp(peek(p)->start, "step", 4) == 0) {
                advance(p);
                step_expr = parse_expr(p);
                if (!step_expr) {
                    free_expr(first_expr);
                    free_expr(end_expr);
                    return NULL;
                }
            }
        }
        if (!expect(p, TOK_NEWLINE, is_each ? "newline or '..' after 'for' iterable" : "newline after 'for' range")) {
            free_expr(first_expr);
            free_expr(end_expr);
            free_expr(step_expr);
            return NULL;
        }
        s = new_stmt(p, STMT_FOR, t->line, t->col);
        if (idx_tok) {
            s->as.for_stmt.idx_var = fl_strdup_n(idx_tok->start, idx_tok->len);
            s->as.for_stmt.idx_line = idx_tok->line;
            s->as.for_stmt.idx_col = idx_tok->col;
        }
        s->as.for_stmt.var = fl_strdup_n(var->start, var->len);
        s->as.for_stmt.var_line = var->line;
        s->as.for_stmt.var_col = var->col;
        s->as.for_stmt.is_each = is_each;
        s->as.for_stmt.start = first_expr;
        s->as.for_stmt.end = end_expr;
        s->as.for_stmt.step = step_expr;
        if (!parse_block(p, &s->as.for_stmt.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'for' block") ||
            !expect_stmt_end(p)) {
            free_stmt(s);
            return NULL;
        }
        return s;
    }

    if (t->kind == TOK_KW_WHILE) {
        advance(p);
        Expr *cond = parse_expr(p);
        if (!cond) return NULL;
        if (!expect(p, TOK_NEWLINE, "newline after 'while' condition")) {
            free_expr(cond);
            return NULL;
        }
        s = new_stmt(p, STMT_WHILE, t->line, t->col);
        s->as.while_stmt.cond = cond;
        if (!parse_block(p, &s->as.while_stmt.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close 'while' block") ||
            !expect_stmt_end(p)) {
            free_stmt(s);
            return NULL;
        }
        return s;
    }

    s = parse_simple_stmt(p, false);
    if (!s || !expect_stmt_end(p)) {
        free_stmt(s);
        return NULL;
    }
    return s;
}

static bool is_block_stop(const Parser *p, unsigned int stop_flags) {
    if (check(p, TOK_EOF) || check(p, TOK_KW_END)) return true;
    if ((stop_flags & STOP_ELSE)  && check(p, TOK_KW_ELSE))  return true;
    if ((stop_flags & STOP_CASE)  && check(p, TOK_KW_CASE))  return true;
    if ((stop_flags & STOP_CATCH) && check(p, TOK_KW_CATCH)) return true;
    if ((stop_flags & STOP_FINALLY) && tok_is_ident_kw(peek(p), "finally")) return true;
    return false;
}

static bool parse_block(Parser *p, StmtList *out, unsigned int stop_flags) {
    skip_newlines(p);
    while (!is_block_stop(p, stop_flags)) {
        Stmt *s = parse_stmt(p);
        if (!s) return false;
        stmt_list_push(out, s);
        skip_newlines(p);
    }
    if (check(p, TOK_EOF)) {
        const Token *t = peek(p);
        fl_error(p->file, t->line, t->col, "Unexpected end of file (missing 'end'?)");
        p->had_error = true;
        return false;
    }
    return true;
}

/* ---- Top-Level Declarations ---- */

static bool parse_type_params(Parser *p, char ***out_params, size_t *out_count) {
    *out_params = NULL;
    *out_count = 0;
    if (!match(p, TOK_LBRACKET)) return true;
    char **tps = NULL;
    size_t count = 0, cap = 0;
    if (check(p, TOK_RBRACKET)) {
        const Token *t = peek(p);
        fl_error(p->file, t->line, t->col, "Expected type parameter name in '[...]'");
        p->had_error = true;
        return false;
    }
    for (;;) {
        const Token *tp = expect(p, TOK_IDENT, "type parameter name");
        if (!tp) goto fail;
        for (size_t i = 0; i < count; i++) {
            if (strlen(tps[i]) == tp->len && memcmp(tps[i], tp->start, tp->len) == 0) {
                fl_error(p->file, tp->line, tp->col, "Duplicate type parameter '%s'", tps[i]);
                p->had_error = true;
                goto fail;
            }
        }
        if (count >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            tps = (char **)fl_realloc(tps, cap * sizeof(char *));
        }
        tps[count++] = fl_strdup_n(tp->start, tp->len);
        if (!match(p, TOK_COMMA)) break;
    }
    if (!expect(p, TOK_RBRACKET, "']' after type parameters")) goto fail;
    *out_params = tps;
    *out_count = count;
    return true;
fail:
    for (size_t i = 0; i < count; i++) free(tps[i]);
    free(tps);
    return false;
}

static bool parse_fn_into(Parser *p, FuncDecl *out_fn, FlAttrs attrs) {
    const Token *fn_tok = advance(p); /* consume 'fn' */
    const Token *name_tok = expect(p, TOK_IDENT, "function name after 'fn'");
    if (!name_tok) { fl_attrs_free(&attrs); return false; }

    char **type_params = NULL;
    size_t type_param_count = 0;
    if (!parse_type_params(p, &type_params, &type_param_count)) { fl_attrs_free(&attrs); return false; }

    if (!expect(p, TOK_LPAREN, "'(' after function name")) {
        fl_attrs_free(&attrs);
        for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
        free(type_params);
        return false;
    }

    Param *params = NULL;
    size_t param_count = 0;
    if (!parse_param_list(p, &params, &param_count)) {
        fl_attrs_free(&attrs);
        for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
        free(type_params);
        return false;
    }

    Type *ret_type = fl_type_prim(TY_NONE);
    if (match(p, TOK_ARROW)) {
        fl_type_free(ret_type);
        ret_type = parse_type(p);
        if (!ret_type) {
            fl_attrs_free(&attrs);
            for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
            free(type_params);
            for (size_t i = 0; i < param_count; i++) { free(params[i].name); fl_type_free(params[i].type); }
            free(params);
            return false;
        }
    }

    FuncDecl fn = {0};
    fn.name = fl_strdup_n(name_tok->start, name_tok->len);
    fn.type_params = type_params;
    fn.type_param_count = type_param_count;
    fn.params = params;
    fn.param_count = param_count;
    fn.ret_type = ret_type;
    fn.attrs = attrs;
    fn.file = p->file;
    fn.line = fn_tok->line;
    fn.col = fn_tok->col;

    if (match(p, TOK_EQ)) {
        const Token *eq_tok = peek(p);
        if (fn.ret_type->kind == TY_NONE) {
            fl_error(p->file, eq_tok->line, eq_tok->col,
                     "Short function form '= <expr>' requires a return type (-> type)");
            p->had_error = true;
            free_func_decl(&fn);
            return false;
        }
        Expr *expr = parse_expr(p);
        if (!expr) {
            free_func_decl(&fn);
            return false;
        }
        if (!expect_stmt_end(p)) {
            free_expr(expr);
            free_func_decl(&fn);
            return false;
        }
        Stmt *ret = new_stmt(p, STMT_RETURN, expr->line, expr->col);
        ret->as.ret.value = expr;
        stmt_list_push(&fn.body, ret);
    } else {
        if (!expect(p, TOK_NEWLINE, "newline or '=' after function header") ||
            !parse_block(p, &fn.body, 0) ||
            !expect(p, TOK_KW_END, "'end' to close function body") ||
            !expect_stmt_end(p)) {
            free_func_decl(&fn);
            return false;
        }
    }

    *out_fn = fn;
    return true;
}

static bool parse_enum_decl(Parser *p, Program *prog) {
    const Token *et = advance(p); /* consume 'enum' */
    const Token *nt = expect(p, TOK_IDENT, "enum name after 'enum'");
    if (!nt) return false;
    if (!expect(p, TOK_NEWLINE, "newline after enum name")) return false;

    EnumDecl en = {0};
    en.name = fl_strdup_n(nt->start, nt->len);
    en.file = p->file;
    en.line = et->line;
    en.col = et->col;

    size_t cap = 0;
    skip_newlines(p);
    while (!check(p, TOK_EOF) && !check(p, TOK_KW_END)) {
        const Token *vt = expect(p, TOK_IDENT, "enum variant name");
        if (!vt) goto fail;
        if (!expect_stmt_end(p)) goto fail;
        if (en.variant_count >= cap) {
            cap = cap == 0 ? 4 : cap * 2;
            en.variants = (EnumVariant *)fl_realloc(en.variants, cap * sizeof(EnumVariant));
        }
        en.variants[en.variant_count].name = fl_strdup_n(vt->start, vt->len);
        en.variants[en.variant_count].line = vt->line;
        en.variants[en.variant_count].col = vt->col;
        en.variant_count++;
        skip_newlines(p);
    }

    if (!expect(p, TOK_KW_END, "'end' to close 'enum' declaration") || !expect_stmt_end(p)) {
        goto fail;
    }
    if (en.variant_count == 0) {
        fl_error(p->file, et->line, et->col, "Enum '%s' must declare at least one variant", en.name);
        p->had_error = true;
        goto fail;
    }

    if (prog->enum_count >= prog->enum_cap) {
        prog->enum_cap = prog->enum_cap == 0 ? 4 : prog->enum_cap * 2;
        prog->enums = (EnumDecl *)fl_realloc(prog->enums, prog->enum_cap * sizeof(EnumDecl));
    }
    prog->enums[prog->enum_count++] = en;
    return true;

fail:
    free(en.name);
    for (size_t i = 0; i < en.variant_count; i++) free(en.variants[i].name);
    free(en.variants);
    return false;
}

static bool parse_interface_decl(Parser *p, Program *prog) {
    const Token *kt = advance(p); /* consume contextual 'interface' */
    const Token *nt = expect(p, TOK_IDENT, "interface name after 'interface'");
    if (!nt) return false;
    if (!expect(p, TOK_NEWLINE, "newline after interface name")) return false;
    char *iname = fl_strdup_n(nt->start, nt->len);
    FuncDecl *methods = NULL;
    size_t mcount = 0, mcap = 0;
    skip_newlines(p);
    while (!check(p, TOK_EOF) && !check(p, TOK_KW_END)) {
        const Token *ft = expect(p, TOK_KW_FN, "method signature 'fn' inside 'interface'");
        if (!ft) goto ifail;
        const Token *mt = expect(p, TOK_IDENT, "method name in 'interface'");
        if (!mt) goto ifail;
        if (!expect(p, TOK_LPAREN, "'(' after interface method name")) goto ifail;
        Param *params = NULL;
        size_t pcount = 0, pcap = 0;
        if (!check(p, TOK_RPAREN)) {
            do {
                const Token *pn = expect(p, TOK_IDENT, "parameter name in interface method");
                if (!pn) { for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); goto ifail; }
                if (!expect(p, TOK_COLON, "':' after parameter name")) { for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); goto ifail; }
                Type *pt = parse_type(p);
                if (!pt) { for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); goto ifail; }
                if (pcount >= pcap) { pcap = pcap == 0 ? 4 : pcap * 2; params = (Param *)fl_realloc(params, pcap * sizeof(Param)); }
                params[pcount].name = fl_strdup_n(pn->start, pn->len);
                params[pcount].type = pt;
                params[pcount].line = pn->line;
                params[pcount].col = pn->col;
                pcount++;
            } while (match(p, TOK_COMMA));
        }
        if (!expect(p, TOK_RPAREN, "')' after interface method parameters")) {
            for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); goto ifail;
        }
        Type *ret = NULL;
        if (match(p, TOK_ARROW)) {
            ret = parse_type(p);
            if (!ret) { for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); goto ifail; }
        } else {
            ret = fl_type_prim(TY_NONE);
        }
        if (!expect_stmt_end(p)) {
            for (size_t i = 0; i < pcount; i++) { free(params[i].name); fl_type_free(params[i].type); } free(params); fl_type_free(ret); goto ifail;
        }
        if (mcount >= mcap) { mcap = mcap == 0 ? 4 : mcap * 2; methods = (FuncDecl *)fl_realloc(methods, mcap * sizeof(FuncDecl)); }
        FuncDecl fd = {0};
        fd.name = fl_strdup_n(mt->start, mt->len);
        fd.params = params;
        fd.param_count = pcount;
        fd.ret_type = ret;
        fd.file = p->file;
        fd.line = ft->line;
        fd.col = ft->col;
        methods[mcount++] = fd;
        skip_newlines(p);
    }
    if (!expect(p, TOK_KW_END, "'end' to close 'interface'")) goto ifail;
    if (!expect_stmt_end(p)) goto ifail;
    if (prog->iface_count >= prog->iface_cap) {
        prog->iface_cap = prog->iface_cap == 0 ? 4 : prog->iface_cap * 2;
        prog->ifaces = fl_realloc(prog->ifaces, prog->iface_cap * sizeof(*prog->ifaces));
    }
    prog->ifaces[prog->iface_count].name = iname;
    prog->ifaces[prog->iface_count].methods = methods;
    prog->ifaces[prog->iface_count].method_count = mcount;
    prog->ifaces[prog->iface_count].file = p->file;
    prog->ifaces[prog->iface_count].line = kt->line;
    prog->ifaces[prog->iface_count].col = kt->col;
    prog->iface_count++;
    return true;
ifail:
    free(iname);
    for (size_t i = 0; i < mcount; i++) free_func_decl(&methods[i]);
    free(methods);
    return false;
}

static bool parse_struct_decl_ex(Parser *p, Program *prog, bool is_raw, bool is_packed, bool is_union, FlAttrs attrs) {
    const Token *st_tok = advance(p); /* consume 'struct' or 'union' */
    const Token *nt = expect(p, TOK_IDENT, is_union ? "union name after 'union'" : "struct name after 'struct'");
    if (!nt) { fl_attrs_free(&attrs); return false; }

    char **type_params = NULL;
    size_t type_param_count = 0;
    if (!parse_type_params(p, &type_params, &type_param_count)) { fl_attrs_free(&attrs); return false; }

    char *base_name = NULL;
    if (tok_is_ident_kw(peek(p), "extends")) {
        const Token *et = advance(p);
        if (is_union) {
            fl_error(p->file, et->line, et->col, "'raw union' cannot use 'extends'");
            fl_attrs_free(&attrs);
            for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
            free(type_params);
            return false;
        }
        const Token *bt = expect(p, TOK_IDENT, "base type name after 'extends'");
        if (!bt) {
            fl_attrs_free(&attrs);
            for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
            free(type_params);
            return false;
        }
        base_name = fl_strdup_n(bt->start, bt->len);
    }

    char **ifaces = NULL;
    size_t iface_count = 0, iface_cap = 0;
    if (tok_is_ident_kw(peek(p), "implements")) {
        const Token *it = advance(p);
        if (is_raw || is_union) {
            fl_error(p->file, it->line, it->col, "'implements' is only allowed on heap 'struct' declarations");
            fl_attrs_free(&attrs); free(base_name);
            for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
            free(type_params);
            return false;
        }
        do {
            const Token *in = expect(p, TOK_IDENT, "interface name after 'implements'");
            if (!in) {
                fl_attrs_free(&attrs); free(base_name);
                for (size_t i = 0; i < iface_count; i++) free(ifaces[i]);
                free(ifaces);
                for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
                free(type_params);
                return false;
            }
            if (iface_count >= iface_cap) {
                iface_cap = iface_cap == 0 ? 4 : iface_cap * 2;
                ifaces = (char **)fl_realloc(ifaces, iface_cap * sizeof(char *));
            }
            ifaces[iface_count++] = fl_strdup_n(in->start, in->len);
        } while (match(p, TOK_COMMA));
    }

    if (!expect(p, TOK_NEWLINE, is_union ? "newline after union name" : "newline after struct name")) {
        fl_attrs_free(&attrs);
        free(base_name);
        for (size_t i = 0; i < iface_count; i++) free(ifaces[i]);
        free(ifaces);
        for (size_t i = 0; i < type_param_count; i++) free(type_params[i]);
        free(type_params);
        return false;
    }

    StructDecl st = {0};
    st.name = fl_strdup_n(nt->start, nt->len);
    st.base_name = base_name;
    st.ifaces = ifaces;
    st.iface_count = iface_count;
    st.is_raw = is_raw || is_union;
    st.is_packed = is_packed;
    st.is_union = is_union;
    st.type_params = type_params;
    st.type_param_count = type_param_count;
    st.attrs = attrs;
    st.file = p->file;
    st.line = st_tok->line;
    st.col = st_tok->col;

    size_t fcap = 0;
    size_t mcap = 0;
    size_t sacap = 0;
    skip_newlines(p);
    while (!check(p, TOK_EOF) && !check(p, TOK_KW_END)) {
        if (tok_is_ident_kw(peek(p), "static_assert") && peek_n(p, 1)->kind != TOK_COLON) {
            const Token *sat = advance(p);
            Expr *cond = parse_expr(p);
            if (!cond) goto fail;
            char *msg = NULL;
            if (match(p, TOK_COMMA)) {
                msg = parse_plain_string(p, "message string in 'static_assert'");
                if (!msg) { free_expr(cond); goto fail; }
            }
            if (!expect_stmt_end(p)) { free_expr(cond); free(msg); goto fail; }
            if (st.static_assert_count >= sacap) {
                sacap = sacap == 0 ? 4 : sacap * 2;
                st.static_asserts = (StaticAssertDecl *)fl_realloc(st.static_asserts, sacap * sizeof(StaticAssertDecl));
            }
            StaticAssertDecl *sa = &st.static_asserts[st.static_assert_count++];
            sa->cond = cond;
            sa->msg = msg;
            sa->file = p->file;
            sa->line = sat->line;
            sa->col = sat->col;
        } else if (check(p, TOK_KW_FN) || check(p, TOK_AT)) {
            FlAttrs mattrs = {0};
            if (check(p, TOK_AT) && !parse_attrs(p, &mattrs, true)) goto fail;
            if (!check(p, TOK_KW_FN)) {
                const Token *tk = peek(p);
                fl_error(p->file, tk->line, tk->col, "Expected 'fn' method after attributes");
                fl_attrs_free(&mattrs); p->had_error = true; goto fail;
            }
            FuncDecl method = {0};
            if (!parse_fn_into(p, &method, mattrs)) goto fail;
            if (method.type_param_count > 0) {
                fl_error(p->file, method.line, method.col, "Methods cannot declare their own type parameters");
                free_func_decl(&method);
                p->had_error = true;
                goto fail;
            }
            if (st.method_count >= mcap) {
                mcap = mcap == 0 ? 4 : mcap * 2;
                st.methods = (FuncDecl *)fl_realloc(st.methods, mcap * sizeof(FuncDecl));
            }
            st.methods[st.method_count++] = method;
        } else {
            bool is_weak = false;
            int fline = peek(p)->line, fcol = peek(p)->col;
            if (tok_is_ident_kw(peek(p), "weak") && peek_n(p, 1)->kind == TOK_IDENT) {
                is_weak = true;
                advance(p);
                fline = peek(p)->line;
                fcol = peek(p)->col;
            }
            const Token *fn = expect(p, TOK_IDENT, "field name or 'fn'");
            if (!fn) goto fail;
            if (!expect(p, TOK_COLON, "':' after field name")) goto fail;
            Type *ft = parse_type(p);
            if (!ft) goto fail;
            if (!expect_stmt_end(p)) {
                fl_type_free(ft);
                goto fail;
            }
            if (st.field_count >= fcap) {
                fcap = fcap == 0 ? 4 : fcap * 2;
                st.fields = (FieldDecl *)fl_realloc(st.fields, fcap * sizeof(FieldDecl));
            }
            st.fields[st.field_count].name = fl_strdup_n(fn->start, fn->len);
            st.fields[st.field_count].type = ft;
            st.fields[st.field_count].is_weak = is_weak;
            st.fields[st.field_count].line = fline;
            st.fields[st.field_count].col = fcol;
            st.field_count++;
        }
        skip_newlines(p);
    }

    if (!expect(p, TOK_KW_END, is_union ? "'end' to close 'union' declaration" : "'end' to close 'struct' declaration") || !expect_stmt_end(p)) {
        goto fail;
    }

    if (prog->struct_count >= prog->struct_cap) {
        prog->struct_cap = prog->struct_cap == 0 ? 4 : prog->struct_cap * 2;
        prog->structs = (StructDecl *)fl_realloc(prog->structs, prog->struct_cap * sizeof(StructDecl));
    }
    prog->structs[prog->struct_count++] = st;
    return true;

fail:
    fl_struct_free(&st);
    return false;
}

static bool parse_import_decl(Parser *p, Program *prog) {
    const Token *it = advance(p); /* consume 'import' */
    const Token *pt = expect(p, TOK_STRING, "string path after 'import'");
    if (!pt) return false;
    Expr *pe = parse_string_expr(p, pt);
    if (!pe) return false;
    if (pe->as.str.has_interp) {
        fl_error(p->file, pt->line, pt->col, "Import path cannot contain interpolation");
        free_expr(pe);
        p->had_error = true;
        return false;
    }
    char *path = fl_strdup_n(pe->as.str.parts[0].text, pe->as.str.parts[0].len);
    free_expr(pe);
    if (path[0] == '\0') {
        fl_error(p->file, pt->line, pt->col, "Import path cannot be empty");
        free(path);
        p->had_error = true;
        return false;
    }
    if (!expect_stmt_end(p)) {
        free(path);
        return false;
    }

    if (prog->import_count >= prog->import_cap) {
        prog->import_cap = prog->import_cap == 0 ? 4 : prog->import_cap * 2;
        prog->imports = (ImportDecl *)fl_realloc(prog->imports, prog->import_cap * sizeof(ImportDecl));
    }
    prog->imports[prog->import_count].path = path;
    prog->imports[prog->import_count].file = p->file;
    prog->imports[prog->import_count].line = it->line;
    prog->imports[prog->import_count].col = it->col;
    prog->import_count++;
    return true;
}

static bool parse_type_alias_decl(Parser *p, Program *prog) {
    const Token *tt = advance(p); /* consume 'type' */
    const Token *nt = expect(p, TOK_IDENT, "alias name after 'type'");
    if (!nt) return false;
    if (!expect(p, TOK_EQ, "'=' in type alias declaration")) return false;
    Type *target = parse_type(p);
    if (!target) return false;
    if (!expect_stmt_end(p)) {
        fl_type_free(target);
        return false;
    }
    if (prog->alias_count >= prog->alias_cap) {
        prog->alias_cap = prog->alias_cap == 0 ? 8 : prog->alias_cap * 2;
        prog->aliases = (TypeAliasDecl *)fl_realloc(prog->aliases, prog->alias_cap * sizeof(TypeAliasDecl));
    }
    TypeAliasDecl *ad = &prog->aliases[prog->alias_count++];
    ad->name = fl_strdup_n(nt->start, nt->len);
    ad->target = target;
    ad->file = p->file;
    ad->line = tt->line;
    ad->col = tt->col;
    return true;
}

static bool parse_const_decl(Parser *p, Program *prog) {
    const Token *ct = advance(p); /* consume 'const' */
    const Token *nt = expect(p, TOK_IDENT, "constant name after 'const'");
    if (!nt) return false;

    Type *ann_type = NULL;
    if (match(p, TOK_COLON)) {
        ann_type = parse_type(p);
        if (!ann_type) return false;
    }
    if (!expect(p, TOK_EQ, "'=' in constant declaration")) {
        fl_type_free(ann_type);
        return false;
    }
    Expr *val = parse_expr(p);
    if (!val) {
        fl_type_free(ann_type);
        return false;
    }
    if (!expect_stmt_end(p)) {
        fl_type_free(ann_type);
        free_expr(val);
        return false;
    }

    if (prog->const_count >= prog->const_cap) {
        prog->const_cap = prog->const_cap == 0 ? 8 : prog->const_cap * 2;
        prog->consts = (ConstDecl *)fl_realloc(prog->consts, prog->const_cap * sizeof(ConstDecl));
    }
    prog->consts[prog->const_count].name = fl_strdup_n(nt->start, nt->len);
    prog->consts[prog->const_count].ann_type = ann_type;
    prog->consts[prog->const_count].value = val;
    prog->consts[prog->const_count].file = p->file;
    prog->consts[prog->const_count].line = ct->line;
    prog->consts[prog->const_count].col = ct->col;
    prog->const_count++;
    return true;
}

static bool parse_global_decl(Parser *p, Program *prog, FlAttrs attrs) {
    const Token *gt = advance(p); /* consume 'global' */
    const Token *nt = expect(p, TOK_IDENT, "variable name after 'global'");
    if (!nt) { fl_attrs_free(&attrs); return false; }

    Type *ann_type = NULL;
    if (match(p, TOK_COLON)) {
        ann_type = parse_type(p);
        if (!ann_type) { fl_attrs_free(&attrs); return false; }
    }
    Expr *init = NULL;
    if (match(p, TOK_EQ)) {
        init = parse_expr(p);
        if (!init) {
            fl_attrs_free(&attrs);
            fl_type_free(ann_type);
            return false;
        }
    }
    if (!ann_type && !init) {
        fl_attrs_free(&attrs);
        fl_error(p->file, nt->line, nt->col, "Global variable '%.*s' requires a type annotation or initializer",
                 (int)nt->len, nt->start);
        p->had_error = true;
        return false;
    }
    if (!expect_stmt_end(p)) {
        fl_attrs_free(&attrs);
        fl_type_free(ann_type);
        free_expr(init);
        return false;
    }

    if (prog->global_count >= prog->global_cap) {
        prog->global_cap = prog->global_cap == 0 ? 8 : prog->global_cap * 2;
        prog->globals = (GlobalDecl *)fl_realloc(prog->globals, prog->global_cap * sizeof(GlobalDecl));
    }
    GlobalDecl *gd = &prog->globals[prog->global_count++];
    gd->name = fl_strdup_n(nt->start, nt->len);
    gd->ann_type = ann_type;
    gd->init = init;
    gd->attrs = attrs;
    gd->file = p->file;
    gd->line = gt->line;
    gd->col = gt->col;
    return true;
}

static bool parse_extern_decl(Parser *p, Program *prog, FlAttrs attrs) {
    const Token *et = advance(p); /* consume 'extern' */
    char *header = NULL;
    if (check(p, TOK_STRING)) {
        const Token *ht = advance(p);
        Expr *he = parse_string_expr(p, ht);
        if (!he) { fl_attrs_free(&attrs); return false; }
        if (he->as.str.has_interp) {
            fl_error(p->file, ht->line, ht->col, "Extern header path cannot contain interpolation");
            free_expr(he);
            fl_attrs_free(&attrs);
            p->had_error = true;
            return false;
        }
        header = fl_strdup_n(he->as.str.parts[0].text, he->as.str.parts[0].len);
        free_expr(he);
        if (header[0] == '\0') {
            fl_error(p->file, ht->line, ht->col, "Extern header path cannot be empty");
            free(header);
            fl_attrs_free(&attrs);
            p->had_error = true;
            return false;
        }
    }

    if (!expect(p, TOK_KW_FN, "'fn' after 'extern'")) {
        free(header);
        fl_attrs_free(&attrs);
        return false;
    }
    const Token *nt = expect(p, TOK_IDENT, "function name after 'extern fn'");
    if (!nt) {
        free(header);
        fl_attrs_free(&attrs);
        return false;
    }
    if (!expect(p, TOK_LPAREN, "'(' after extern function name")) {
        free(header);
        fl_attrs_free(&attrs);
        return false;
    }

    Param *params = NULL;
    size_t param_count = 0, param_cap = 0;
    if (!check(p, TOK_RPAREN)) {
        for (;;) {
            const Token *pname = expect(p, TOK_IDENT, "parameter name");
            if (!pname) goto fail;
            if (!expect(p, TOK_COLON, "':' after parameter name")) goto fail;
            Type *ptype = parse_type(p);
            if (!ptype) goto fail;
            if (param_count >= param_cap) {
                param_cap = param_cap == 0 ? 4 : param_cap * 2;
                params = (Param *)fl_realloc(params, param_cap * sizeof(Param));
            }
            params[param_count].name = fl_strdup_n(pname->start, pname->len);
            params[param_count].type = ptype;
            params[param_count].line = pname->line;
            params[param_count].col = pname->col;
            param_count++;
            if (!match(p, TOK_COMMA)) break;
        }
    }
    if (!expect(p, TOK_RPAREN, "')' after extern parameter list")) goto fail;

    Type *ret_type = fl_type_prim(TY_NONE);
    if (match(p, TOK_ARROW)) {
        fl_type_free(ret_type);
        ret_type = parse_type(p);
        if (!ret_type) goto fail;
    }
    if (!expect_stmt_end(p)) {
        fl_type_free(ret_type);
        goto fail;
    }

    if (prog->extern_count >= prog->extern_cap) {
        prog->extern_cap = prog->extern_cap == 0 ? 4 : prog->extern_cap * 2;
        prog->externs = (ExternDecl *)fl_realloc(prog->externs, prog->extern_cap * sizeof(ExternDecl));
    }
    ExternDecl *ex = &prog->externs[prog->extern_count++];
    ex->name = fl_strdup_n(nt->start, nt->len);
    ex->header = header;
    ex->params = params;
    ex->param_count = param_count;
    ex->ret_type = ret_type;
    ex->attrs = attrs;
    ex->file = p->file;
    ex->line = et->line;
    ex->col = et->col;
    return true;

fail:
    free(header);
    fl_attrs_free(&attrs);
    for (size_t i = 0; i < param_count; i++) {
        free(params[i].name);
        fl_type_free(params[i].type);
    }
    free(params);
    return false;
}

Program *fl_parse(const char *file, const TokenList *tokens) {
    Parser p = {0};
    p.file = file;
    p.tokens = tokens;
    p.pos = 0;

    Program *prog = (Program *)fl_calloc(1, sizeof(Program));

    skip_newlines(&p);
    while (!check(&p, TOK_EOF)) {
        FlAttrs attrs = {0};
        bool has_attrs = false;
        if (check(&p, TOK_AT)) {
            has_attrs = true;
            if (!parse_attrs(&p, &attrs, true)) {
                fl_program_free(prog);
                return NULL;
            }
        }
        if (check(&p, TOK_KW_GLOBAL)) {
            if (!parse_global_decl(&p, prog, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (check(&p, TOK_KW_EXTERN)) {
            if (!parse_extern_decl(&p, prog, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (tok_is_ident_kw(peek(&p), "packed") &&
                   (tok_is_ident_kw(peek_n(&p, 1), "raw") || peek_n(&p, 1)->kind == TOK_KW_STRUCT ||
                    tok_is_ident_kw(peek_n(&p, 1), "union"))) {
            advance(&p);
            if (!tok_is_ident_kw(peek(&p), "raw")) {
                const Token *tk = peek(&p);
                fl_error(p.file, tk->line, tk->col, "Expected 'raw' after 'packed', got %s", fl_tok_name(tk->kind));
                fl_attrs_free(&attrs);
                fl_program_free(prog);
                return NULL;
            }
            advance(&p);
            bool is_u = tok_is_ident_kw(peek(&p), "union");
            if (!check(&p, TOK_KW_STRUCT) && !is_u) {
                const Token *tk = peek(&p);
                fl_error(p.file, tk->line, tk->col, "Expected 'struct' or 'union' after 'packed raw'");
                fl_attrs_free(&attrs);
                fl_program_free(prog);
                return NULL;
            }
            if (!parse_struct_decl_ex(&p, prog, true, true, is_u, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (tok_is_ident_kw(peek(&p), "raw") &&
                   (peek_n(&p, 1)->kind == TOK_KW_STRUCT || tok_is_ident_kw(peek_n(&p, 1), "union"))) {
            advance(&p);
            bool is_u = tok_is_ident_kw(peek(&p), "union");
            if (!parse_struct_decl_ex(&p, prog, true, false, is_u, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (tok_is_ident_kw(peek(&p), "init") && peek_n(&p, 1)->kind == TOK_NEWLINE) {
            advance(&p);
            advance(&p);
            StmtList ib = {0};
            if (!parse_block(&p, &ib, 0) ||
                !expect(&p, TOK_KW_END, "'end' to close 'init' block") ||
                !expect_stmt_end(&p)) {
                free_stmt_list(&ib);
                fl_program_free(prog);
                return NULL;
            }
            for (size_t k = 0; k < ib.count; k++) stmt_list_push(&prog->init_stmts, ib.items[k]);
            free(ib.items);
        } else if (tok_is_ident_kw(peek(&p), "interface") && peek_n(&p, 1)->kind == TOK_IDENT) {
            if (!parse_interface_decl(&p, prog)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (check(&p, TOK_KW_STRUCT)) {
            if (!parse_struct_decl_ex(&p, prog, false, false, false, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (check(&p, TOK_KW_FN)) {
            FuncDecl fn = {0};
            if (!parse_fn_into(&p, &fn, attrs)) {
                fl_program_free(prog);
                return NULL;
            }
            if (prog->func_count >= prog->func_cap) {
                prog->func_cap = prog->func_cap == 0 ? 8 : prog->func_cap * 2;
                prog->funcs = (FuncDecl *)fl_realloc(prog->funcs, prog->func_cap * sizeof(FuncDecl));
            }
            prog->funcs[prog->func_count++] = fn;
        } else if (has_attrs) {
            const Token *tk = peek(&p);
            fl_error(p.file, tk->line, tk->col, "Attributes can only precede 'fn', 'extern fn', 'global', 'raw struct', or 'raw union'");
            fl_attrs_free(&attrs);
            fl_program_free(prog);
            return NULL;
        } else if (check(&p, TOK_KW_IMPORT)) {
            if (!parse_import_decl(&p, prog)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (tok_is_ident_kw(peek(&p), "type") && peek_n(&p, 1)->kind == TOK_IDENT && peek_n(&p, 2)->kind == TOK_EQ) {
            if (!parse_type_alias_decl(&p, prog)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (check(&p, TOK_KW_CONST)) {
            if (!parse_const_decl(&p, prog)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (check(&p, TOK_KW_ENUM)) {
            if (!parse_enum_decl(&p, prog)) {
                fl_program_free(prog);
                return NULL;
            }
        } else if (tok_is_ident_kw(peek(&p), "static_assert")) {
            const Token *sat = advance(&p);
            Expr *cond = parse_expr(&p);
            if (!cond) { fl_program_free(prog); return NULL; }
            char *msg = NULL;
            if (match(&p, TOK_COMMA)) {
                msg = parse_plain_string(&p, "message string in 'static_assert'");
                if (!msg) { free_expr(cond); fl_program_free(prog); return NULL; }
            }
            if (!expect_stmt_end(&p)) { free_expr(cond); free(msg); fl_program_free(prog); return NULL; }
            if (prog->static_assert_count >= prog->static_assert_cap) {
                prog->static_assert_cap = prog->static_assert_cap == 0 ? 4 : prog->static_assert_cap * 2;
                prog->static_asserts = (StaticAssertDecl *)fl_realloc(prog->static_asserts, prog->static_assert_cap * sizeof(StaticAssertDecl));
            }
            StaticAssertDecl *sa = &prog->static_asserts[prog->static_assert_count++];
            sa->cond = cond;
            sa->msg = msg;
            sa->file = p.file;
            sa->line = sat->line;
            sa->col = sat->col;
        } else {
            Stmt *s = parse_stmt(&p);
            if (!s) {
                fl_program_free(prog);
                return NULL;
            }
            stmt_list_push(&prog->top_stmts, s);
        }
        skip_newlines(&p);
    }

    return prog;
}
