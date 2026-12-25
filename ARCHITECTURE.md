# Foolish v2.4.0 — Архитектура компилятора

Краткий обзор модулей компилятора, графа зависимостей и основных контрактов кодогенерации для разработчиков.

## 1. Два компилятора в одном репозитории

- **Stage 0 (эталон, C99 v2.4.0)** — в корне: `foolish.h`, `lexer.c`, `parser.c`, `codegen.c`, `main.c`. Собирается в `foolish` / `foolish.exe`.
- **Stage 1/2 (self-hosted, v2.4.0 C99 + native x86_64)** — в `selfhost/`: `lexer.fooli`, `ast.fooli`, `parser.fooli`, `runtime.fooli`, `codegen.fooli`, `ir.fooli`, `native_rt.fooli`, `x86_64.fooli`, `elf64.fooli`, `pe64.fooli`, `toml.fooli`, `logo.fooli`, `main.fooli`. Проходит побайтовый бутстрап `stage1.c == stage2.c` (`12,720,006` байт) и **полную нативную самосборку без C/libc** на Windows (`win-x64` PE32+: `foolish_n2.exe == foolish_n3.exe`, `4,895,232` байт) и Linux (`elf-x64`: детерминированный `foolish_n1.elf`, `4,473,120` байт).

> **Важно:** при импортах в Foolish все `.fooli`-файлы объединяются в **одно плоское пространство имён** (`parse_file_with_imports` дедуплицирует повторные и циклические импорты).

## 2. Граф зависимостей

```mermaid
flowchart TD
    subgraph S0["Stage 0 (C99)"]
        H["foolish.h"]
        LC["lexer.c"] --> H
        PC["parser.c"] --> H
        CC["codegen.c"] --> H
        MC["main.c"] --> H
    end

    subgraph SH["Self-host (Foolish)"]
        LX["lexer.fooli"]
        AS["ast.fooli"] --> LX
        PA["parser.fooli"] --> LX
        PA --> AS
        RT["runtime.fooli"]
        CG["codegen.fooli"] --> LX
        CG --> AS
        CG --> RT
        IR["ir.fooli"] --> LX
        IR --> AS
        IR --> RT
        NR["native_rt.fooli"] --> RT
        X6["x86_64.fooli"] --> LX
        X6 --> IR
        EL["elf64.fooli"] --> LX
        EL --> X6
        PE["pe64.fooli"] --> LX
        PE --> X6
        TM["toml.fooli"] --> LX
        LG["logo.fooli"]
        MN["main.fooli"] --> LX
        MN --> AS
        MN --> PA
        MN --> CG
        MN --> IR
        MN --> NR
        MN --> X6
        MN --> EL
        MN --> PE
        MN --> TM
        MN --> LG
    end
```

## 3. Кто за что отвечает и с кем контактирует

