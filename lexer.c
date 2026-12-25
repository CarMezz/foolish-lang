#include "foolish.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void push_tok(TokenList *list, Token tok) {
    if (list->count >= list->cap) {
        size_t new_cap = list->cap == 0 ? 64 : list->cap * 2;
        list->items = (Token *)fl_realloc(list->items, new_cap * sizeof(Token));
        list->cap = new_cap;
    }
    list->items[list->count++] = tok;
}

static bool match_kw(const char *s, size_t len, const char *kw) {
    return strlen(kw) == len && memcmp(s, kw, len) == 0;
}

static TokKind keyword_kind(const char *s, size_t len) {
    switch (s[0]) {
    case 'a':
        if (match_kw(s, len, "and")) return TOK_KW_AND;
        if (match_kw(s, len, "as")) return TOK_KW_AS;
        if (match_kw(s, len, "ask")) return TOK_KW_ASK;
        if (match_kw(s, len, "asm")) return TOK_KW_ASM;
        if (match_kw(s, len, "assert")) return TOK_KW_ASSERT;
        break;
    case 'b':
        if (match_kw(s, len, "bool")) return TOK_KW_BOOL;
        if (match_kw(s, len, "break")) return TOK_KW_BREAK;
        break;
    case 'c':
        if (match_kw(s, len, "case")) return TOK_KW_CASE;
        if (match_kw(s, len, "catch")) return TOK_KW_CATCH;
        if (match_kw(s, len, "const")) return TOK_KW_CONST;
        if (match_kw(s, len, "continue")) return TOK_KW_CONTINUE;
        break;
    case 'd':
        if (match_kw(s, len, "defer")) return TOK_KW_DEFER;
        break;
    case 'e':
        if (match_kw(s, len, "else")) return TOK_KW_ELSE;
        if (match_kw(s, len, "end")) return TOK_KW_END;
        if (match_kw(s, len, "enum")) return TOK_KW_ENUM;
        if (match_kw(s, len, "extern")) return TOK_KW_EXTERN;
        break;
    case 'f':
        if (match_kw(s, len, "false")) return TOK_KW_FALSE;
        if (match_kw(s, len, "float")) return TOK_KW_FLOAT;
        if (match_kw(s, len, "fn")) return TOK_KW_FN;
        if (match_kw(s, len, "for")) return TOK_KW_FOR;
        break;
    case 'g':
        if (match_kw(s, len, "global")) return TOK_KW_GLOBAL;
        if (match_kw(s, len, "goto")) return TOK_KW_GOTO;
        break;
    case 'i':
        if (match_kw(s, len, "i8")) return TOK_KW_I8;
        if (match_kw(s, len, "i16")) return TOK_KW_I16;
        if (match_kw(s, len, "i32")) return TOK_KW_I32;
        if (match_kw(s, len, "if")) return TOK_KW_IF;
        if (match_kw(s, len, "import")) return TOK_KW_IMPORT;
        if (match_kw(s, len, "in")) return TOK_KW_IN;
        if (match_kw(s, len, "int")) return TOK_KW_INT;
        break;
    case 'k':
        if (match_kw(s, len, "keep")) return TOK_KW_KEEP;
        break;
    case 'l':
        if (match_kw(s, len, "label")) return TOK_KW_LABEL;
        break;
    case 'm':
        if (match_kw(s, len, "map")) return TOK_KW_MAP;
        if (match_kw(s, len, "match")) return TOK_KW_MATCH;
        break;
    case 'n':
        if (match_kw(s, len, "not")) return TOK_KW_NOT;
        if (match_kw(s, len, "null")) return TOK_KW_NULL;
        break;
    case 'o':
        if (match_kw(s, len, "or")) return TOK_KW_OR;
        break;
    case 'p':
        if (match_kw(s, len, "ptr")) return TOK_KW_PTR;
        break;
    case 'r':
        if (match_kw(s, len, "repeat")) return TOK_KW_REPEAT;
        if (match_kw(s, len, "return")) return TOK_KW_RETURN;
        break;
    case 's':
        if (match_kw(s, len, "show")) return TOK_KW_SHOW;
        if (match_kw(s, len, "stop")) return TOK_KW_STOP;
        if (match_kw(s, len, "str")) return TOK_KW_STR;
        if (match_kw(s, len, "struct")) return TOK_KW_STRUCT;
        break;
    case 't':
        if (match_kw(s, len, "throw")) return TOK_KW_THROW;
        if (match_kw(s, len, "true")) return TOK_KW_TRUE;
        if (match_kw(s, len, "try")) return TOK_KW_TRY;
        break;
    case 'u':
        if (match_kw(s, len, "u8")) return TOK_KW_U8;
        if (match_kw(s, len, "u16")) return TOK_KW_U16;
        if (match_kw(s, len, "u32")) return TOK_KW_U32;
        if (match_kw(s, len, "u64")) return TOK_KW_U64;
        break;
    case 'w':
        if (match_kw(s, len, "while")) return TOK_KW_WHILE;
        break;
    case 'z':
        if (match_kw(s, len, "zone")) return TOK_KW_ZONE;
        break;
    default:
        break;
    }
    return TOK_IDENT;
}

