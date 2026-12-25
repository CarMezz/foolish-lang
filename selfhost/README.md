# Foolish Self-Hosted Compiler (`v2.4.0` — C99 + Native `x86_64`)

Модульный self-hosted компилятор языка **Foolish** (`.fooli`), полностью написанный на чистом Foolish без сторонних библиотек. По умолчанию (`--backend c`) компилирует `.fooli` в чистый детерминированный ISO C99 со **100% паритетом со Stage 0** (`v1.1.0`) и проходит 3-ступенчатый бутстрап (`stage1.c == stage2.c`). Начиная с **v2.0a–v2.1b**, включает собственный оптимизирующий нативный бэкенд **`x86_64` + генераторы статических `ELF64` и `PE32+` + встроенный hosted Linux рантайм `native_rt.fooli`** (`--native` / `--backend native` / `--no-opt` / `-O0` / `--emit-ir`, `--target elf-x64|win-x64|uefi-x64`) с **0% C, 0% libc и без вызова `gcc`/`clang`/`lld`**, с обязательной семантической проверкой типов перед IR и полной нативной самосборкой `selfhost/main.fooli -> build/foolish_n1`.

## Архитектура

| Файл | Назначение |
| --- | --- |
| `foolish.toml` | Конфигурация самосборки (`entry = "main.fooli"`, `output = "../build/foolish_s1"`). |
| `lexer.fooli` | Токены, лексер (dec/hex/bin/float, char, интерполяция, `"""..."""`, `u"..."`), диагностика `Error`/`Warning` с указателем `^` и дедупликацией предупреждений (`stderr`). |
| `ast.fooli` | AST-типы, атрибуты (`AttrInfo`), выражения/инструкции и глубокое клонирование для мономорфизации дженериков и лямбд. |
| `parser.fooli` | Рекурсивный парсер полного синтаксиса Foolish v0.1–v1.1 и загрузчик `import "..."`. |
| `runtime.fooli` | `StrBuf` и точные генераторы C99-рантайма (FTM ARC + Bacon-Rajan + Zones + `weak`, RFC 8259 JSON, `Thread`/`Mutex` + TLS + рекурсивный лок, битовые примитивы). |
| `codegen.fooli` | Проверка типов и дубликатов, мономорфизируемые дженерики, незахватывающие лямбды, кортежи, `raw union`, `static_assert`, расширенный `asm`, атрибуты, предупреждения, `TryDeferCtx` (`defer` при `throw`/`return` + `volatile` под `-O2`), `break`/`continue` unwind `_fl_try_top`, `is_ref` для `raw struct`/`raw union` `self`, полный FTM и стерильный `--freestanding` (0 символов libc). |
| `ir.fooli` | **(v2.1b)** 3-адресный линейный IR, понижение AST → IR (`ir_lower_program_opt`), мономорфизация дженериков, расширенный `asm(...)`, оптимизатор IR (`ir_optimize`), раскрутка `defer`, перехват ошибок рантайма в `try`/`catch`, ошибка на пустой `[]` без выводимого типа элемента, предвычисление интерполяции в `show` и `ir_dump` (`--emit-ir`). |
| `native_rt.fooli` | **(v2.4.0)** Встроенный hosted-рантайм для Linux `ELF64` и Windows `win-x64` (`KERNEL32.dll`, 0% C, 0% libc): `mmap`/`VirtualAlloc`-аллокатор, динамические `str`, `T[]`, `map[K, V]`, файлы/ФС/`exec`/`args`/`env`, `try`/`catch`/`throw`, `Mutex`, UTF-16/байтовые строки, `time_us`/`time_ns`, `mem_write_file`/`mem_read_file`, 24 pure IEEE-754 math builtins. |
| `x86_64.fooli` | **(v2.4.0)** Детерминированный бинарный кодер `x86_64` (`x64_compile_ex_opt`, SysV + MS x64 ABI, SSE2 `f64`, `IrF32ToF64`/`IrF64ToF32`, фрейм `[rbp - off]`, Windows PE32+/UEFI 4 KiB stack guard-page probe, `X64_DFIX_STR`/`X64_DFIX_FUNC` для OOP vtable и interface table, `setjmp`/`longjmp` с сохранением `RSI`/`RDI`, 7 Win64 IAT-санков `KERNEL32.dll`, RIP-relative адресация). |
| `elf64.fooli` | **(v2.4.0)** Генератор статических `ELF64` (`ET_EXEC`, `EM_X86_64`, little-endian, `0 PT_INTERP`, `PT_LOAD` `R E` + опционально `RW`, `.comment` `Foolish v2.4.0`, `.symtab`/`.strtab`, `chmod 0755` для hosted). |
| `pe64.fooli` | **(v2.4.0)** Генератор `PE32+` (`AMD64`, `0x020B`, DOS Stub `Foolish v2.4.0`, 16 MiB stack reserve, `uefi-x64` `BOOTX64.EFI` с `Subsystem=10` и 0 DLL-импортов, `win-x64` `.exe` с `Subsystem=3` и 7 импортами `KERNEL32.dll`, `iat_sz = 64`). |
| `toml.fooli` | Встроенный парсер `foolish.toml` (`name`, `entry`, `output`, `target`, `cc`, `linker_script`, `freestanding`, `libs`, `cflags`, `ldflags`). |
| `logo.fooli` | Векторный целочисленный растеризатор официального логотипа `assets/logo.svg` (TrueColor half-blocks `▀`/`▄`/`█` и `--ascii`/`NO_COLOR`). |
| `main.fooli` | CLI (`--version`/`-V`, `info`, `build`, `check`, `run`, `test`), выбор бэкенда (`--backend c` по умолчанию, `--native` / `--backend native`, `--emit-ir`), обязательная семантическая проверка (`native_semantic_check` → `cg_generate_ex` на изолированном AST) перед IR в нативных режимах, `run --native` (прямой запуск на `x86_64` или через `qemu-x86_64`), кросс-компиляция (`--target uefi-x64|win-x64|elf-x64|<triple>`, `--cc`, `--linker-script`, `--cflag`, `--ldflag`, `-c`, `-l<lib>`), `ld.lld` split-link, `--deny-warnings`/`--no-warnings`, `TMPDIR`. |