### Self-host (`selfhost/`)
| Файл | Роль | Ключевой контракт / вход-выход |
| --- | --- | --- |
| `lexer.fooli` | Токены, лексер, диагностика | `diag_new`, `diag_error`, `diag_warn_span`, `diag_set_warnings`, `lex_file`/`lex_str`. Пишет `Error`/`Warning` с `^` в `stderr` (`write(2, ...)`), дедуплицирует предупреждения. |
| `ast.fooli` | Типы, узлы AST, deep-clone | `TypeNode`, `AttrInfo`, `ExprNode`, `StmtNode`, `FuncDecl`, `StructDecl`, `Program`, `ast_clone_*` (для дженериков и лямбд). |
| `parser.fooli` | Парсер v0.1–v1.1 + загрузчик `import` | `parse_file_with_imports(path, diag) -> Program`. Регистрирует исходники в `diag` и сливает все импортированные файлы. |
| `runtime.fooli` | `StrBuf` + дословные C99-рантаймы | `sb_*`, `rt_emit_tls_on/off`, `rt_emit_ftm_core` (ARC + Bacon-Rajan + Zones + `FlR_MemStats`), `rt_emit_try_runtime`, `rt_emit_throw_fmt`, `rt_emit_json_runtime`, `rt_emit_thread_runtime`, `rt_emit_clz64/ctz64/popcnt64/bswap*`. |
| `codegen.fooli` | Семантика, типы, дженерики, предупреждения, C99 | `cg_generate_ex(file, prog, diag, freestanding, target_kind, test_mode) -> CodegenResult` (`c_code`, `need_math`, `need_threads`, `test_count`, `ok`). Вызывает `diag_warn_span` и `rt_emit_*`. |
| `ir.fooli` | Линейный 3-адресный IR (v2.1b) + AST → IR + оптимизатор | `ir_lower_program_opt(ast_prog, diag, freestanding, default_abi, opt_enabled) -> IrProgram` (обёртки `ir_lower_program_ex`/`ir_lower_program`), `ir_optimize(prog)`, `ir_dump(prog) -> str`. Поддерживает `I8..I64`, `U8..U64`, `F64`, `Bool`, `Ptr`, `Void`, мономорфизируемые дженерики (`fn[T]`, вывод типов, рекурсия, `raw struct[T]`/`packed`/`union`, heap `struct[T]` вкл. самоссылочные и методы `self`, конструкторы и `type`-алиасы; неиспользуемые шаблоны не порождают IR), расширенный `asm(...)` (`IrAsmExt`: ограничения `=r`/`+r`/`r`/`=a`/`a`/`=d`/`d`/`=c`/`c`/`Nd`/`i`, clobber `memory`/`cc`/GPR, `rdtsc`/`cpuid`/`in*`/`out*`/`cr0..4`/`lgdt`/`lidt`/`invlpg`/`rdmsr`/`wrmsr`/барьеры/`add`/`sub`/`xor`/`xchg`), `raw struct`/`packed`/`union`, heap `struct`, кортежи `(T1, ...)`, `[T; N]`, `*T`, `ir_lit_fits`/`ir_promote_int`, `'A'` → `u8`, `tab[k](x)`, динамические `str` (предвычисление всех частей интерполяции в `show`, `to_str(enum)`), `T[]` (пустой `[]` без типа элемента → ошибка компиляции), `map[K, V]`, `try`/`catch`/`throw` (`IrSetjmp`/`IrLongjmp` + `_fl_rt_chk_div`), раскрутку `defer` при `throw` и ошибках рантайма (`IrDeferEntry.prev_slot`, запрет `goto`+`defer` в hosted-режиме), `__fl_syscall6`, `fn`-указатели и лямбды, `sret`, `u"..."`/`u16_len`, `volatile_load`/`volatile_store`, битовые интринсики, `@abi`/`@align`/`@export`/`@noreturn`/`@used`, O(1) FNV-1a хэш-таблицы, проверки безопасности и детерминированный оптимизатор (свёртка констант/переходов, алгебраические упрощения, strength reduction, локальное распространение копий, DCE чистых инструкций и недостижимых блоков; `--no-opt` / `-O0` отключает). |
| `native_rt.fooli` | Встроенный hosted Linux `ELF64` рантайм (v2.0d, 0% C, 0% libc) | `native_rt_source() -> str`: низкоуровневый исходник Foolish (`v2.0b` подмножество, 33 чанка `< 2000` байт, 0 `-Woverlength-strings`). Включает: segregated free-list аллокатор поверх `mmap` (`4 МБ` арены + `munmap`), `mem_alloc`/`mem_free`/`mem_copy`/`mem_set`, динамические `str` + `_fl_rt_chr_tbl` + `to_int`/`to_float`/`to_hex`/`to_bin`/`float_to_str`/`split`/`join`/`replace`/`trim`, `_FlRtList` (`T[]`, iterative bottom-up merge sort; OOB и `pop` пустого списка → `_fl_rt_throw`), `_FlRtMap` (FNV-1a/splitmix64, tombstone, resize ×2; отсутствующий ключ → `_fl_rt_throw("Key not found: " + key)`), файлы/ФС/процессы/время (`openat`/`read`/`write`/`getdents64`/`fork`/`execve`/`wait4`/`clock_gettime`/`nanosleep`/`chmod`/`unlink`/`rmdir`/`mkdir`/`getcwd`), `try`/`catch`/`throw` (`_fl_rt_try_push`/`pop`/`set_top`/`throw`), `_fl_rt_chk_div`, `_fl_rt_sys_{write,chmod,exit}`. Подключается **только** в hosted Linux `ELF64` (не подключается в `--freestanding`, `uefi-x64`, `win-x64`). |
| `x86_64.fooli` | Бинарный кодер `x86_64` (SysV + MS x64, v2.1b) | `x64_compile_ex_opt(ir, fmt, opt_enabled, diag) -> X64CodeResult` (обёртки `x64_compile_ex`/`x64_compile`). O(1) хэш-таблица `enc.syms`, сохранение `argc`/`argv`/`envp` в `_start` (только hosted Linux `ELF64`), `IrSyscall6`/`IrSetjmp`/`IrLongjmp`, эмиттер расширенного `asm` (`x64_emit_asm_ext`), барьер `compiler_barrier()` (`IrAsmSimple("")`), внутриблочный кэш регистров (`rax`/`rcx`/`rdx`/`r8..r11`) и короткие кодирования `imm8`/`imm32` для ALU/`cmp`/сдвигов/`IrCheckBounds` (отключаются `--no-opt` / `-O0`), `x64_emit_call_panic_raw` в hosted Linux `ELF64` вызывает `_fl_rt_throw` (перехватываемые `[T; N]` OOB, `null`-deref, `null`-`fn`, `/0`, overflow), корректный `INT64_MIN % -1 == 0` (при сохранении ошибки для `INT64_MIN / -1`), System V AMD64 и `@abi("ms")`, SSE2 `f64`, RIP-relative адресация, мини-рантаймы Linux (`syscall`) и Windows `KERNEL32.dll`, чистый код без `syscall` в `--freestanding`. |
| `elf64.fooli` | Генератор статических `ELF64` (`EM_X86_64`, v2.1b) | `elf64_build(code) -> u8[]`, `elf64_write_exe(path, code, make_exec, diag) -> bool`. `PT_LOAD` (`PF_R\|PF_X` от `0x400000` hosted / `0x100000` freestanding; `PF_R\|PF_W` для `.data`/`.bss`), **0 `PT_INTERP`**, не-загружаемая секция `.comment` (`\0Foolish v2.1b (native x86_64) - made by CarMezz (and gemini)\0`), O(1) хэш-сет для дедупликации `.symtab` + `.strtab`, `chmod 0755` в hosted-режиме. |
| `pe64.fooli` | Генератор `PE32+` (`AMD64`, `0x020B`, v2.1b) | `pe64_build(code) -> u8[]`, `pe64_write_exe(path, code, diag) -> bool`. MZ/DOS Stub (`int 21h`, `"Foolish v2.1b PE32+\r\nmade by CarMezz (and gemini)\r\n$"`, `e_lfanew=0x90`)/PE/COFF/PE32+ заголовки (`SectionAlignment=0x1000`, `FileAlignment=0x200`), секции `.text`/`.rdata`/`.data`/`.bss`/`.idata`/`.reloc`: `uefi-x64` (`BOOTX64.EFI`, `Subsystem=10`, **0 импортов DLL**, `.reloc`) и `win-x64` (`.exe`, `Subsystem=3`, `ImageBase=0x140000000`, `.idata` из `KERNEL32.dll`: `GetStdHandle`, `WriteFile`, `ExitProcess`). |
| `toml.fooli` | Парсер `foolish.toml` | `load_foolish_toml(path, diag) -> FoolishConfig` (`name`, `entry`, `output`, `target`, `cc`, `linker_script`, `freestanding`, `libs`, `cflags`, `ldflags`). |
| `logo.fooli` | Рендер `assets/logo.svg` для CLI | `print_foolish_info(ascii_only)` — 26×13 half-blocks TrueColor или ASCII (учитывает `NO_COLOR`). |
| `main.fooli` | CLI, кросс-компиляция, нативный бэкенд, `test`, `info` | `cli_main()` → `info`, `check`, `build`, `run`, `test`. По умолчанию `--backend c`; `--native` / `--backend native` / `--emit-ir` (`--no-opt` / `-O0` для отладки) сначала прогоняют `native_semantic_check` (`cg_generate_ex` на отдельном разобранном AST), затем в hosted Linux `ELF64` сливают `native_rt_source()` через `merge_native_rt` перед `ir_lower_program_opt` → `x64_compile_ex_opt` → `elf64_write_exe` (и без `native_rt` для `--freestanding`, `--target win-x64`, `--target uefi-x64`). `--emit-ir` печатает/сохраняет `ir_dump`. |

