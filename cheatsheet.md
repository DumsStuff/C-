# C Aeolian Grammar Ruleset & Cheatsheet

## 1. Formal Grammar (EBNF)

```
program        := { global_decl | func_def } EOF ;

type           := "int" | "float" | "string" | "char" | "bool" | "void" ;

global_decl    := type IDENT [ "[" INT_LIT "]" ] [ "=" literal ]
                  { "," IDENT [ "[" INT_LIT "]" ] [ "=" literal ] } ";" ;

func_def       := type IDENT "(" [ param_list ] ")" block ;
param_list     := param { "," param } ;
param          := type IDENT ;

block          := "{" { stmt } "}" ;

stmt           := local_decl
                | block
                | "if" "(" expr ")" stmt [ "else" stmt ]
                | "while" "(" expr ")" stmt
                | "switch" "(" expr ")" "{" { "case" literal ":" | "default" ":" | stmt } "}"
                | "break" ";"
                | "continue" ";"
                | "return" [ expr ] ";"
                | expr ";"
                | ";" ;

local_decl     := type var_init { "," var_init } ";" ;
var_init       := IDENT "[" INT_LIT "]"
                | IDENT [ "=" expr ] ;

expr           := assign_expr ;
assign_expr    := lor_expr [ "=" assign_expr ] ;
lor_expr       := lan_expr { "||" lan_expr } ;
lan_expr       := eq_expr { "&&" eq_expr } ;
eq_expr        := rel_expr { ( "==" | "!=" ) rel_expr } ;
rel_expr       := add_expr { ( "<" | "<=" | ">" | ">=" ) add_expr } ;
add_expr       := mul_expr { ( "+" | "-" ) mul_expr } ;
mul_expr       := unary_expr { ( "*" | "/" | "%" ) unary_expr } ;

unary_expr     := ( "!" | "+" | "-" | "++" | "--" ) unary_expr
                | postfix_expr ;

postfix_expr   := primary { "[" expr "]" | "++" | "--" } ;

primary        := INT_LIT
                | FLOAT_LIT
                | STRING_LIT { STRING_LIT }
                | CHAR_LIT
                | "true" | "false"
                | IDENT "(" [ arg_list ] ")"
                | IDENT
                | "print" "(" expr { "," expr } ")"
                | "scan" "(" [ expr ] ")"
                | "(" expr ")" ;

arg_list       := expr { "," expr } ;
literal        := INT_LIT | FLOAT_LIT | STRING_LIT | CHAR_LIT | "true" | "false" ;

```

## 2. Lexical Rules

| Element | Syntax / Rule | Examples | 
| ----- | ----- | ----- | 
| Line comment | `//` to end of line | `// comment` | 
| Block comment | `/* ... */` (multi-line supported) | `/* note */` | 
| Include (local) | `#include "path.c"` | `#include "math.c"` | 
| Include (system) | `#include <...>` (ignored) | `#include <stdio.h>` | 
| Integer literal | Decimal or hex `0x...` | `42`, `0xFF` | 
| Float literal | Digits with `.` or `e`/`E` exponent | `3.14`, `1e-5` | 
| String literal | Double-quoted; escapes `\n \t \r \" \\ \0` | `"hi\n"` | 
| Char literal | Single-quoted; escapes supported | `'a'`, `'\n'` | 
| Boolean literal | `true` or `false` | `true`, `false` | 

## 3. Operators & Precedence (Highest to Lowest)

| Precedence | Operators | Notes | 
| ----- | ----- | ----- | 
| 1 (Highest) | `a[i]`, `f(...)`, `x++`, `x--` | Array indexing (bounds-checked), calls, postfix inc/dec | 
| 2 | `!x`, `+x`, `-x`, `++x`, `--x` | Logical NOT returns `bool`; unary `-` works on numeric types | 
| 3 | `*`, `/`, `%` | `%` is `int` only; `*` and `/` auto-promote `int` → `float` | 
| 4 | `+`, `-` | `+` concatenates `string + string`; numeric ops auto-promote | 
| 5 | `<`, `<=`, `>`, `>=` | Returns `bool`; auto-promotes `int` vs `float` | 
| 6 | `==`, `!=` | Returns `bool`; compares `string` contents, auto-promotes numeric | 
| 7 | `&&` | Short-circuit logical AND; returns `bool` | 
| 8 | `||` | Short-circuit logical OR; returns `bool` | 
| 9 (Lowest) | `=` | Right-associative; infers target type for `scan(...)` | 

## 4. Quick Syntax Cheatsheet

### Declarations & Arrays

```
int a;                  // default 0
int b = 10;             // inline init
float x = 5;            // auto-promotes 5 -> 5.0
string s = "hello";     // GC-managed string
char c = 'Z';
bool ok = false;

int arr[5];             // fixed-size array (indices 0..4)
arr[0] = 99;

```

### I/O (`print` / `scan`)

```
print("no args\n");
print("a={}, x={}\n", a, x);     // {} inferred from argument type

int age;
age = scan("Age: ");             // parses int automatically
float gpa = scan("GPA: ");       // parses float automatically
string name = scan("Name: ");    // reads trimmed line

```

### Control Flow & Functions

```
int max(int x, int y) {
    if (x > y) return x;
    else return y;
}

int main() {
    int i = 0;
    while (i < 10) {
        i++;
        if (i == 3) continue;
        if (i == 7) break;
        print("{} ", i);
    }
    return 0;
}

```