## Сборка, бутстрап и тестирование

```sh
# 3-ступенчатый бутстрап (0 предупреждений C99, stage1.c == stage2.c):
make selfhost

# Полная верификация паритета C99-бэкенда (Stage 0 vs Stage 2, v10_test, info, регрессии, freestanding 0 libc, ASan, негативные тесты):
make test-selfhost

# Проверка нативного бэкенда x86_64 + ELF64 (0% C, без gcc/clang/ld):
make test-native
```

Выход `make selfhost`:

```text
BOOTSTRAP OK: stage1.c == stage2.c (byte-for-byte identical)
```

## Команды CLI

```sh
build/foolish_s2 --version | -V                 # Foolish 1.2.0
build/foolish_s2 info [--ascii | --no-color]    # Компактный логотип + сводка
build/foolish_s2 check [file.fooli] [--native | --backend <c|native>] [--no-opt | -O0] [--freestanding] [--target <t>] [--deny-warnings | --no-warnings]
build/foolish_s2 build [file.fooli] [-o out] [--emit-c | --emit-ir] [--native | --backend <c|native>] [--no-opt | -O0] [--freestanding] [-c]
                       [--target uefi-x64|elf-x64|<triple>] [--cc <cc>]
                       [--linker-script <file.ld>] [--cflag <f>...] [--ldflag <f>...] [-l<lib>...]
                       [--deny-warnings | --no-warnings]
build/foolish_s2 run [--native | --backend <c|native>] [--no-opt | -O0] [--deny-warnings | --no-warnings] [file.fooli | --] [args...]
build/foolish_s2 test [file.fooli | dir] [--deny-warnings | --no-warnings]
```

## Исправления `v1.2a` -> `v1.2b` и паритет `v1.2.0`