### Stage 0 (корень)
Все 4 `.c`-файла подключают только `foolish.h`: `lexer.c` (токены/диагностика), `parser.c` (AST + `import`), `codegen.c` (эталонная семантика, FTM, JSON, Threads, C99), `main.c` (CLI, `foolish.toml`, линковка UEFI/ELF, `test`).

## 4. Общие контракты генерации C99 и Native v2.1b (критично не рассинхронизировать)

- **Hosted `str` (C99):** `FlStr { const char *data; FlStrBuf *owner; }` (литералы `FL_STR("...")`). Во все C-функции (`printf`, `strcmp`, `strlen`, `fopen`, `extern`) передаётся `.data`; возврат `str` из `extern` оборачивается в `fl_str_wrap(...)`. В `--freestanding` `str` = `const char *`.
- **Native `x86_64` (`--native`, v2.1b):** `str` = указатель `IrPtr` на NUL-терминированную строку (`.rodata` или `mmap`-куча); перед `merge_native_rt` и IR lowering все нативные команды (`build --native`, `build --emit-ir`, `check --native`, `run --native`) выполняют `cg_generate_ex` на отдельном разобранном AST (`native_semantic_check`; `win-x64` без `--freestanding` — hosted); в hosted Linux `ELF64` автоматически сливается `selfhost/native_rt.fooli` (0% C, 0% libc, `heap struct`, `str`, `T[]`, `map[K, V]`, `try`/`catch`/`throw`, файлы/ФС/`exec`/`args`/`env`); в `--freestanding`, `--target uefi-x64` и `--target win-x64` `native_rt` НЕ подключается (0 `syscall` в freestanding); мономорфизация дженериков (`fn[T]`, `raw struct[T]`, `packed raw struct[T]`, `raw union[T]`, heap `struct[T]`) и расширенный `asm(...)` работают на всех целях (`--no-opt` / `-O0` отключает IR-оптимизатор и кэш регистров/`imm32`, сохраняя 100% идентичное поведение и не затрагивая `volatile_*`, `compiler_barrier()`, `try/catch`, `defer` и перехватываемые `/0`, `%0`, `INT64_MIN / -1`); все скаляры (вкл. IEEE-754 `f64`) и агрегаты живут в выровненных слотах `[rbp - off]`; все выражения интерполяции в `show` вычисляются до вывода первой строковой части; `_start` сохраняет `argc`/`argv`/`envp` при наличии `_fl_rt_argc/argv/envp`; при наличии top-level инструкций `_start` вызывает `__fl_top_level` (`rc=0`), а `fn main()` не вызывается автоматически (паритет со Stage 0); в hosted `--native` `defer` ставит скрытый try-фрейм (`goto`/метки + `defer` в одной функции запрещены), а `x64_emit_call_panic_raw` в hosted Linux `ELF64` вызывает `_fl_rt_throw`, поэтому `[T; N]` OOB, `null`-deref (`*p`, `p.field`), `null`-`fn` call, `/0` и `INT64_MIN / -1` перехватываются в `try/catch` с раскруткой `defer`, а вне `try` печатают `Error: <msg>` в `stderr` и завершаются с `rc=1` (`INT64_MIN % -1 == 0`); пустой `[]` без выводимого типа элемента — ошибка компиляции; бинарники несут стандартную подпись (`ELF64` `.comment`, `PE32+` DOS Stub `Foolish v2.1b`); весь код `.text` использует RIP-relative адресацию; `pe64.fooli` и `elf64.fooli` полностью детерминированы; `selfhost/main.fooli` полностью компилируется в чистый `ELF64` `build/foolish_n1` (и `n1 == n2` на `x86_64`).
- **Имена C-сущностей:** поля структур/юнионов — `_fl_f_<name>` (должно совпадать с `FlR_MemStats` в `runtime.fooli`), варианты `enum` — `_fl_e_<Enum>_<Var>`, поля кортежа — `_fl_t_0..7`, `FN_` / `AM_` / `AS_` / `_R_` для `type_key` (должно совпадать с `Fl_FN_v_R_void` и `fl_chk_FN_v_R_void` в `rt_emit_thread_runtime`).
- **Списки/словари:** `FlL_<elem_key>` (`fl_lnew_`/`fl_lof_`/`fl_lpush_`...) и `Fl_M_<kk>_<vk>` (`fl_mnew_`/`fl_mset_`/`fl_mget_`...).
- **`try` / `defer` / `volatile`:** если в программе есть хотя бы один `try`, функции с `defer` оборачиваются в `TryDeferCtx` (`bool volatile _fl_df_*`). Локальные переменные в функциях с `try`/`TryDeferCtx` получают `volatile`. `break`/`continue` снимают фреймы `_fl_try_top` до `loop_try_stack`.
- **`--freestanding`:** только `<stdbool.h>`, `<stddef.h>`, `<stdint.h>` + явные `extern`-заголовки, **0 символов libc**.

