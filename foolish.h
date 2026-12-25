#ifndef FOOLISH_H
#define FOOLISH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Version & Diagnostics & Memory Helpers (implemented in main.c) ---- */

#define FOOLISH_VERSION "2.4.0"

void fl_source_register(const char *file, const char *src);
void fl_source_cache_clear(void);
void fl_diag_set_warnings(bool enabled, bool deny);
void fl_diag_reset_counts(void);
int fl_diag_warn_count(void);
bool fl_diag_had_error(void);
void fl_error(const char *file, int line, int col, const char *fmt, ...);
void fl_error_span(const char *file, int line, int col, size_t span, const char *fmt, ...);
void fl_warn(const char *file, int line, int col, const char *fmt, ...);
void fl_warn_span(const char *file, int line, int col, size_t span, const char *fmt, ...);
void *fl_malloc(size_t size);
void *fl_calloc(size_t count, size_t size);
void *fl_realloc(void *ptr, size_t size);
char *fl_strdup_n(const char *s, size_t n);

/* ---- Recursive Language Types ---- */

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef enum {
    TY_NONE = 0,
    TY_INT,         /* int64_t  */
    TY_I8,          /* int8_t   */
    TY_I16,         /* int16_t  */
    TY_I32,         /* int32_t  */
    TY_U8,          /* uint8_t  */
    TY_U16,         /* uint16_t */
    TY_U32,         /* uint32_t */
    TY_U64,         /* uint64_t */
    TY_FLOAT,       /* double   */
    TY_BOOL,        /* bool     */
    TY_STR,         /* const char * */
    TY_PTR,         /* void *   */
    TY_TPTR,        /* typed pointer *T */
    TY_FN,          /* function pointer fn(T1, T2) -> R */
    TY_TUPLE,       /* tuple (T1, T2, ...) (2..8 elems) */
    TY_ENUM,
    TY_STRUCT,      /* heap struct (reference semantics) */
    TY_RAW_STRUCT,  /* value struct (no heap, freestanding OK) */
    TY_IFACE,       /* v2.2 interface fat pointer { FlObj *obj; const FlI_* *vtbl; } */
    TY_LIST,        /* dynamic list T[] */
    TY_FIXED_ARR,   /* fixed-size array [T; N] */
    TY_MAP,         /* map[K, V] */
    TY_JSON,        /* Json (FTM-managed RFC 8259 value) */
    TY_THREAD,      /* Thread handle (hosted) */
    TY_MUTEX        /* Mutex handle (hosted) */
} TypeKind;

typedef struct Type Type;

typedef enum {
    FL_TARGET_HOST = 0,
    FL_TARGET_UEFI_X64,
    FL_TARGET_ELF_X64,
    FL_TARGET_CUSTOM
} FlTargetKind;

typedef enum {
    FL_ABI_DEFAULT = 0,
    FL_ABI_MS,
    FL_ABI_SYSV
} FlAbi;

typedef struct {
    FlAbi abi;
    uint64_t align;
    Expr *align_expr;
    bool has_align;
    char *section;
    char *export_name;
    bool noreturn;
    bool used;
    bool is_test;
    const char *file;
    int line;
    int col;
} FlAttrs;

typedef enum {
    ASM_OP_OUT = 0,
    ASM_OP_INOUT,
    ASM_OP_IN
} AsmOpKind;

typedef struct {
    AsmOpKind kind;
    char *constraint;
    Expr *expr;
} AsmOperand;

struct Type {
    TypeKind kind;
    char *name;          /* for TY_ENUM / TY_STRUCT / TY_RAW_STRUCT / unresolved alias */
    Type *key;           /* for TY_MAP */
    Type *elem;          /* for TY_LIST / TY_FIXED_ARR / TY_TPTR / TY_MAP val / TY_FN ret */
    size_t arr_len;      /* resolved N for TY_FIXED_ARR */
    Expr *arr_len_expr;  /* unresolved length expr for TY_FIXED_ARR (owned if set) */
    Type **params;       /* for TY_FN params or TY_TUPLE elements */
    size_t param_count;  /* for TY_FN param count or TY_TUPLE element count */
    Type **type_args;    /* for generic type instantiation Name[A, B] */
    size_t type_arg_count;
    FlAbi abi;           /* for TY_FN */
};

