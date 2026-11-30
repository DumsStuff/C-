// c_aeolian.c - C Aeolian interpreter/VM (forked from Robert Swierczek's C4)
// Types: int, float (auto-promoted), string (GC'd), char, bool, void, fixed-size arrays
// Built-in I/O: print with {} placeholders, scan with target-type parsing
// Control flow: if/else, while (with break/continue), functions, return, #include "file.c"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
  TY_VOID = 0,
  TY_INT,
  TY_FLOAT,
  TY_STRING,
  TY_CHAR,
  TY_BOOL
} Type;

typedef struct GCStr {
  char *data;
  size_t len;
  int marked;
  int perm;
  struct GCStr *next;
} GCStr;

typedef struct {
  Type type;
  union {
    int64_t i;
    double f;
    GCStr *s;
    void *ptr;
  };
} Val;

// Tokens
enum {
  TK_EOF = 0,
  TK_NUM = 128,
  TK_FNUM,
  TK_STR,
  TK_CHR,
  TK_ID,
  // Keywords
  TK_INT,
  TK_FLOAT,
  TK_STRING,
  TK_CHAR,
  TK_BOOL,
  TK_VOID,
  TK_TRUE,
  TK_FALSE,
  TK_IF,
  TK_ELSE,
  TK_WHILE,
  TK_SWITCH,
  TK_CASE,
  TK_DEFAULT,
  TK_BREAK,
  TK_CONTINUE,
  TK_RETURN,
  TK_PRINT,
  TK_SCAN,
  // Operators (ordered roughly by precedence for climbing)
  TK_ASSIGN,
  TK_LOR,
  TK_LAN,
  TK_EQ,
  TK_NE,
  TK_LT,
  TK_GT,
  TK_LE,
  TK_GE,
  TK_ADD,
  TK_SUB,
  TK_MUL,
  TK_DIV,
  TK_MOD,
  TK_NOT,
  TK_INC,
  TK_DEC,
  TK_BRAK
};

// Symbol classes
enum { SYM_NONE = 0, SYM_FUN, SYM_GLO, SYM_LOC };

typedef struct {
  char *name;
  int tk;
  int cls;
  Type type;
  int is_array;
  int arr_len;
  int val; // function code offset, global slot index, or local bp offset
  // Saved outer scope for locals shadowing globals
  int h_cls;
  Type h_type;
  int h_is_array;
  int h_arr_len;
  int h_val;
} Sym;

// VM Opcodes
enum {
  OP_IMM_I,
  OP_IMM_F,
  OP_IMM_S,
  OP_IMM_C,
  OP_IMM_B,
  OP_LEA_LOC,
  OP_LEA_GLO,
  OP_LOAD,
  OP_STORE,
  OP_IDX_CHK,
  OP_PSH,
  OP_POP,
  OP_I2F,
  OP_JMP,
  OP_JSR,
  OP_BZ,
  OP_BNZ,
  OP_ENT,
  OP_ADJ,
  OP_LEV,
  OP_NOT,
  OP_NEG,
  OP_ADD,
  OP_SUB,
  OP_MUL,
  OP_DIV,
  OP_MOD,
  OP_EQ,
  OP_NE,
  OP_LT,
  OP_GT,
  OP_LE,
  OP_GE,
  OP_SCAT,
  OP_SEQ,
  OP_SNE,
  OP_PRINT,
  OP_SCAN,
  OP_EXIT
};

// Limits
#define MAX_SYMS 4096
#define MAX_CODE 65536
#define MAX_GLOBALS 8192
#define MAX_STACK 32768
#define MAX_BREAKS 256

// Compiler state
static char *src_buf = NULL;
static char *p = NULL;
static int line = 1;
static int tk = 0;
static int64_t ival = 0;
static double fval = 0.0;
static GCStr *sval = NULL;
static Sym *cur_id = NULL;

static Sym syms[MAX_SYMS];
static int nsyms = 0;

static int64_t code[MAX_CODE];
static int code_len = 0;

static Type expr_ty = TY_VOID;
static int expr_is_arr = 0;
static int expr_arr_len = 0;
static Type expected_scan_ty = TY_VOID;

static int nglobals = 0;
static Val globals[MAX_GLOBALS];

static int cur_fn_locals = 0;
static int cur_fn_params = 0;
static Type cur_fn_ret = TY_VOID;

// Loop break/continue patch stacks
static int loop_depth = 0;
static int break_depth = 0;
static int break_patches[MAX_BREAKS];
static int break_depths[MAX_BREAKS];
static int nbreaks = 0;
static int cont_targets[64];

// GC state
static GCStr *gc_head = NULL;
static size_t gc_count = 0;
static size_t gc_threshold = 256;

// VM stack pointers exposed for GC
static Val vm_stack[MAX_STACK];
static Val *vm_stack_top = vm_stack + MAX_STACK;
static Val vm_a;
static Val *vm_sp = NULL;

static void die(const char *msg) {
  fprintf(stderr, "line %d: error: %s\n", line, msg);
  exit(1);
}

static GCStr *gc_alloc_str(const char *s, size_t len, int perm) {
  GCStr *obj = (GCStr *)malloc(sizeof(GCStr));
  if (!obj) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  obj->data = (char *)malloc(len + 1);
  if (!obj->data) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  if (s && len > 0) memcpy(obj->data, s, len);
  obj->data[len] = '\0';
  obj->len = len;
  obj->marked = 0;
  obj->perm = perm;
  obj->next = gc_head;
  gc_head = obj;
  if (!perm) gc_count++;
  return obj;
}

static void gc_mark_val(Val v) {
  if (v.type == TY_STRING && v.s && !v.s->marked) {
    v.s->marked = 1;
  }
}

static void gc_collect(void) {
  for (GCStr *g = gc_head; g; g = g->next) g->marked = g->perm ? 1 : 0;
  gc_mark_val(vm_a);
  for (int i = 0; i < nglobals; i++) gc_mark_val(globals[i]);
  if (vm_sp) {
    for (Val *v = vm_sp; v < vm_stack_top; v++) gc_mark_val(*v);
  }
  GCStr **cur = &gc_head;
  size_t alive = 0;
  while (*cur) {
    GCStr *obj = *cur;
    if (!obj->marked) {
      *cur = obj->next;
      free(obj->data);
      free(obj);
    } else {
      if (!obj->perm) alive++;
      cur = &obj->next;
    }
  }
  gc_count = alive;
  gc_threshold = alive < 128 ? 256 : alive * 2;
}

static void gc_free_all(void) {
  GCStr *cur = gc_head;
  while (cur) {
    GCStr *nx = cur->next;
    free(cur->data);
    free(cur);
    cur = nx;
  }
  gc_head = NULL;
}