const char *fl_tok_name(TokKind kind) {
    switch (kind) {
    case TOK_EOF:         return "end of file";
    case TOK_NEWLINE:     return "newline";
    case TOK_INT:         return "integer";
    case TOK_FLOAT:       return "float";
    case TOK_STRING:      return "string";
    case TOK_U16_STRING:  return "UTF-16 string";
    case TOK_IDENT:       return "identifier";
    case TOK_KW_INT:      return "'int'";
    case TOK_KW_I8:       return "'i8'";
    case TOK_KW_I16:      return "'i16'";
    case TOK_KW_I32:      return "'i32'";
    case TOK_KW_U8:       return "'u8'";
    case TOK_KW_U16:      return "'u16'";
    case TOK_KW_U32:      return "'u32'";
    case TOK_KW_U64:      return "'u64'";
    case TOK_KW_FLOAT:    return "'float'";
    case TOK_KW_BOOL:     return "'bool'";
    case TOK_KW_STR:      return "'str'";
    case TOK_KW_PTR:      return "'ptr'";
    case TOK_KW_NULL:     return "'null'";
    case TOK_KW_MAP:      return "'map'";
    case TOK_KW_TRUE:     return "'true'";
    case TOK_KW_FALSE:    return "'false'";
    case TOK_KW_AND:      return "'and'";
    case TOK_KW_OR:       return "'or'";
    case TOK_KW_NOT:      return "'not'";
    case TOK_KW_AS:       return "'as'";
    case TOK_KW_SHOW:     return "'show'";
    case TOK_KW_ASK:      return "'ask'";
    case TOK_KW_LABEL:    return "'label'";
    case TOK_KW_GOTO:     return "'goto'";
    case TOK_KW_STOP:     return "'stop'";
    case TOK_KW_IF:       return "'if'";
    case TOK_KW_ELSE:     return "'else'";
    case TOK_KW_END:      return "'end'";
    case TOK_KW_REPEAT:   return "'repeat'";
    case TOK_KW_FOR:      return "'for'";
    case TOK_KW_IN:       return "'in'";
    case TOK_KW_WHILE:    return "'while'";
    case TOK_KW_BREAK:    return "'break'";
    case TOK_KW_CONTINUE: return "'continue'";
    case TOK_KW_FN:       return "'fn'";
    case TOK_KW_RETURN:   return "'return'";
    case TOK_KW_CONST:    return "'const'";
    case TOK_KW_GLOBAL:   return "'global'";
    case TOK_KW_EXTERN:   return "'extern'";
    case TOK_KW_STRUCT:   return "'struct'";
    case TOK_KW_ENUM:     return "'enum'";
    case TOK_KW_MATCH:    return "'match'";
    case TOK_KW_CASE:     return "'case'";
    case TOK_KW_TRY:      return "'try'";
    case TOK_KW_CATCH:    return "'catch'";
    case TOK_KW_THROW:    return "'throw'";
    case TOK_KW_DEFER:    return "'defer'";
    case TOK_KW_ASM:      return "'asm'";
    case TOK_KW_ASSERT:   return "'assert'";
    case TOK_KW_ZONE:     return "'zone'";
    case TOK_KW_KEEP:     return "'keep'";
    case TOK_KW_IMPORT:   return "'import'";
    case TOK_PLUS:        return "'+'";
    case TOK_MINUS:       return "'-'";
    case TOK_STAR:        return "'*'";
    case TOK_SLASH:       return "'/'";
    case TOK_PERCENT:     return "'%'";
    case TOK_AMP:         return "'&'";
    case TOK_PIPE:        return "'|'";
    case TOK_CARET:       return "'^'";
    case TOK_TILDE:       return "'~'";
    case TOK_SHL:         return "'<<'";
    case TOK_SHR:         return "'>>'";
    case TOK_EQ:          return "'='";
    case TOK_PLUSEQ:      return "'+='";
    case TOK_MINUSEQ:     return "'-='";
    case TOK_STAREQ:      return "'*='";
    case TOK_SLASHEQ:     return "'/='";
    case TOK_PERCENTEQ:   return "'%='";
    case TOK_AMPEQ:       return "'&='";
    case TOK_PIPEEQ:      return "'|='";
    case TOK_CARETEQ:     return "'^='";
    case TOK_SHLEQ:       return "'<<='";
    case TOK_SHREQ:       return "'>>='";
    case TOK_EQEQ:        return "'=='";
    case TOK_NEQ:         return "'!='";
    case TOK_LT:          return "'<'";
    case TOK_LE:          return "'<='";
    case TOK_GT:          return "'>'";
    case TOK_GE:          return "'>='";
    case TOK_ARROW:       return "'->'";
    case TOK_DOTDOT:      return "'..'";
    case TOK_DOT:         return "'.'";
    case TOK_COLON:       return "':'";
    case TOK_SEMI:        return "';'";
    case TOK_COMMA:       return "','";
    case TOK_LPAREN:      return "'('";
    case TOK_RPAREN:      return "')'";
    case TOK_LBRACKET:    return "'['";
    case TOK_RBRACKET:    return "']'";
    case TOK_AT:          return "'@'";
    }
    return "token";
}