Type *fl_type_prim(TypeKind kind);
Type *fl_type_named(TypeKind kind, const char *name);
Type *fl_type_tptr(Type *elem);
Type *fl_type_fn(Type **params, size_t param_count, Type *ret);
Type *fl_type_tuple(Type **elems, size_t count);
Type *fl_type_list(Type *elem);
Type *fl_type_fixed_arr(Type *elem, Expr *len_expr, size_t resolved_len);
Type *fl_type_map(Type *key, Type *val);
Type *fl_type_clone(const Type *t);
void fl_type_free(Type *t);
bool fl_type_eq(const Type *a, const Type *b);
char *fl_type_to_str(const Type *t);

/* ---- Lexer ---- */

typedef enum {
    TOK_EOF = 0,
    TOK_NEWLINE,

    TOK_INT,
    TOK_FLOAT,
    TOK_STRING,
    TOK_U16_STRING,
    TOK_IDENT,

    /* Keywords */
    TOK_KW_INT,
    TOK_KW_I8,
    TOK_KW_I16,
    TOK_KW_I32,
    TOK_KW_U8,
    TOK_KW_U16,
    TOK_KW_U32,
    TOK_KW_U64,
    TOK_KW_FLOAT,
    TOK_KW_BOOL,
    TOK_KW_STR,
    TOK_KW_PTR,
    TOK_KW_NULL,
    TOK_KW_MAP,
    TOK_KW_TRUE,
    TOK_KW_FALSE,
    TOK_KW_AND,
    TOK_KW_OR,
    TOK_KW_NOT,
    TOK_KW_AS,
    TOK_KW_SHOW,
    TOK_KW_ASK,
    TOK_KW_LABEL,
    TOK_KW_GOTO,
    TOK_KW_STOP,
    TOK_KW_IF,
    TOK_KW_ELSE,
    TOK_KW_END,
    TOK_KW_REPEAT,
    TOK_KW_FOR,
    TOK_KW_IN,
    TOK_KW_WHILE,
    TOK_KW_BREAK,
    TOK_KW_CONTINUE,
    TOK_KW_FN,
    TOK_KW_RETURN,
    TOK_KW_CONST,
    TOK_KW_GLOBAL,
    TOK_KW_EXTERN,
    TOK_KW_STRUCT,
    TOK_KW_ENUM,
    TOK_KW_MATCH,
    TOK_KW_CASE,
    TOK_KW_TRY,
    TOK_KW_CATCH,
    TOK_KW_THROW,
    TOK_KW_DEFER,
    TOK_KW_ASM,
    TOK_KW_ASSERT,
    TOK_KW_ZONE,
    TOK_KW_KEEP,
    TOK_KW_IMPORT,

    /* Operators & Punctuation */
    TOK_PLUS,
    TOK_MINUS,
    TOK_STAR,
    TOK_SLASH,
    TOK_PERCENT,
    TOK_AMP,
    TOK_PIPE,
    TOK_CARET,
    TOK_TILDE,
    TOK_SHL,
    TOK_SHR,
    TOK_EQ,
    TOK_PLUSEQ,
    TOK_MINUSEQ,
    TOK_STAREQ,
    TOK_SLASHEQ,
    TOK_PERCENTEQ,
    TOK_AMPEQ,
    TOK_PIPEEQ,
    TOK_CARETEQ,
    TOK_SHLEQ,
    TOK_SHREQ,
    TOK_EQEQ,
    TOK_NEQ,
    TOK_LT,
    TOK_LE,
    TOK_GT,
    TOK_GE,
    TOK_ARROW,
    TOK_DOTDOT,
    TOK_DOT,
    TOK_COLON,
    TOK_SEMI,
    TOK_COMMA,
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACKET,
    TOK_RBRACKET,
    TOK_AT
} TokKind;