// Preprocessor: handles #include "file.c", ignores #include <...> and other # lines
static void append_buf(char **out, size_t *len, size_t *cap, const char *s, size_t n) {
  if (*len + n + 1 > *cap) {
    while (*len + n + 1 > *cap) *cap *= 2;
    *out = (char *)realloc(*out, *cap);
    if (!*out) {
      fprintf(stderr, "out of memory\n");
      exit(1);
    }
  }
  memcpy(*out + *len, s, n);
  *len += n;
  (*out)[*len] = '\0';
}

static void preprocess_file(const char *path, int depth, char **out, size_t *len, size_t *cap) {
  if (depth > 16) {
    fprintf(stderr, "error: #include depth exceeded at %s\n", path);
    exit(1);
  }
  FILE *f = fopen(path, "rb");
  if (!f) {
    fprintf(stderr, "error: could not open '%s'\n", path);
    exit(1);
  }
  fseek(f, 0, SEEK_END);
  long fsz = ftell(f);
  fseek(f, 0, SEEK_SET);
  char *buf = (char *)malloc((size_t)fsz + 1);
  if (!buf) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  size_t rd = fread(buf, 1, (size_t)fsz, f);
  buf[rd] = '\0';
  fclose(f);

  // Compute directory of current file for relative #include "..."
  const char *slash = strrchr(path, '/');
  size_t dir_len = slash ? (size_t)(slash - path + 1) : 0;

  char *cur = buf;
  while (*cur) {
    char *eol = strchr(cur, '\n');
    size_t line_len = eol ? (size_t)(eol - cur + 1) : strlen(cur);
    char *ws = cur;
    while (*ws == ' ' || *ws == '\t') ws++;
    if (*ws == '#') {
      ws++;
      while (*ws == ' ' || *ws == '\t') ws++;
      if (strncmp(ws, "include", 7) == 0 && (ws[7] == ' ' || ws[7] == '\t' || ws[7] == '"' || ws[7] == '<')) {
        ws += 7;
        while (*ws == ' ' || *ws == '\t') ws++;
        if (*ws == '"') {
          ws++;
          char *endq = strchr(ws, '"');
          if (endq && endq < cur + line_len) {
            size_t inc_len = (size_t)(endq - ws);
            char inc_path[1024];
            if (dir_len + inc_len < sizeof(inc_path)) {
              if (dir_len > 0 && ws[0] != '/') {
                memcpy(inc_path, path, dir_len);
                memcpy(inc_path + dir_len, ws, inc_len);
                inc_path[dir_len + inc_len] = '\0';
              } else {
                memcpy(inc_path, ws, inc_len);
                inc_path[inc_len] = '\0';
              }
              preprocess_file(inc_path, depth + 1, out, len, cap);
              append_buf(out, len, cap, "\n", 1);
            }
          }
        }
        // #include <...> is ignored (print/scan are built-in)
      }
      // Keep line numbers aligned for non-included # lines
      append_buf(out, len, cap, "\n", 1);
    } else {
      append_buf(out, len, cap, cur, line_len);
    }
    cur += line_len;
  }
  free(buf);
}

// Symbol table lookup/insert
static Sym *find_or_add_sym(const char *name, size_t len) {
  for (int i = 0; i < nsyms; i++) {
    if (strlen(syms[i].name) == len && memcmp(syms[i].name, name, len) == 0) {
      return &syms[i];
    }
  }
  if (nsyms >= MAX_SYMS) die("symbol table overflow");
  Sym *s = &syms[nsyms++];
  memset(s, 0, sizeof(*s));
  s->name = (char *)malloc(len + 1);
  memcpy(s->name, name, len);
  s->name[len] = '\0';
  s->tk = TK_ID;
  return s;
}

static void add_kw(const char *name, int kw_tk) {
  Sym *s = find_or_add_sym(name, strlen(name));
  s->tk = kw_tk;
}

// Lexer
static int read_escape(void) {
  int c = (unsigned char)*p++;
  if (c == 'n') return '\n';
  if (c == 't') return '\t';
  if (c == 'r') return '\r';
  if (c == '0') return '\0';
  if (c == '\\') return '\\';
  if (c == '"') return '"';
  if (c == '\'') return '\'';
  return c;
}