- Исправлены 5 регрессий self-hosted компилятора (`break`/`continue` внутри `try`, `defer` при явном и рантайм `throw` + изоляция при нескольких `return`, `volatile` для локальных переменных в `try`/`catch` под `-O2`, методы `raw struct`/`raw union` через `->`, проверка дубликатов функций и всех объявлений верхнего уровня).
- Полный 100% паритет со Stage 0: функциональные типы `fn(...) -> R`, кортежи `(T1, T2, ...)`, `raw union`/`packed raw union`, `"""..."""`, мономорфизируемые дженерики `fn[T]`/`struct[T]`/`raw struct[T]`/`raw union[T]`, незахватывающие лямбды + `sort_by`, атрибуты `@abi`/`@align`/`@section`/`@export`/`@noreturn`/`@used`/`@test`, расширенный `asm(...)`, `volatile_load`/`volatile_store`/`compiler_barrier()`, `clz64`/`ctz64`/`popcnt64`/`bswap16/32/64`, `u"..."`/`u16_len`, `static_assert`, FTM (ARC + Bacon-Rajan + `weak` + `zone`/`keep` + `MemStats`), RFC 8259 JSON, `Thread`/`Mutex`, `foolish.toml`, `foolish test`, предупреждения и логотип `assets/logo.svg`.

## Обновление `v2.1b` — оптимизирующий нативный бэкенд `x86_64` + `ELF64` + `PE32+`

- Полный автономный конвейер (`ir.fooli`, `native_rt.fooli`, `x86_64.fooli`, `elf64.fooli`, `pe64.fooli`): обязательная семантическая проверка типов (`cg_generate_ex` на отдельном AST) перед IR во всех нативных командах, генерация оптимизированного машинного кода `x86_64`, статических `ELF64` (`.comment` `Foolish v2.1b`, `.symtab`, `0 PT_INTERP`) и `PE32+` (DOS Stub `Foolish v2.1b`, `uefi-x64` и `win-x64`) напрямую из Foolish без `gcc`/`clang`/`lld` и `libc`.
- Поддерживаются: `i8..i64`, `u8..u64`, `float` (SSE2 `f64`), `bool`, `ptr`, `*T`, дженерики (`fn[T]`, `raw struct[T]`, `packed raw struct[T]`, `raw union[T]`, heap `struct[T]`, вывод типов, рекурсия, `type`-алиасы, методы `self`), расширенный `asm(...)` для `x86_64`, IR/`x86_64`-оптимизатор (с `--no-opt` / `-O0`), кортежи, `raw struct`/`packed`/`union`, heap `struct` с методами, динамические `str`/`T[]`/`map[K, V]`, `try`/`catch`/`throw` с раскруткой `defer` (вкл. перехват `[T; N]` OOB, `null`-deref, `null`-`fn`, `/0` и `INT64_MIN / -1` через `_fl_rt_throw`), файлы/ФС/`exec`/`args`/`env`, `fn`-указатели и лямбды, `sret`, `@abi`/`@align`/`@export`/`@noreturn`/`@used`, `u"..."`/`u16_len`, `volatile_load`/`volatile_store`, битовые примитивы, `assert`/`static_assert`.
- Неподдерживаемые конструкции (`zone`/`keep`, `json`, потоки, `ask`, `weak` и произвольные `extern` в hosted-режиме), ошибки типов и пустой `[]` без типа элемента отклоняются с диагностикой и указателем `^`.
- Проверить конвейер можно командами `make selfhost-native` и `make test-native` (тесты `tests/native/01..15`, `--no-opt`, расширенный `asm(...)` с `-M suffix` для GNU `objdump`, safety-кейсы, негативные тесты типизации, freestanding `kernel_stub.elf`/`os_hello/kernel.elf`, `PE32+` `uefi-x64`/`win-x64`). Подробности — в [DOCS.md](../DOCS.md#12-нативный-бэкенд-x86_64-native_rtfooli-и-нативная-самосборка-v21b).