typedef struct {
    TokKind kind;
    const char *start;
    size_t len;
    int line;
    int col;
    uint64_t int_val;
    bool int_is_u64;
    bool int_is_char;
    bool is_multiline;
    double float_val;
} Token;

typedef struct {
    Token *items;
    size_t count;
    size_t cap;
} TokenList;

bool fl_lex(const char *file, const char *src, TokenList *out);
bool fl_lex_at(const char *file, const char *src, int start_line, int start_col, TokenList *out);
void fl_tokens_free(TokenList *list);
const char *fl_tok_name(TokKind kind);

/* ---- AST ---- */

typedef struct {
    bool is_expr;
    char *text;
    size_t len;
    Expr *expr;
    int line;
    int col;
} StrPart;

typedef struct Param Param;

typedef enum {
    EXPR_INT = 0,
    EXPR_FLOAT,
    EXPR_BOOL,
    EXPR_NULL,
    EXPR_STRING,
    EXPR_U16_STRING,
    EXPR_IDENT,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_CAST,
    EXPR_IS,
    EXPR_SIZEOF,
    EXPR_CALL,
    EXPR_CALL_EXPR,
    EXPR_TUPLE,
    EXPR_LIST,
    EXPR_INDEX,
    EXPR_FIELD,
    EXPR_METHOD_CALL,
    EXPR_ZONE,
    EXPR_LAMBDA
} ExprKind;

typedef struct {
    Stmt **items;
    size_t count;
    size_t cap;
} StmtList;

struct Expr {
    ExprKind kind;
    const char *file;
    int line;
    int col;
    union {
        struct {
            uint64_t val;
            bool is_u64;
            bool is_char;
        } int_lit;
        double float_val;
        bool bool_val;
        struct {
            StrPart *parts;
            size_t part_count;
            bool has_interp;
        } str;
        struct {
            uint16_t *units;
            size_t unit_count;
        } u16_str;
        char *ident;
        struct {
            TokKind op;
            Expr *operand;
        } unary;
        struct {
            TokKind op;
            Expr *left;
            Expr *right;
        } binary;
        struct {
            Expr *expr;
            Type *target_type;
        } cast;
        struct {
            Expr *expr;
            Type *target_type;
        } is_expr;
        struct {
            Type *target_type;
        } sizeof_expr;
        struct {
            char *name;
            Type **type_args;
            size_t type_arg_count;
            Expr **args;
            size_t arg_count;
        } call;
        struct {
            Expr *callee;
            Expr **args;
            size_t arg_count;
        } call_expr;
        struct {
            Expr **items;
            size_t item_count;
        } tuple;
        struct {
            Expr **items;
            size_t item_count;
        } list;
        struct {
            Expr *target;
            Expr *index;
        } index;
        struct {
            Expr *target;
            char *field;
        } field;
        struct {
            Expr *target;
            char *method;
            Expr **args;
            size_t arg_count;
        } mcall;
        struct {
            StmtList body;
        } zone_expr;
        struct {
            Param *params;
            size_t param_count;
            Type *ret_type;
            StmtList body;
        } lambda;
    } as;
};

typedef struct {
    Expr *cond;
    StmtList body;
    int line;
    int col;
} IfBranch;

typedef struct {
    Expr *pattern;
    StmtList body;
    int line;
    int col;
} MatchCase;