## 5. Остальные каталоги

- `assets/logo.svg` — исходный векторный логотип (точные координаты полигонов захардкожены ×100 в `selfhost/logo.fooli` и `examples/os_hello/kernel.fooli`).
- `examples/` — hosted-демо (`hello`, `fib`, `v02_demo`..`v09_demo`, `v03_lib.fooli`), `v10_test.fooli` (`@test`), `v08_project/` (тест `foolish.toml`), freestanding (`kernel_stub`, `v05_kernel`, `v06_kernel`, `v08_kernel`, `v09_uefi_stub`), `os_hello/` (`boot_info.fooli`, `boot.fooli` UEFI, `kernel.fooli` ELF + логотип, `kernel.ld`, `foolish.toml`).
- `tests/selfhost_regressions/` — 4 позитивных (`bug1`..`bug4`) и 1 негативный (`bug5_dup_func_neg.fooli`) регрессионных теста self-hosted компилятора.
- `tests/native/` — 15 тестов нативного бэкенда `x86_64` (`01_arith`..`06_defer`, `07_regress`, `08_safety`, `09_v20b_features`, `10_narrow_addr`, `11_heap_collections`, `12_defer_unwind`, `13_generics_asm`, `14_opt_correctness`, `15_catch_null_oob`).
- `build/` — временные артефакты бутстрапа (`foolish_s1`, `foolish_s2`, `stage1.c`, `stage2.c`, `foolish_n1`, `foolish_n1_chk`, `foolish_n2`).
- `DOCS.md` — спецификация языка; `README.md` и `selfhost/README.md` — обзор и CLI.

