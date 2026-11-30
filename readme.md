# C Aeolian

**C Aeolian** is a minimal, statically typed, pointer-free C dialect and bytecode VM forked from Robert Swierczek's C4. It keeps C's familiar structure (`int main()`, `{ ... }` blocks, `if`/`else`, `while`) while adding native `float`, `string` (with mark-and-sweep garbage collection), `bool`, fixed-size bounds-checked arrays, and Rust-style `{}` I/O with zero header boilerplate.

## Key Features

- **Static Types:** `int`, `float` (64-bit), `string`, `char`, `bool`, and `void`
- **Automatic Promotion:** `int` values automatically promote to `float` in mixed arithmetic, comparisons, assignments, and `return` statements
- **Pointer-Free & Memory Safe:** No `*`, `&`, `malloc`, or `free`; heap-allocated strings are managed automatically by a mark-and-sweep garbage collector
- **Built-in I/O:** `print` with `{}` placeholders and `scan` with automatic target-type parsing (no `%d` / `%s` specifiers or `<stdio.h>` required)
- **Fixed-Size Arrays:** Bounds-checked local and global arrays (`int nums[5];`)
- **Minimal Control Flow:** `if` / `else`, `switch` / `case` / `default`, and `while` loops (with `break` and `continue`)
- **File Includes:** `#include "file.c"` inlines local source files (`#include <...>` system headers are ignored gracefully)

## Building & Running

Compile `c_aeolian.c` with any standard C compiler:

```bash
gcc -O2 c_aeolian.c -o caeolian
```

Run a **C Aeolian** source file:
Linux/macOS
```bash
./caeolian program.c
```
Run a **C Aeolian** source file:
Windows
```bash
caeolian.exe program.c
```
or it can be added to PATH and run like
```bash
caeolian program.c
```

## Quick Example

```c
#include "helpers.c"

int main() {
    int age;
    float gpa;
    string name;
    bool active = true;

    age = scan("enter age: ");
    gpa = scan("enter gpa: ");
    name = scan("enter name: ");

    print("name: {}, age: {}, gpa: {}, active: {}\n", name, age, gpa, active);

    // Automatic int -> float promotion
    float next_gpa = gpa + 1;
    print("next_gpa: {}\n", next_gpa);

    // String concatenation and comparison
    string greeting = "Hello, " + name;
    if (name == "Alice") {
        print("{}\n", greeting);
    }

    // Fixed-size array with while loop
    int nums[5];
    int i = 0;
    while (i < 5) {
        nums[i] = i * 10;
        i++;
    }
    print("nums[3] = {}\n", nums[3]);

    return 0;
}
```

## Type & Runtime Behavior

| Type | Representation | Default Value | `print("{}")` Output | `scan("...")` Parsing |
| :--- | :--- | :--- | :--- | :--- |
| `int` | 64-bit signed integer | `0` | Integer (`42`) | Base-10 integer |
| `float` | 64-bit IEEE double | `0` | Compact float (`3.75`) | Floating-point number |
| `string` | GC-managed UTF-8 string | `""` | Raw text | Full input line (trimmed) |
| `char` | 8-bit character | `'\0'` | Single character (`A`) | First character of line |
| `bool` | Boolean (`true` / `false`) | `false` | `true` or `false` | `true`/`1`/`yes`/`y` → `true`, else `false` |

## Limitations by Design

- **No pointers:** `*` (dereference), `&` (address-of), `malloc`, `free`, and `sizeof` are removed.
- **No `for` loops:** Use `while` loops (with `break` and `continue`).
- **Constant global initializers:** Global variables may only be initialized with literal constants (`int x = 10;`), and global arrays cannot use `{ ... }` initializer lists.
- **Bounds checking:** Indexing outside `[0, size)` halts execution with a runtime error.