typedef enum {
    STMT_VAR_DECL = 0,
    STMT_ASSIGN,
    STMT_COMPOUND_ASSIGN,
    STMT_LVALUE_ASSIGN,
    STMT_TUPLE_UNPACK,
    STMT_SHOW,
    STMT_ASK,
    STMT_LABEL,
    STMT_GOTO,
    STMT_STOP,
    STMT_RETURN,
    STMT_BREAK,
    STMT_CONTINUE,
    STMT_IF,
    STMT_MATCH,
    STMT_TRY,
    STMT_THROW,
    STMT_DEFER,
    STMT_ASM,
    STMT_ASSERT,
    STMT_STATIC_ASSERT,
    STMT_ZONE,
    STMT_KEEP,
    STMT_REPEAT,
    STMT_FOR,
    STMT_WHILE,
    STMT_EXPR
} StmtKind;

struct Stmt {
    StmtKind kind;
    const char *file;
    int line;
    int col;
    union {
        struct {
            char *name;
            Type *ann_type;
            Expr *init;
        } var_decl;
        struct {
            char *name;
            Expr *value;
        } assign;
        struct {
            Expr *target; /* EXPR_IDENT, EXPR_FIELD, or EXPR_INDEX */
            TokKind op;   /* TOK_PLUS, TOK_MINUS, ..., TOK_SHR */
            Expr *value;
        } compound;
        struct {
            Expr *target;
            Expr *value;
        } lvalue_assign;
        struct {
            char **names;
            int *name_lines;
            int *name_cols;
            size_t name_count;
            Expr *value;
        } unpack;
        struct {
            Expr *value;
        } show;
        struct {
            char *name;
        } ask;
        struct {
            char *name;
        } label;
        struct {
            char *name;
        } goto_stmt;
        struct {
            Expr *value;
        } ret;
        struct {
            IfBranch *branches;
            size_t branch_count;
            StmtList else_body;
            bool has_else;
        } if_stmt;
        struct {
            Expr *subject;
            MatchCase *cases;
            size_t case_count;
            StmtList else_body;
            bool has_else;
        } match_stmt;
        struct {
            StmtList try_body;
            bool has_catch;
            char *err_var;
            int err_line;
            int err_col;
            StmtList catch_body;
            bool has_finally;
            StmtList finally_body;
        } try_stmt;
        struct {
            Expr *value;
        } throw_stmt;
        struct {
            Stmt *stmt;
        } defer_stmt;
        struct {
            char *instr;
            AsmOperand *operands;
            size_t operand_count;
            char **clobbers;
            size_t clobber_count;
            bool extended;
        } asm_stmt;
        struct {
            Expr *cond;
            Expr *msg; /* optional */
        } assert_stmt;
        struct {
            Expr *cond;
            char *msg; /* optional */
        } static_assert_stmt;
        struct {
            StmtList body;
        } zone_stmt;
        struct {
            Expr *value;
        } keep_stmt;
        struct {
            Expr *count;
            StmtList body;
        } repeat_stmt;
        struct {
            char *idx_var; /* optional: for i, x in items */
            int idx_line;
            int idx_col;
            char *var;
            int var_line;
            int var_col;
            bool is_each;
            Expr *start;
            Expr *end;
            Expr *step; /* optional, NULL means +1 */
            StmtList body;
        } for_stmt;
        struct {
            Expr *cond;
            StmtList body;
        } while_stmt;
        struct {
            Expr *expr;
        } expr_stmt;
    } as;
};

struct Param {
    char *name;
    Type *type;
    int line;
    int col;
};

typedef struct {
    char *name;
    char **type_params;
    size_t type_param_count;
    Param *params;
    size_t param_count;
    Type *ret_type;
    StmtList body;
    bool is_internal;
    FlAttrs attrs;
    const char *file;
    int line;
    int col;
} FuncDecl;

typedef struct {
    char *name;
    char *header;
    Param *params;
    size_t param_count;
    Type *ret_type;
    FlAttrs attrs;
    const char *file;
    int line;
    int col;
} ExternDecl;