## 6. Сборка и тестирование

- На файловых системах, смонтированных с `noexec`, исполняемые бинарники запускаются через `${TMPDIR:-/tmp}`.
- `make` — сборка Stage 0 (`./foolish`).
- `make test` — проверка Stage 0 (hosted, `v08_project`, `v10_test`, freestanding `0 libc`, `kernel.elf` без `INTERP`).
- `make selfhost` — бутстрап Stage 0 → 1 → 2 и `cmp build/stage1.c build/stage2.c`.
- `make test-selfhost` — бутстрап + diff Stage 0 vs Stage 2 (примеры + `v08_project` + регрессии), `info`, `v08_demo` (`live=0 bytes=0 zone=0`), `v10_test`, ASan+UBSan, freestanding `0 libc`, негативные тесты.
- `make selfhost-native` — нативный бутстрап `build/foolish_s2 build --native selfhost/main.fooli -o build/foolish_n1`, проверка детерминизма (`n1 == n1_chk`), `readelf -h -l -s` + `readelf -p .comment` (`0 PT_INTERP`, `ET_EXEC`, `EM_X86_64`, `.comment` `"Foolish v2.1b"`, `.symtab`), `llvm-objdump -d` (`0 (bad)`, `0 <unknown>`), а на `x86_64`/`qemu-x86_64` — запуск `foolish_n1`, сборка `hello`/`fib` и проверка неподвижной точки `foolish_n1 == foolish_n2`.
- `make test-native` — `selfhost-native` + сборка чистых `ELF64` (`hello`, `fib`, `tests/native/01..15`, freestanding `kernel_stub.fooli` и `os_hello/kernel.fooli`), `--no-opt` проверка `14_opt_correctness` (сравнение размера `.text` и вывода), расширенный `asm(...)` (`rdtsc`/`cpuid`/`cr3`/`lgdt`/`lidt`/`invlpg`/`rdmsr`/`wrmsr`/`in*`/`out*`/барьеры/`add`/`sub`/`xor`/`xchg` + `-M suffix` для GNU `objdump` + негативный тест с `^`), негативные проверки безопасности (`_fl_rt_panic`, `rc=1`, `stderr`), негативные тесты типизации (`check --native` и `build --native` с `^`), `.comment`/`.symtab`/`@export`, сборка `PE32+` (`uefi-x64` и `win-x64` с проверкой DOS Stub `Foolish v2.1b`), валидация `readelf`, Python PE32+ checker, `llvm-objdump`/`objdump`, детерминизм, негативный тест и побайтовый `diff` с `./foolish` на `x86_64`/`qemu-x86_64`.
- `make test-asan` — ASan+UBSan для Stage 0 (`v07_demo`, `v08_demo`, `v10_test`).

## 7. Навигация по исходникам

- Синтаксис / новый токен → `lexer.fooli` → `ast.fooli` → `parser.fooli` → `codegen.fooli` (+ `ir.fooli` для native).
- Нативный IR / lowering → `ir.fooli`; hosted Linux `ELF64` рантайм → `native_rt.fooli`; кодер `x86_64` / ABI / SSE2 / `syscall6` / `setjmp`/`longjmp` / мини-рантаймы → `x86_64.fooli`; `ELF64`/`.symtab` → `elf64.fooli`; `PE32+` (`win-x64`/`uefi-x64`) → `pe64.fooli`.
- Новый builtin / C-рантайм → `runtime.fooli` (если многострочный рантайм) + `cg_is_builtin_name` и `cg_gen_builtin` в `codegen.fooli`.
- Типы / дженерики / `try` / `defer` / FTM → только `codegen.fooli` (сверка с `codegen.c`).
- Флаги CLI / `foolish.toml` / линковка → `main.fooli` / `toml.fooli` (сверка с `main.c`).
- Логотип → `assets/logo.svg` → `selfhost/logo.fooli` (терминал) и `examples/os_hello/kernel.fooli` (UEFI GOP).