static void next(void) {
  while (*p) {
    unsigned char c = (unsigned char)*p++;
    if (c == '\n') {
      line++;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r') continue;
    if (c == '#') {
      while (*p && *p != '\n') p++;
      continue;
    }
    if (c == '/') {
      if (*p == '/') {
        p++;
        while (*p && *p != '\n') p++;
        continue;
      }
      if (*p == '*') {
        p++;
        while (*p && !(*p == '*' && p[1] == '/')) {
          if (*p == '\n') line++;
          p++;
        }
        if (*p) p += 2;
        continue;
      }
      tk = TK_DIV;
      return;
    }
    if (isalpha(c) || c == '_') {
      const char *start = p - 1;
      while (isalnum((unsigned char)*p) || *p == '_') p++;
      cur_id = find_or_add_sym(start, (size_t)(p - start));
      tk = cur_id->tk;
      return;
    }
    if (isdigit(c)) {
      const char *start = p - 1;
      int is_flt = 0;
      if (c == '0' && (*p == 'x' || *p == 'X')) {
        p++;
        while (isxdigit((unsigned char)*p)) p++;
        ival = strtoll(start, NULL, 16);
        tk = TK_NUM;
        return;
      }
      while (isdigit((unsigned char)*p)) p++;
      if (*p == '.' && isdigit((unsigned char)p[1])) {
        is_flt = 1;
        p++;
        while (isdigit((unsigned char)*p)) p++;
      }
      if (*p == 'e' || *p == 'E') {
        is_flt = 1;
        p++;
        if (*p == '+' || *p == '-') p++;
        while (isdigit((unsigned char)*p)) p++;
      }
      if (is_flt) {
        fval = strtod(start, NULL);
        tk = TK_FNUM;
      } else {
        ival = strtoll(start, NULL, 10);
        tk = TK_NUM;
      }
      return;
    }
    if (c == '\'') {
      if (*p == '\\') {
        p++;
        ival = read_escape();
      } else {
        ival = (unsigned char)*p++;
      }
      if (*p != '\'') die("unterminated char literal");
      p++;
      tk = TK_CHR;
      return;
    }
    if (c == '"') {
      size_t cap = 64, len = 0;
      char *buf = (char *)malloc(cap);
      while (*p && *p != '"') {
        char ch;
        if (*p == '\\') {
          p++;
          ch = (char)read_escape();
        } else {
          if (*p == '\n') line++;
          ch = *p++;
        }
        if (len + 2 > cap) {
          cap *= 2;
          buf = (char *)realloc(buf, cap);
        }
        buf[len++] = ch;
      }
      if (*p != '"') die("unterminated string literal");
      p++;
      sval = gc_alloc_str(buf, len, 1);
      free(buf);
      tk = TK_STR;
      return;
    }
    if (c == '=') { if (*p == '=') { p++; tk = TK_EQ; } else tk = TK_ASSIGN; return; }
    if (c == '!') { if (*p == '=') { p++; tk = TK_NE; } else tk = TK_NOT; return; }
    if (c == '<') { if (*p == '=') { p++; tk = TK_LE; } else tk = TK_LT; return; }
    if (c == '>') { if (*p == '=') { p++; tk = TK_GE; } else tk = TK_GT; return; }
    if (c == '&') { if (*p == '&') { p++; tk = TK_LAN; return; } die("unexpected '&' (pointers are removed)"); }
    if (c == '|') { if (*p == '|') { p++; tk = TK_LOR; return; } die("unexpected '|'"); }
    if (c == '+') { if (*p == '+') { p++; tk = TK_INC; } else tk = TK_ADD; return; }
    if (c == '-') { if (*p == '-') { p++; tk = TK_DEC; } else tk = TK_SUB; return; }
    if (c == '*') { tk = TK_MUL; return; }
    if (c == '%') { tk = TK_MOD; return; }
    if (c == '[') { tk = TK_BRAK; return; }
    if (strchr(";{}()],:", c)) { tk = c; return; }
    die("unexpected character");
  }
  tk = TK_EOF;
}

static void emit(int64_t x) {
  if (code_len >= MAX_CODE) die("code buffer overflow");
  code[code_len++] = x;
}

static void expect(int expected, const char *msg) {
  if (tk != expected) die(msg);
  next();
}

static int is_type_tk(int t) {
  return t == TK_INT || t == TK_FLOAT || t == TK_STRING || t == TK_CHAR || t == TK_BOOL || t == TK_VOID;
}

static Type parse_type(void) {
  Type t = TY_VOID;
  if (tk == TK_INT) t = TY_INT;
  else if (tk == TK_FLOAT) t = TY_FLOAT;
  else if (tk == TK_STRING) t = TY_STRING;
  else if (tk == TK_CHAR) t = TY_CHAR;
  else if (tk == TK_BOOL) t = TY_BOOL;
  else if (tk == TK_VOID) t = TY_VOID;
  else die("expected type");
  next();
  return t;
}

static int is_numeric(Type t) {
  return t == TY_INT || t == TY_FLOAT || t == TY_CHAR || t == TY_BOOL;
}

static void emit_promote_to_float_if_needed(Type from, Type to) {
  if (to == TY_FLOAT && (from == TY_INT || from == TY_CHAR || from == TY_BOOL)) {
    emit(OP_I2F);
  }
}

static void expr(int lev);

static void parse_print(void) {
  next(); // consume print
  expect('(', "expected '(' after print");
  int argc = 0;
  if (tk != ')') {
    expr(TK_ASSIGN);
    if (expr_ty != TY_STRING) die("first argument to print must be a string");
    emit(OP_PSH);
    argc++;
    while (tk == ',') {
      next();
      expr(TK_ASSIGN);
      if (expr_is_arr) die("cannot print an entire array directly");
      emit(OP_PSH);
      argc++;
    }
  } else {
    die("print requires a format string");
  }
  expect(')', "expected ')' after print arguments");
  emit(OP_PRINT);
  emit(argc);
  expr_ty = TY_VOID;
  expr_is_arr = 0;
}

static void parse_scan(Type target_ty) {
  next(); // consume scan
  expect('(', "expected '(' after scan");
  if (tk != ')') {
    expr(TK_ASSIGN);
    if (expr_ty != TY_STRING) die("scan prompt must be a string");
  } else {
    emit(OP_IMM_S);
    emit((int64_t)gc_alloc_str("", 0, 1));
  }
  expect(')', "expected ')' after scan");
  if (target_ty == TY_VOID) target_ty = TY_STRING;
  emit(OP_SCAN);
  emit(target_ty);
  expr_ty = target_ty;
  expr_is_arr = 0;
}

static void expr(int lev) {
  Type scan_hint = expected_scan_ty;
  expected_scan_ty = TY_VOID;

  if (tk == TK_EOF) die("unexpected end of file in expression");
  else if (tk == TK_NUM) {
    emit(OP_IMM_I);
    emit(ival);
    next();
    expr_ty = TY_INT;
    expr_is_arr = 0;
  } else if (tk == TK_FNUM) {
    union { double d; int64_t i; } u;
    u.d = fval;
    emit(OP_IMM_F);
    emit(u.i);
    next();
    expr_ty = TY_FLOAT;
    expr_is_arr = 0;
  } else if (tk == TK_STR) {
    emit(OP_IMM_S);
    emit((int64_t)sval);
    next();
    while (tk == TK_STR) {
      // Adjacent string literals
      emit(OP_PSH);
      emit(OP_IMM_S);
      emit((int64_t)sval);
      emit(OP_SCAT);
      next();
    }
    expr_ty = TY_STRING;
    expr_is_arr = 0;
  } else if (tk == TK_CHR) {
    emit(OP_IMM_C);
    emit(ival);
    next();
    expr_ty = TY_CHAR;
    expr_is_arr = 0;
  } else if (tk == TK_TRUE || tk == TK_FALSE) {
    emit(OP_IMM_B);
    emit(tk == TK_TRUE ? 1 : 0);
    next();
    expr_ty = TY_BOOL;
    expr_is_arr = 0;
  } else if (tk == TK_PRINT) {
    parse_print();
  } else if (tk == TK_SCAN) {
    parse_scan(scan_hint);
  } else if (tk == TK_ID) {
    Sym *d = cur_id;
    next();
    if (tk == '(') {
      if (d->cls != SYM_FUN) die("bad function call");
      next();
      int argc = 0;
      while (tk != ')') {
        expr(TK_ASSIGN);
        emit(OP_PSH);
        argc++;
        if (tk == ',') next();
      }
      expect(')', "expected ')' in function call");
      emit(OP_JSR);
      emit(d->val);
      if (argc) {
        emit(OP_ADJ);
        emit(argc);
      }
      expr_ty = d->type;
      expr_is_arr = 0;
    } else {
      if (d->cls == SYM_LOC) {
        emit(OP_LEA_LOC);
        emit(d->val);
      } else if (d->cls == SYM_GLO) {
        emit(OP_LEA_GLO);
        emit(d->val);
      } else {
        die("undefined variable");
      }
      expr_ty = d->type;
      expr_is_arr = d->is_array;
      expr_arr_len = d->arr_len;
      if (!expr_is_arr) emit(OP_LOAD);
    }
  } else if (tk == '(') {
    next();
    expr(TK_ASSIGN);
    expect(')', "expected ')'");
  } else if (tk == TK_NOT) {
    next();
    expr(TK_INC);
    emit(OP_NOT);
    expr_ty = TY_BOOL;
    expr_is_arr = 0;
  } else if (tk == TK_ADD) {
    next();
    expr(TK_INC);
  } else if (tk == TK_SUB) {
    next();
    expr(TK_INC);
    if (!is_numeric(expr_ty)) die("unary '-' requires numeric type");
    emit(OP_NEG);
  } else if (tk == TK_INC || tk == TK_DEC) {
    int op = tk;
    next();
    expr(TK_INC);
    if (code_len < 1 || code[code_len - 1] != OP_LOAD) die("bad lvalue in pre-increment/decrement");
    code[code_len - 1] = OP_PSH;
    emit(OP_LOAD);
    emit(OP_PSH);
    if (expr_ty == TY_FLOAT) {
      union { double d; int64_t i; } u;
      u.d = 1.0;
      emit(OP_IMM_F);
      emit(u.i);
    } else {
      emit(OP_IMM_I);
      emit(1);
    }
    emit(op == TK_INC ? OP_ADD : OP_SUB);
    emit(OP_STORE);
  } else {
    die("bad expression");
  }

  while (tk >= lev) {
    Type lhs_ty = expr_ty;
    int lhs_arr = expr_is_arr;
    int lhs_arr_len = expr_arr_len;

    if (tk == TK_BRAK) {
      if (!lhs_arr) die("indexing a non-array");
      next();
      emit(OP_PSH);
      expr(TK_ASSIGN);
      if (expr_ty != TY_INT && expr_ty != TY_CHAR && expr_ty != TY_BOOL) die("array index must be an integer");
      expect(']', "expected ']'");
      emit(OP_IDX_CHK);
      emit(lhs_arr_len);
      emit(OP_LOAD);
      expr_ty = lhs_ty;
      expr_is_arr = 0;
      expr_arr_len = 0;
    } else if (tk == TK_ASSIGN) {
      if (lhs_arr) die("cannot assign to an entire array");
      next();
      if (code_len < 1 || code[code_len - 1] != OP_LOAD) die("bad lvalue in assignment");
      code[code_len - 1] = OP_PSH;
      expected_scan_ty = lhs_ty;
      expr(TK_ASSIGN);
      emit_promote_to_float_if_needed(expr_ty, lhs_ty);
      if (lhs_ty != expr_ty && !(lhs_ty == TY_FLOAT && is_numeric(expr_ty)) &&
          !(is_numeric(lhs_ty) && is_numeric(expr_ty))) {
        die("type mismatch in assignment");
      }
      emit(OP_STORE);
      expr_ty = lhs_ty;
      expr_is_arr = 0;
    } else if (tk == TK_LOR) {
      next();
      emit(OP_BNZ);
      int patch = code_len;
      emit(0);
      expr(TK_LAN);
      code[patch] = code_len;
      expr_ty = TY_BOOL;
    } else if (tk == TK_LAN) {
      next();
      emit(OP_BZ);
      int patch = code_len;
      emit(0);
      expr(TK_EQ);
      code[patch] = code_len;
      expr_ty = TY_BOOL;
    } else if (tk == TK_EQ || tk == TK_NE) {
      int op = tk;
      next();
      int lhs_pos = code_len;
      emit(OP_PSH);
      expr(TK_LT);
      if (lhs_ty == TY_STRING && expr_ty == TY_STRING) {
        emit(op == TK_EQ ? OP_SEQ : OP_SNE);
      } else if (lhs_ty == TY_FLOAT && expr_ty != TY_FLOAT) {
        emit_promote_to_float_if_needed(expr_ty, TY_FLOAT);
        emit(op == TK_EQ ? OP_EQ : OP_NE);
      } else if (expr_ty == TY_FLOAT && lhs_ty != TY_FLOAT) {
        // Insert OP_I2F before OP_PSH
        memmove(&code[lhs_pos + 1], &code[lhs_pos], (size_t)(code_len - lhs_pos) * sizeof(int64_t));
        code[lhs_pos] = OP_I2F;
        code_len++;
        emit(op == TK_EQ ? OP_EQ : OP_NE);
      } else {
        emit(op == TK_EQ ? OP_EQ : OP_NE);
      }
      expr_ty = TY_BOOL;
    } else if (tk == TK_LT || tk == TK_GT || tk == TK_LE || tk == TK_GE) {
      int op = tk;
      next();
      int lhs_pos = code_len;
      emit(OP_PSH);
      expr(TK_ADD);
      if (lhs_ty == TY_FLOAT && expr_ty != TY_FLOAT) {
        emit_promote_to_float_if_needed(expr_ty, TY_FLOAT);
      } else if (expr_ty == TY_FLOAT && lhs_ty != TY_FLOAT) {
        memmove(&code[lhs_pos + 1], &code[lhs_pos], (size_t)(code_len - lhs_pos) * sizeof(int64_t));
        code[lhs_pos] = OP_I2F;
        code_len++;
      }
      emit(op == TK_LT ? OP_LT : op == TK_GT ? OP_GT : op == TK_LE ? OP_LE : OP_GE);
      expr_ty = TY_BOOL;
    } else if (tk == TK_ADD || tk == TK_SUB) {
      int op = tk;
      next();
      int lhs_pos = code_len;
      emit(OP_PSH);
      expr(TK_MUL);
      if (op == TK_ADD && lhs_ty == TY_STRING && expr_ty == TY_STRING) {
        emit(OP_SCAT);
        expr_ty = TY_STRING;
      } else {
        if (!is_numeric(lhs_ty) || !is_numeric(expr_ty)) die("invalid types for +/-");
        if (lhs_ty == TY_FLOAT || expr_ty == TY_FLOAT) {
          if (lhs_ty != TY_FLOAT) {
            memmove(&code[lhs_pos + 1], &code[lhs_pos], (size_t)(code_len - lhs_pos) * sizeof(int64_t));
            code[lhs_pos] = OP_I2F;
            code_len++;
          } else {
            emit_promote_to_float_if_needed(expr_ty, TY_FLOAT);
          }
          expr_ty = TY_FLOAT;
        } else {
          expr_ty = TY_INT;
        }
        emit(op == TK_ADD ? OP_ADD : OP_SUB);
      }
    } else if (tk == TK_MUL || tk == TK_DIV || tk == TK_MOD) {
      int op = tk;
      next();
      int lhs_pos = code_len;
      emit(OP_PSH);
      expr(TK_INC);
      if (op == TK_MOD) {
        if (lhs_ty == TY_FLOAT || expr_ty == TY_FLOAT) die("'%' requires integer operands");
        emit(OP_MOD);
        expr_ty = TY_INT;
      } else {
        if (!is_numeric(lhs_ty) || !is_numeric(expr_ty)) die("invalid types for * or /");
        if (lhs_ty == TY_FLOAT || expr_ty == TY_FLOAT) {
          if (lhs_ty != TY_FLOAT) {
            memmove(&code[lhs_pos + 1], &code[lhs_pos], (size_t)(code_len - lhs_pos) * sizeof(int64_t));
            code[lhs_pos] = OP_I2F;
            code_len++;
          } else {
            emit_promote_to_float_if_needed(expr_ty, TY_FLOAT);
          }
          expr_ty = TY_FLOAT;
        } else {
          expr_ty = TY_INT;
        }
        emit(op == TK_MUL ? OP_MUL : OP_DIV);
      }
    } else if (tk == TK_INC || tk == TK_DEC) {
      int op = tk;
      if (code_len < 1 || code[code_len - 1] != OP_LOAD) die("bad lvalue in post-increment/decrement");
      code[code_len - 1] = OP_PSH;
      emit(OP_LOAD);
      emit(OP_PSH);
      if (lhs_ty == TY_FLOAT) {
        union { double d; int64_t i; } u;
        u.d = 1.0;
        emit(OP_IMM_F);
        emit(u.i);
      } else {
        emit(OP_IMM_I);
        emit(1);
      }
      emit(op == TK_INC ? OP_ADD : OP_SUB);
      emit(OP_STORE);
      emit(OP_PSH);
      if (lhs_ty == TY_FLOAT) {
        union { double d; int64_t i; } u;
        u.d = 1.0;
        emit(OP_IMM_F);
        emit(u.i);
      } else {
        emit(OP_IMM_I);
        emit(1);
      }
      emit(op == TK_INC ? OP_SUB : OP_ADD);
      next();
    } else {
      break;
    }
  }
}

static void parse_local_decl(void) {
  Type bt = parse_type();
  if (bt == TY_VOID) die("variable cannot have void type");
  while (1) {
    if (tk != TK_ID) die("expected variable name");
    Sym *d = cur_id;
    if (d->cls == SYM_LOC) die("duplicate local variable");
    next();

    int is_arr = 0, arr_len = 0;
    if (tk == TK_BRAK) {
      next();
      if (tk != TK_NUM || ival <= 0) die("array size must be a positive integer literal");
      is_arr = 1;
      arr_len = (int)ival;
      next();
      expect(']', "expected ']'");
    }

    d->h_cls = d->cls; d->cls = SYM_LOC;
    d->h_type = d->type; d->type = bt;
    d->h_is_array = d->is_array; d->is_array = is_arr;
    d->h_arr_len = d->arr_len; d->arr_len = arr_len;
    d->h_val = d->val;

    if (is_arr) {
      cur_fn_locals += arr_len;
      d->val = -cur_fn_locals;
      // Zero-initialize array elements with default typed values
      for (int k = 0; k < arr_len; k++) {
        emit(OP_LEA_LOC);
        emit(d->val + k);
        emit(OP_PSH);
        if (bt == TY_FLOAT) { emit(OP_IMM_F); emit(0); }
        else if (bt == TY_STRING) { emit(OP_IMM_S); emit((int64_t)gc_alloc_str("", 0, 1)); }
        else if (bt == TY_CHAR) { emit(OP_IMM_C); emit(0); }
        else if (bt == TY_BOOL) { emit(OP_IMM_B); emit(0); }
        else { emit(OP_IMM_I); emit(0); }
        emit(OP_STORE);
      }
    } else {
      cur_fn_locals += 1;
      d->val = -cur_fn_locals;
      if (tk == TK_ASSIGN) {
        next();
        emit(OP_LEA_LOC);
        emit(d->val);
        emit(OP_PSH);
        expected_scan_ty = bt;
        expr(TK_ASSIGN);
        emit_promote_to_float_if_needed(expr_ty, bt);
        emit(OP_STORE);
      } else {
        // Default initialization
        emit(OP_LEA_LOC);
        emit(d->val);
        emit(OP_PSH);
        if (bt == TY_FLOAT) { emit(OP_IMM_F); emit(0); }
        else if (bt == TY_STRING) { emit(OP_IMM_S); emit((int64_t)gc_alloc_str("", 0, 1)); }
        else if (bt == TY_CHAR) { emit(OP_IMM_C); emit(0); }
        else if (bt == TY_BOOL) { emit(OP_IMM_B); emit(0); }
        else { emit(OP_IMM_I); emit(0); }
        emit(OP_STORE);
      }
    }
    if (tk == ',') { next(); continue; }
    break;
  }
  expect(';', "expected ';' after declaration");
}

static void stmt(void) {
  if (is_type_tk(tk)) {
    parse_local_decl();
  } else if (tk == TK_IF) {
    next();
    expect('(', "expected '(' after if");
    expr(TK_ASSIGN);
    expect(')', "expected ')' after if condition");
    emit(OP_BZ);
    int b_patch = code_len;
    emit(0);
    stmt();
    if (tk == TK_ELSE) {
      emit(OP_JMP);
      int end_patch = code_len;
      emit(0);
      code[b_patch] = code_len;
      next();
      stmt();
      code[end_patch] = code_len;
    } else {
      code[b_patch] = code_len;
    }
  } else if (tk == TK_WHILE) {
    next();
    int loop_start = code_len;
    expect('(', "expected '(' after while");
    expr(TK_ASSIGN);
    expect(')', "expected ')' after while condition");
    emit(OP_BZ);
    int exit_patch = code_len;
    emit(0);

    loop_depth++;
    break_depth++;
    cont_targets[loop_depth] = loop_start;
    stmt();
    emit(OP_JMP);
    emit(loop_start);
    code[exit_patch] = code_len;

    while (nbreaks > 0 && break_depths[nbreaks - 1] == break_depth) {
      nbreaks--;
      code[break_patches[nbreaks]] = code_len;
    }
    break_depth--;
    loop_depth--;
  } else if (tk == TK_BREAK) {
    if (break_depth <= 0) die("'break' outside of loop or switch");
    next();
    expect(';', "expected ';'");
    emit(OP_JMP);
    if (nbreaks >= MAX_BREAKS) die("too many breaks");
    break_patches[nbreaks] = code_len;
    break_depths[nbreaks] = break_depth;
    nbreaks++;
    emit(0);
  } else if (tk == TK_CONTINUE) {
    if (loop_depth <= 0) die("'continue' outside of loop");
    next();
    expect(';', "expected ';'");
    emit(OP_JMP);
    emit(cont_targets[loop_depth]);
  } else if (tk == TK_SWITCH) {
    next();
    expect('(', "expected '(' after switch");
    int sw_slot = -(++cur_fn_locals);
    emit(OP_LEA_LOC);
    emit(sw_slot);
    emit(OP_PSH);
    expr(TK_ASSIGN);
    Type sw_ty = expr_ty;
    emit(OP_STORE);
    expect(')', "expected ')' after switch expression");
    expect('{', "expected '{' in switch");

    emit(OP_JMP);
    int dispatch_jmp = code_len;
    emit(0);

    typedef struct {
      Type ty;
      int64_t ival;
      GCStr *sval;
      int target;
    } CaseEntry;
    CaseEntry cases[256];
    int ncases = 0;
    int default_pc = -1;

    break_depth++;
    while (tk != '}' && tk != TK_EOF) {
      if (tk == TK_CASE) {
        next();
        if (ncases >= 256) die("too many cases in switch");
        CaseEntry ce;
        ce.sval = NULL;
        if (tk == TK_NUM) {
          ce.ty = TY_INT; ce.ival = ival; next();
        } else if (tk == TK_SUB) {
          next();
          if (tk != TK_NUM) die("expected integer after '-' in case");
          ce.ty = TY_INT; ce.ival = -ival; next();
        } else if (tk == TK_CHR) {
          ce.ty = TY_CHAR; ce.ival = ival; next();
        } else if (tk == TK_TRUE || tk == TK_FALSE) {
          ce.ty = TY_BOOL; ce.ival = (tk == TK_TRUE) ? 1 : 0; next();
        } else if (tk == TK_STR) {
          ce.ty = TY_STRING; ce.sval = sval; ce.ival = 0; next();
        } else {
          die("case label must be a constant literal");
        }
        if ((sw_ty == TY_STRING) != (ce.ty == TY_STRING)) {
          die("case type does not match switch expression");
        }
        expect(':', "expected ':' after case value");
        ce.target = code_len;
        cases[ncases++] = ce;
      } else if (tk == TK_DEFAULT) {
        if (default_pc >= 0) die("duplicate default label in switch");
        next();
        expect(':', "expected ':' after default");
        default_pc = code_len;
      } else {
        stmt();
      }
    }
    expect('}', "expected '}' at end of switch");

    emit(OP_JMP);
    int falloff_jmp = code_len;
    emit(0);

    code[dispatch_jmp] = code_len;
    for (int i = 0; i < ncases; i++) {
      emit(OP_LEA_LOC);
      emit(sw_slot);
      emit(OP_LOAD);
      emit(OP_PSH);
      if (cases[i].ty == TY_STRING) {
        emit(OP_IMM_S);
        emit((int64_t)cases[i].sval);
        emit(OP_SEQ);
      } else {
        if (cases[i].ty == TY_CHAR) emit(OP_IMM_C);
        else if (cases[i].ty == TY_BOOL) emit(OP_IMM_B);
        else emit(OP_IMM_I);
        emit(cases[i].ival);
        emit(OP_EQ);
      }
      emit(OP_BNZ);
      emit(cases[i].target);
    }
    if (default_pc >= 0) {
      emit(OP_JMP);
      emit(default_pc);
    }

    int end_pc = code_len;
    code[falloff_jmp] = end_pc;
    while (nbreaks > 0 && break_depths[nbreaks - 1] == break_depth) {
      nbreaks--;
      code[break_patches[nbreaks]] = end_pc;
    }
    break_depth--;
  } else if (tk == TK_RETURN) {
    next();
    if (tk != ';') {
      expr(TK_ASSIGN);
      emit_promote_to_float_if_needed(expr_ty, cur_fn_ret);
    }
    emit(OP_LEV);
    expect(';', "expected ';' after return");
  } else if (tk == '{') {
    next();
    while (tk != '}' && tk != TK_EOF) stmt();
    expect('}', "expected '}'");
  } else if (tk == ';') {
    next();
  } else {
    expr(TK_ASSIGN);
    expect(';', "expected ';' after expression");
  }
}

static void parse_program(void) {
  next();
  while (tk != TK_EOF) {
    Type bt = parse_type();
    while (1) {
      if (tk != TK_ID) die("expected identifier");
      Sym *d = cur_id;
      if (d->cls != SYM_NONE) die("duplicate global definition");
      next();

      if (tk == '(') {
        // Function definition
        if (d->cls != SYM_NONE) die("duplicate function");
        d->cls = SYM_FUN;
        d->type = bt;
        d->val = code_len;
        cur_fn_ret = bt;

        next();
        int nparams = 0;
        Sym *params[64];
        while (tk != ')') {
          Type pty = parse_type();
          if (pty == TY_VOID) die("parameter cannot be void");
          if (tk != TK_ID) die("expected parameter name");
          Sym *ps = cur_id;
          if (ps->cls == SYM_LOC) die("duplicate parameter");
          ps->h_cls = ps->cls; ps->cls = SYM_LOC;
          ps->h_type = ps->type; ps->type = pty;
          ps->h_is_array = ps->is_array; ps->is_array = 0;
          ps->h_arr_len = ps->arr_len; ps->arr_len = 0;
          ps->h_val = ps->val;
          params[nparams++] = ps;
          next();
          if (tk == ',') next();
        }
        expect(')', "expected ')'");
        for (int i = 0; i < nparams; i++) {
          params[i]->val = (nparams + 1) - i;
        }
        cur_fn_params = nparams;
        cur_fn_locals = 0;

        expect('{', "expected '{' in function body");
        emit(OP_ENT);
        int ent_patch = code_len;
        emit(0);
        while (tk != '}' && tk != TK_EOF) stmt();
        expect('}', "expected '}'");
        code[ent_patch] = cur_fn_locals;
        emit(OP_LEV);

        // Unwind locals
        for (int i = 0; i < nsyms; i++) {
          if (syms[i].cls == SYM_LOC) {
            syms[i].cls = syms[i].h_cls;
            syms[i].type = syms[i].h_type;
            syms[i].is_array = syms[i].h_is_array;
            syms[i].arr_len = syms[i].h_arr_len;
            syms[i].val = syms[i].h_val;
          }
        }
        break;
      } else {
        // Global variable or array
        if (bt == TY_VOID) die("variable cannot be void");
        int is_arr = 0, arr_len = 1;
        if (tk == TK_BRAK) {
          next();
          if (tk != TK_NUM || ival <= 0) die("global array size must be positive integer");
          is_arr = 1;
          arr_len = (int)ival;
          next();
          expect(']', "expected ']'");
        }
        if (nglobals + arr_len > MAX_GLOBALS) die("too many globals");
        d->cls = SYM_GLO;
        d->type = bt;
        d->is_array = is_arr;
        d->arr_len = is_arr ? arr_len : 0;
        d->val = nglobals;
        for (int k = 0; k < arr_len; k++) {
          globals[nglobals].type = bt;
          if (bt == TY_STRING) globals[nglobals].s = gc_alloc_str("", 0, 1);
          else if (bt == TY_FLOAT) globals[nglobals].f = 0.0;
          else globals[nglobals].i = 0;
          nglobals++;
        }
        if (tk == TK_ASSIGN) {
          if (is_arr) die("global array initializer not supported");
          next();
          if (tk == TK_NUM) {
            if (bt == TY_FLOAT) globals[d->val].f = (double)ival;
            else globals[d->val].i = ival;
            next();
          } else if (tk == TK_FNUM) {
            globals[d->val].f = fval;
            next();
          } else if (tk == TK_STR) {
            globals[d->val].s = sval;
            next();
          } else if (tk == TK_CHR) {
            globals[d->val].i = ival;
            next();
          } else if (tk == TK_TRUE || tk == TK_FALSE) {
            globals[d->val].i = (tk == TK_TRUE) ? 1 : 0;
            next();
          } else {
            die("global initializer must be a constant literal");
          }
        }
        if (tk == ',') { next(); continue; }
        expect(';', "expected ';' after global declaration");
        break;
      }
    }
  }
}

// Runtime helpers
static void print_val(Val v) {
  if (v.type == TY_INT) printf("%lld", (long long)v.i);
  else if (v.type == TY_FLOAT) printf("%g", v.f);
  else if (v.type == TY_STRING) printf("%s", v.s ? v.s->data : "");
  else if (v.type == TY_CHAR) printf("%c", (char)v.i);
  else if (v.type == TY_BOOL) printf("%s", v.i ? "true" : "false");
}

static int val_truthy(Val v) {
  if (v.type == TY_FLOAT) return v.f != 0.0;
  if (v.type == TY_STRING) return v.s && v.s->len > 0;
  return v.i != 0;
}

static Val scan_val(const char *prompt, Type target_ty) {
  if (prompt && *prompt) {
    printf("%s", prompt);
    fflush(stdout);
  }
  char buf[4096];
  if (!fgets(buf, sizeof(buf), stdin)) buf[0] = '\0';
  size_t len = strlen(buf);
  while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
    buf[--len] = '\0';
  }
  Val out;
  out.type = target_ty;
  if (target_ty == TY_INT) {
    out.i = strtoll(buf, NULL, 10);
  } else if (target_ty == TY_FLOAT) {
    out.f = strtod(buf, NULL);
  } else if (target_ty == TY_CHAR) {
    out.i = len > 0 ? (unsigned char)buf[0] : 0;
  } else if (target_ty == TY_BOOL) {
    if (strcmp(buf, "true") == 0 || strcmp(buf, "1") == 0 ||
        strcmp(buf, "yes") == 0 || strcmp(buf, "y") == 0) {
      out.i = 1;
    } else {
      out.i = 0;
    }
  } else {
    out.type = TY_STRING;
    out.s = gc_alloc_str(buf, len, 0);
    if (gc_count >= gc_threshold) gc_collect();
  }
  return out;
}