typedef struct {
    char *name;
    Type *ann_type;
    Expr *value;
    const char *file;
    int line;
    int col;
} ConstDecl;

typedef struct {
    char *name;
    Type *ann_type; /* NULL if inferred */
    Expr *init;     /* NULL if zero-initialized */
    FlAttrs attrs;
    const char *file;
    int line;
    int col;
} GlobalDecl;

typedef struct {
    char *name;
    Type *type;
    bool is_weak;
    int line;
    int col;
} FieldDecl;

typedef struct {
    Expr *cond;
    char *msg; /* optional */
    const char *file;
    int line;
    int col;
} StaticAssertDecl;

typedef struct {
    char *name;
    char *base_name;
    char **ifaces;
    size_t iface_count;
    bool is_raw;
    bool is_packed;
    bool is_union;
    char **type_params;
    size_t type_param_count;
    char *gen_template_name;
    Type **gen_type_args;
    size_t gen_type_arg_count;
    FieldDecl *fields;
    size_t field_count;
    FuncDecl *methods;
    size_t method_count;
    StaticAssertDecl *static_asserts;
    size_t static_assert_count;
    FlAttrs attrs;
    const char *file;
    int line;
    int col;
} StructDecl;

typedef struct {
    char *name;
    int line;
    int col;
} EnumVariant;

typedef struct {
    char *name;
    EnumVariant *variants;
    size_t variant_count;
    const char *file;
    int line;
    int col;
} EnumDecl;

typedef struct {
    char *name;
    Type *target;
    const char *file;
    int line;
    int col;
} TypeAliasDecl;

typedef struct {
    char *path;
    const char *file;
    int line;
    int col;
} ImportDecl;

typedef struct {
    ImportDecl *imports;
    size_t import_count;
    size_t import_cap;

    TypeAliasDecl *aliases;
    size_t alias_count;
    size_t alias_cap;

    ConstDecl *consts;
    size_t const_count;
    size_t const_cap;

    GlobalDecl *globals;
    size_t global_count;
    size_t global_cap;

    ExternDecl *externs;
    size_t extern_count;
    size_t extern_cap;

    EnumDecl *enums;
    size_t enum_count;
    size_t enum_cap;

    StructDecl *structs;
    size_t struct_count;
    size_t struct_cap;

    struct {
        char *name;
        FuncDecl *methods;
        size_t method_count;
        const char *file;
        int line;
        int col;
    } *ifaces;
    size_t iface_count;
    size_t iface_cap;

    FuncDecl *funcs;
    size_t func_count;
    size_t func_cap;

    StaticAssertDecl *static_asserts;
    size_t static_assert_count;
    size_t static_assert_cap;

    StmtList init_stmts;
    StmtList top_stmts;
} Program;

/* ---- Parser ---- */

Program *fl_parse(const char *file, const TokenList *tokens);
void fl_program_free(Program *prog);
void fl_expr_free(Expr *e);
void fl_stmt_free(Stmt *s);
void fl_attrs_free(FlAttrs *a);
FlAttrs fl_attrs_clone(const FlAttrs *a);
void fl_func_free(FuncDecl *fn);
void fl_struct_free(StructDecl *st);
Expr *fl_expr_clone(const Expr *e);
Stmt *fl_stmt_clone(const Stmt *s);
StmtList fl_stmt_list_clone(const StmtList *src);
FuncDecl fl_func_clone(const FuncDecl *fn);
StructDecl fl_struct_clone(const StructDecl *st);

/* ---- Code Generator ---- */

char *fl_codegen(const char *file, const Program *prog, bool freestanding,
                 FlTargetKind target_kind, bool *out_need_math, bool *out_need_threads);
char *fl_codegen_ex(const char *file, const Program *prog, bool freestanding,
                    FlTargetKind target_kind, bool test_mode,
                    bool *out_need_math, bool *out_need_threads, size_t *out_test_count);

#endif /* FOOLISH_H */