static bool scan_string_body(const char *file, const char **pp, int *line, int *col,
                             int str_line, int str_col, bool multiline) {
    const char *p = *pp;
    int brace_depth = 0;
    int open_brace_line = *line;
    int open_brace_col = *col;

    while (*p != '\0') {
        if (*p == '\n' || *p == '\r') {
            if (!multiline && brace_depth == 0) break;
            if (!multiline) break;
            if (*p == '\r' && p[1] == '\n') p += 2;
            else p++;
            (*line)++;
            *col = 1;
            continue;
        }
        if (brace_depth == 0) {
            if (*p == '\\') {
                p++; (*col)++;
                if (*p == '\0') break;
                if (*p == '\n' || *p == '\r') {
                    if (!multiline) break;
                    if (*p == '\r' && p[1] == '\n') p += 2;
                    else p++;
                    (*line)++;
                    *col = 1;
                    continue;
                }
                p++; (*col)++;
                continue;
            }
            if (*p == '{') {
                if (p[1] == '{') { p += 2; *col += 2; continue; }
                open_brace_line = *line;
                open_brace_col = *col;
                brace_depth = 1;
                p++; (*col)++;
                continue;
            }
            if (*p == '}') {
                if (p[1] == '}') { p += 2; *col += 2; continue; }
                p++; (*col)++;
                continue;
            }
            if (multiline) {
                if (p[0] == '"' && p[1] == '"' && p[2] == '"') {
                    p += 3; *col += 3;
                    *pp = p;
                    return true;
                }
                p++; (*col)++;
                continue;
            }
            if (*p == '"') {
                p++; (*col)++;
                *pp = p;
                return true;
            }
            p++; (*col)++;
        } else {
            if (*p == '"') {
                int inner_line = *line;
                int inner_col = *col;
                bool inner_ml = (p[1] == '"' && p[2] == '"');
                if (inner_ml) { p += 3; *col += 3; }
                else { p++; (*col)++; }
                if (!scan_string_body(file, &p, line, col, inner_line, inner_col, inner_ml)) {
                    *pp = p;
                    return false;
                }
                continue;
            }
            if (*p == '{') { brace_depth++; p++; (*col)++; continue; }
            if (*p == '}') { brace_depth--; p++; (*col)++; continue; }
            p++; (*col)++;
        }
    }

    *pp = p;
    if (brace_depth > 0) fl_error(file, open_brace_line, open_brace_col, "Unclosed '{' in string interpolation");
    else fl_error(file, str_line, str_col, multiline ? "Unterminated multiline string literal" : "Unterminated string literal");
    return false;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool fl_lex(const char *file, const char *src, TokenList *out) {
    return fl_lex_at(file, src, 1, 1, out);
}

bool fl_lex_at(const char *file, const char *src, int start_line, int start_col, TokenList *out) {
    out->items = NULL;
    out->count = 0;
    out->cap = 0;

    const char *p = src;
    int line = start_line;
    int col = start_col;

    if (start_line == 1 && start_col == 1 &&
        (unsigned char)p[0] == 0xEF &&
        (unsigned char)p[1] == 0xBB &&
        (unsigned char)p[2] == 0xBF) {
        p += 3;
    }

    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;

        if (c == ' ' || c == '\t' || c == '\v' || c == '\f') {
            p++; col++;
            continue;
        }

        if (c == '#') {
            while (*p != '\0' && *p != '\n' && *p != '\r') { p++; col++; }
            continue;
        }

        if (c == '\n' || c == '\r') {
            int tok_line = line, tok_col = col;
            if (c == '\r' && p[1] == '\n') p += 2;
            else p++;
            line++; col = 1;
            if (out->count > 0 && out->items[out->count - 1].kind != TOK_NEWLINE) {
                Token t = {0};
                t.kind = TOK_NEWLINE;
                t.start = p;
                t.line = tok_line;
                t.col = tok_col;
                push_tok(out, t);
            }
            continue;
        }

        /* Char literals: 'A', '\n', '\0', '\\', '\'', '\"', '\t', '\r' (type u8) */
        if (c == '\'') {
            const char *start = p;
            int s_line = line, s_col = col;
            p++; col++;
            if (*p == '\0' || *p == '\n' || *p == '\r') {
                fl_error(file, s_line, s_col, "Unterminated character literal");
                fl_tokens_free(out);
                return false;
            }
            if (*p == '\'') {
                fl_error(file, s_line, s_col, "Empty character literal");
                fl_tokens_free(out);
                return false;
            }
            uint8_t byte_val = 0;
            if (*p == '\\') {
                p++; col++;
                switch (*p) {
                case 'n':  byte_val = '\n'; break;
                case 't':  byte_val = '\t'; break;
                case 'r':  byte_val = '\r'; break;
                case '0':  byte_val = '\0'; break;
                case '\\': byte_val = '\\'; break;
                case '\'': byte_val = '\''; break;
                case '"':  byte_val = '"';  break;
                default:
                    fl_error(file, s_line, col - 1, "Unknown escape sequence '\\%c' in char literal", *p);
                    fl_tokens_free(out);
                    return false;
                }
                p++; col++;
            } else {
                byte_val = (uint8_t)(unsigned char)*p;
                p++; col++;
            }
            if (*p != '\'') {
                fl_error(file, s_line, s_col, "Expected closing '\'' in character literal");
                fl_tokens_free(out);
                return false;
            }
            p++; col++;
            Token t = {0};
            t.kind = TOK_INT;
            t.start = start;
            t.len = (size_t)(p - start);
            t.line = s_line;
            t.col = s_col;
            t.int_val = byte_val;
            t.int_is_u64 = false;
            t.int_is_char = true;
            push_tok(out, t);
            continue;
        }

        if (c == '"') {
            const char *start = p;
            int s_line = line, s_col = col;
            bool multiline = (p[1] == '"' && p[2] == '"');
            if (multiline) { p += 3; col += 3; }
            else { p++; col++; }
            if (!scan_string_body(file, &p, &line, &col, s_line, s_col, multiline)) {
                fl_tokens_free(out);
                return false;
            }
            Token t = {0};
            t.kind = TOK_STRING;
            t.start = start;
            t.len = (size_t)(p - start);
            t.line = s_line;
            t.col = s_col;
            t.is_multiline = multiline;
            push_tok(out, t);
            continue;
        }

        /* Hex (0x...) and binary (0b...) integer literals */
        if (c == '0' && (p[1] == 'x' || p[1] == 'X' || p[1] == 'b' || p[1] == 'B')) {
            const char *start = p;
            int start_line_n = line, start_col_n = col;
            bool is_hex = (p[1] == 'x' || p[1] == 'X');
            uint64_t base = is_hex ? 16 : 2;
            p += 2; col += 2;

            uint64_t val = 0;
            size_t digits = 0;
            bool last_underscore = false;

            while (*p != '\0') {
                if (*p == '_') {
                    if (digits == 0 || last_underscore) {
                        fl_error(file, line, col, "Invalid '_' in %s literal", is_hex ? "hex" : "binary");
                        fl_tokens_free(out);
                        return false;
                    }
                    last_underscore = true;
                    p++; col++;
                    continue;
                }
                int d = is_hex ? hex_val(*p) : ((*p == '0' || *p == '1') ? (*p - '0') : -1);
                if (d < 0) break;
                if (val > (UINT64_MAX - (uint64_t)d) / base) {
                    fl_error(file, start_line_n, start_col_n, "%s literal out of 64-bit range", is_hex ? "Hex" : "Binary");
                    fl_tokens_free(out);
                    return false;
                }
                val = val * base + (uint64_t)d;
                digits++;
                last_underscore = false;
                p++; col++;
            }

            if (digits == 0 || last_underscore) {
                fl_error(file, start_line_n, start_col_n, "Malformed %s literal", is_hex ? "hex" : "binary");
                fl_tokens_free(out);
                return false;
            }
            if (isalnum((unsigned char)*p) || *p == '_') {
                fl_error(file, start_line_n, start_col_n, "Invalid digit in %s literal", is_hex ? "hex" : "binary");
                fl_tokens_free(out);
                return false;
            }

            Token t = {0};
            t.kind = TOK_INT;
            t.start = start;
            t.len = (size_t)(p - start);
            t.line = start_line_n;
            t.col = start_col_n;
            t.int_val = val;
            t.int_is_u64 = (val > (uint64_t)INT64_MAX);
            push_tok(out, t);
            continue;
        }

        if (isdigit(c)) {
            const char *start = p;
            int start_line_n = line, start_col_n = col;
            bool is_float = false;

            while (isdigit((unsigned char)*p)) { p++; col++; }

            bool after_dot = (out->count > 0 && out->items[out->count - 1].kind == TOK_DOT);
            if (!after_dot && p[0] == '.' && isdigit((unsigned char)p[1])) {
                is_float = true;
                p++; col++;
                while (isdigit((unsigned char)*p)) { p++; col++; }
            }

            if (!after_dot && (*p == 'e' || *p == 'E')) {
                is_float = true;
                p++; col++;
                if (*p == '+' || *p == '-') { p++; col++; }
                if (!isdigit((unsigned char)*p)) {
                    fl_error(file, line, col, "Malformed exponent in float literal");
                    fl_tokens_free(out);
                    return false;
                }
                while (isdigit((unsigned char)*p)) { p++; col++; }
            }

            if (isalpha((unsigned char)*p) || *p == '_') {
                fl_error(file, start_line_n, start_col_n, "Invalid numeric literal");
                fl_tokens_free(out);
                return false;
            }
            if (!after_dot && *p == '.' && p[1] != '.') {
                fl_error(file, start_line_n, start_col_n, "Invalid '.' in numeric literal");
                fl_tokens_free(out);
                return false;
            }

            size_t len = (size_t)(p - start);
            char *tmp = fl_strdup_n(start, len);
            Token t = {0};
            t.start = start;
            t.len = len;
            t.line = start_line_n;
            t.col = start_col_n;

            if (is_float) {
                char *end = NULL;
                errno = 0;
                double v = strtod(tmp, &end);
                if (errno == ERANGE || end != tmp + len) {
                    free(tmp);
                    fl_error(file, start_line_n, start_col_n, "Float literal out of range");
                    fl_tokens_free(out);
                    return false;
                }
                t.kind = TOK_FLOAT;
                t.float_val = v;
            } else {
                char *end = NULL;
                errno = 0;
                unsigned long long v = strtoull(tmp, &end, 10);
                if (errno == ERANGE || end != tmp + len || v > (unsigned long long)INT64_MAX) {
                    free(tmp);
                    fl_error(file, start_line_n, start_col_n, "Integer literal out of 64-bit signed range");
                    fl_tokens_free(out);
                    return false;
                }
                t.kind = TOK_INT;
                t.int_val = (uint64_t)v;
                t.int_is_u64 = false;
            }

            free(tmp);
            push_tok(out, t);
            continue;
        }

        /* UTF-16 string literals: u"..." */
        if (c == 'u' && p[1] == '"') {
            const char *start = p;
            int s_line = line, s_col = col;
            p += 2; col += 2;
            while (*p != '\0' && *p != '"' && *p != '\n' && *p != '\r') {
                if (*p == '\\') {
                    p++; col++;
                    if (*p == '\0' || *p == '\n' || *p == '\r') break;
                }
                p++; col++;
            }
            if (*p != '"') {
                fl_error(file, s_line, s_col, "Unterminated UTF-16 string literal");
                fl_tokens_free(out);
                return false;
            }
            p++; col++;
            Token t = {0};
            t.kind = TOK_U16_STRING;
            t.start = start;
            t.len = (size_t)(p - start);
            t.line = s_line;
            t.col = s_col;
            push_tok(out, t);
            continue;
        }

        if (isalpha(c) || c == '_') {
            const char *start = p;
            int start_line_n = line, start_col_n = col;
            while (isalnum((unsigned char)*p) || *p == '_') { p++; col++; }
            size_t len = (size_t)(p - start);
            Token t = {0};
            t.kind = keyword_kind(start, len);
            t.start = start;
            t.len = len;
            t.line = start_line_n;
            t.col = start_col_n;
            push_tok(out, t);
            continue;
        }

        {
            Token t = {0};
            t.start = p;
            t.line = line;
            t.col = col;

            switch (c) {
            case '~': t.kind = TOK_TILDE;    t.len = 1; p++; col++; break;
            case ':': t.kind = TOK_COLON;    t.len = 1; p++; col++; break;
            case ';': t.kind = TOK_SEMI;     t.len = 1; p++; col++; break;
            case ',': t.kind = TOK_COMMA;    t.len = 1; p++; col++; break;
            case '(': t.kind = TOK_LPAREN;   t.len = 1; p++; col++; break;
            case ')': t.kind = TOK_RPAREN;   t.len = 1; p++; col++; break;
            case '[': t.kind = TOK_LBRACKET; t.len = 1; p++; col++; break;
            case ']': t.kind = TOK_RBRACKET; t.len = 1; p++; col++; break;
            case '@': t.kind = TOK_AT;       t.len = 1; p++; col++; break;

            case '+':
                if (p[1] == '=') { t.kind = TOK_PLUSEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_PLUS; t.len = 1; p++; col++; }
                break;

            case '-':
                if (p[1] == '>') { t.kind = TOK_ARROW; t.len = 2; p += 2; col += 2; }
                else if (p[1] == '=') { t.kind = TOK_MINUSEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_MINUS; t.len = 1; p++; col++; }
                break;

            case '*':
                if (p[1] == '=') { t.kind = TOK_STAREQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_STAR; t.len = 1; p++; col++; }
                break;

            case '/':
                if (p[1] == '=') { t.kind = TOK_SLASHEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_SLASH; t.len = 1; p++; col++; }
                break;

            case '%':
                if (p[1] == '=') { t.kind = TOK_PERCENTEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_PERCENT; t.len = 1; p++; col++; }
                break;

            case '^':
                if (p[1] == '=') { t.kind = TOK_CARETEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_CARET; t.len = 1; p++; col++; }
                break;

            case '=':
                if (p[1] == '=') { t.kind = TOK_EQEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_EQ; t.len = 1; p++; col++; }
                break;

            case '!':
                if (p[1] == '=') { t.kind = TOK_NEQ; t.len = 2; p += 2; col += 2; }
                else {
                    fl_error(file, line, col, "Unexpected character '!' (use 'not' for logical negation)");
                    fl_tokens_free(out);
                    return false;
                }
                break;

            case '<':
                if (p[1] == '<' && p[2] == '=') { t.kind = TOK_SHLEQ; t.len = 3; p += 3; col += 3; }
                else if (p[1] == '<') { t.kind = TOK_SHL; t.len = 2; p += 2; col += 2; }
                else if (p[1] == '=') { t.kind = TOK_LE; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_LT; t.len = 1; p++; col++; }
                break;

            case '>':
                if (p[1] == '>' && p[2] == '=') { t.kind = TOK_SHREQ; t.len = 3; p += 3; col += 3; }
                else if (p[1] == '>') { t.kind = TOK_SHR; t.len = 2; p += 2; col += 2; }
                else if (p[1] == '=') { t.kind = TOK_GE; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_GT; t.len = 1; p++; col++; }
                break;

            case '.':
                if (p[1] == '.') { t.kind = TOK_DOTDOT; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_DOT; t.len = 1; p++; col++; }
                break;

            case '&':
                if (p[1] == '&') {
                    fl_error(file, line, col, "Unexpected '&&' (use 'and' for logical AND)");
                    fl_tokens_free(out);
                    return false;
                }
                if (p[1] == '=') { t.kind = TOK_AMPEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_AMP; t.len = 1; p++; col++; }
                break;

            case '|':
                if (p[1] == '|') {
                    fl_error(file, line, col, "Unexpected '||' (use 'or' for logical OR)");
                    fl_tokens_free(out);
                    return false;
                }
                if (p[1] == '=') { t.kind = TOK_PIPEEQ; t.len = 2; p += 2; col += 2; }
                else { t.kind = TOK_PIPE; t.len = 1; p++; col++; }
                break;

            case '{':
            case '}':
                fl_error(file, line, col, "Unexpected '%c' (blocks end with 'end', braces are not used)", (char)c);
                fl_tokens_free(out);
                return false;

            default:
                if (isprint(c)) fl_error(file, line, col, "Unexpected character '%c'", (char)c);
                else fl_error(file, line, col, "Unexpected byte 0x%02X", (unsigned int)c);
                fl_tokens_free(out);
                return false;
            }

            push_tok(out, t);
        }
    }

    Token eof = {0};
    eof.kind = TOK_EOF;
    eof.start = p;
    eof.line = line;
    eof.col = col;
    push_tok(out, eof);
    return true;
}

void fl_tokens_free(TokenList *list) {
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}