static int run_vm(int main_pc) {
  Val *bp = vm_stack_top;
  vm_sp = vm_stack_top;

  // Bootstrap exit frame
  *--vm_sp = (Val){ .type = TY_INT, .i = -1 };
  Val *exit_stub = vm_sp;
  (void)exit_stub;
  // Emit a tiny EXIT stub at code[code_len]
  int exit_pc = code_len;
  emit(OP_EXIT);

  *--vm_sp = (Val){ .type = TY_INT, .i = exit_pc }; // return pc from main

  int pc = main_pc;
  while (1) {
    int64_t op = code[pc++];
    switch (op) {
      case OP_IMM_I: vm_a.type = TY_INT; vm_a.i = code[pc++]; break;
      case OP_IMM_F: {
        union { int64_t i; double d; } u;
        u.i = code[pc++];
        vm_a.type = TY_FLOAT;
        vm_a.f = u.d;
        break;
      }
      case OP_IMM_S: vm_a.type = TY_STRING; vm_a.s = (GCStr *)code[pc++]; break;
      case OP_IMM_C: vm_a.type = TY_CHAR; vm_a.i = code[pc++]; break;
      case OP_IMM_B: vm_a.type = TY_BOOL; vm_a.i = code[pc++]; break;
      case OP_LEA_LOC: vm_a.type = TY_VOID; vm_a.ptr = (void *)(bp + code[pc++]); break;
      case OP_LEA_GLO: vm_a.type = TY_VOID; vm_a.ptr = (void *)(globals + code[pc++]); break;
      case OP_LOAD: vm_a = *(Val *)vm_a.ptr; break;
      case OP_STORE: {
        Val *dst = (Val *)(vm_sp++)->ptr;
        *dst = vm_a;
        break;
      }
      case OP_IDX_CHK: {
        int64_t bound = code[pc++];
        int64_t idx = vm_a.i;
        Val *base = (Val *)(vm_sp++)->ptr;
        if (idx < 0 || idx >= bound) {
          fprintf(stderr, "runtime error: array index %lld out of bounds [0..%lld)\n",
                  (long long)idx, (long long)bound);
          return 1;
        }
        vm_a.type = TY_VOID;
        vm_a.ptr = (void *)(base + idx);
        break;
      }
      case OP_PSH: *--vm_sp = vm_a; break;
      case OP_POP: vm_sp++; break;
      case OP_I2F:
        vm_a.f = (double)vm_a.i;
        vm_a.type = TY_FLOAT;
        break;
      case OP_JMP: pc = (int)code[pc]; break;
      case OP_JSR: {
        int target = (int)code[pc++];
        *--vm_sp = (Val){ .type = TY_INT, .i = pc };
        pc = target;
        break;
      }
      case OP_BZ: pc = val_truthy(vm_a) ? pc + 1 : (int)code[pc]; break;
      case OP_BNZ: pc = val_truthy(vm_a) ? (int)code[pc] : pc + 1; break;
      case OP_ENT: {
        int nloc = (int)code[pc++];
        *--vm_sp = (Val){ .type = TY_VOID, .ptr = bp };
        bp = vm_sp;
        vm_sp -= nloc;
        break;
      }
      case OP_ADJ: vm_sp += code[pc++]; break;
      case OP_LEV: {
        vm_sp = bp;
        bp = (Val *)(vm_sp++)->ptr;
        pc = (int)(vm_sp++)->i;
        break;
      }
      case OP_NOT:
        vm_a.i = !val_truthy(vm_a);
        vm_a.type = TY_BOOL;
        break;
      case OP_NEG:
        if (vm_a.type == TY_FLOAT) vm_a.f = -vm_a.f;
        else { vm_a.i = -vm_a.i; vm_a.type = TY_INT; }
        break;
      case OP_ADD: {
        Val lhs = *vm_sp++;
        if (vm_a.type == TY_FLOAT) { vm_a.f = lhs.f + vm_a.f; }
        else { vm_a.i = lhs.i + vm_a.i; vm_a.type = TY_INT; }
        break;
      }
      case OP_SUB: {
        Val lhs = *vm_sp++;
        if (vm_a.type == TY_FLOAT) { vm_a.f = lhs.f - vm_a.f; }
        else { vm_a.i = lhs.i - vm_a.i; vm_a.type = TY_INT; }
        break;
      }
      case OP_MUL: {
        Val lhs = *vm_sp++;
        if (vm_a.type == TY_FLOAT) { vm_a.f = lhs.f * vm_a.f; }
        else { vm_a.i = lhs.i * vm_a.i; vm_a.type = TY_INT; }
        break;
      }
      case OP_DIV: {
        Val lhs = *vm_sp++;
        if (vm_a.type == TY_FLOAT) {
          if (vm_a.f == 0.0) { fprintf(stderr, "runtime error: division by zero\n"); return 1; }
          vm_a.f = lhs.f / vm_a.f;
        } else {
          if (vm_a.i == 0) { fprintf(stderr, "runtime error: division by zero\n"); return 1; }
          vm_a.i = lhs.i / vm_a.i;
          vm_a.type = TY_INT;
        }
        break;
      }
      case OP_MOD: {
        Val lhs = *vm_sp++;
        if (vm_a.i == 0) { fprintf(stderr, "runtime error: modulo by zero\n"); return 1; }
        vm_a.i = lhs.i % vm_a.i;
        vm_a.type = TY_INT;
        break;
      }
      case OP_EQ: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f == vm_a.f) : (lhs.i == vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_NE: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f != vm_a.f) : (lhs.i != vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_LT: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f < vm_a.f) : (lhs.i < vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_GT: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f > vm_a.f) : (lhs.i > vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_LE: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f <= vm_a.f) : (lhs.i <= vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_GE: {
        Val lhs = *vm_sp++;
        vm_a.i = (lhs.type == TY_FLOAT) ? (lhs.f >= vm_a.f) : (lhs.i >= vm_a.i);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_SCAT: {
        // Keep lhs on stack during gc_alloc_str so GC sees it if triggered
        Val lhs = vm_sp[0];
        GCStr *s1 = lhs.s;
        GCStr *s2 = vm_a.s;
        size_t l1 = s1 ? s1->len : 0;
        size_t l2 = s2 ? s2->len : 0;
        char *buf = (char *)malloc(l1 + l2 + 1);
        if (l1) memcpy(buf, s1->data, l1);
        if (l2) memcpy(buf + l1, s2->data, l2);
        buf[l1 + l2] = '\0';
        *--vm_sp = vm_a; // root s2 during GC too
        GCStr *res = gc_alloc_str(buf, l1 + l2, 0);
        free(buf);
        vm_sp += 2; // pop s2 and lhs
        vm_a.type = TY_STRING;
        vm_a.s = res;
        if (gc_count >= gc_threshold) gc_collect();
        break;
      }
      case OP_SEQ: {
        Val lhs = *vm_sp++;
        const char *a = lhs.s ? lhs.s->data : "";
        const char *b = vm_a.s ? vm_a.s->data : "";
        vm_a.i = (strcmp(a, b) == 0);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_SNE: {
        Val lhs = *vm_sp++;
        const char *a = lhs.s ? lhs.s->data : "";
        const char *b = vm_a.s ? vm_a.s->data : "";
        vm_a.i = (strcmp(a, b) != 0);
        vm_a.type = TY_BOOL;
        break;
      }
      case OP_PRINT: {
        int argc = (int)code[pc++];
        Val *args = vm_sp; // args[argc-1] = fmt, args[argc-2] = arg0, ...
        const char *fmt = args[argc - 1].s ? args[argc - 1].s->data : "";
        int arg_idx = argc - 2;
        for (const char *c = fmt; *c; c++) {
          if (c[0] == '{' && c[1] == '}') {
            if (arg_idx >= 0) print_val(args[arg_idx--]);
            c++;
          } else {
            putchar(*c);
          }
        }
        vm_sp += argc;
        vm_a.type = TY_VOID;
        vm_a.i = 0;
        break;
      }
      case OP_SCAN: {
        Type target_ty = (Type)code[pc++];
        const char *prompt = vm_a.s ? vm_a.s->data : "";
        vm_a = scan_val(prompt, target_ty);
        break;
      }
      case OP_EXIT:
        return (int)vm_a.i;
      default:
        fprintf(stderr, "runtime error: unknown opcode %lld\n", (long long)op);
        return 1;
    }
  }
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr, "usage: caeolian <source.c>\n");
    return 1;
  }

  add_kw("int", TK_INT);
  add_kw("float", TK_FLOAT);
  add_kw("string", TK_STRING);
  add_kw("char", TK_CHAR);
  add_kw("bool", TK_BOOL);
  add_kw("void", TK_VOID);
  add_kw("true", TK_TRUE);
  add_kw("false", TK_FALSE);
  add_kw("if", TK_IF);
  add_kw("else", TK_ELSE);
  add_kw("while", TK_WHILE);
  add_kw("switch", TK_SWITCH);
  add_kw("case", TK_CASE);
  add_kw("default", TK_DEFAULT);
  add_kw("break", TK_BREAK);
  add_kw("continue", TK_CONTINUE);
  add_kw("return", TK_RETURN);
  add_kw("print", TK_PRINT);
  add_kw("scan", TK_SCAN);

  size_t cap = 4096, len = 0;
  src_buf = (char *)malloc(cap);
  src_buf[0] = '\0';
  preprocess_file(argv[1], 0, &src_buf, &len, &cap);
  p = src_buf;

  parse_program();

  Sym *main_sym = find_or_add_sym("main", 4);
  if (main_sym->cls != SYM_FUN) {
    fprintf(stderr, "error: main() not defined\n");
    return 1;
  }

  int rc = run_vm(main_sym->val);
  gc_free_all();
  free(src_buf);
  for (int i = 0; i < nsyms; i++) free(syms[i].name);
  return rc;
}