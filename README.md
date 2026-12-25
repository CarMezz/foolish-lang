<p align="center">
  <img src="assets/logo.svg" alt="Foolish Logo" width="128" height="128">
</p>

# Foolish v2.4.0 (Full Parity: Stage 0 C99 + Stage 1/2 Self-Hosted + Native x86_64)

> Практический гайд по программированию от основ до ООП, `--freestanding` и нативной сборки `x86_64`: [GUIDE.md](GUIDE.md).
> Подробный список изменений, исправлений, проверенных тестов и честный статус синхронизации `selfhost/` см. в [V22_CHANGELOG.md](V22_CHANGELOG.md).

**Foolish** (`.fooli`) — компилируемый системный язык программирования, сочетающий **читаемость в духе Python**, **скорость чистого C99 `-O2`**, **Трёхконтурную память (FTM)** без stop-the-world GC, **чистый `--freestanding`-режим (0 символов libc)** для загрузчиков UEFI и ядер ОС, а начиная с **v2.0a–v2.1b** — ещё и **собственный оптимизирующий нативный бэкенд `x86_64` + генераторы статических `ELF64` и `PE32+` + встроенный hosted-рантайм `native_rt.fooli`** прямо внутри `selfhost/` (0% C, без вызова `gcc`, `clang`, `lld` и `libc`), доведённый до **полной нативной самосборки `selfhost/main.fooli -> build/foolish_n1`** (`n1 == n2` на `x86_64`), с обязательной **проверкой типов и семантики перед IR**, поддержкой **дженериков**, **расширенного `asm(...)`**, **IR/`x86_64`-оптимизатора** (`--no-opt` / `-O0`), раскрутки `defer`, перехвата ошибок рантайма (вкл. `[T; N]` OOB, `null`-разыменование и `null`-вызов `fn`) в `try/catch`, точного порядка вычисления интерполяции в `show` и стандартных подписей компилятора (`ELF64 .comment` и `PE32+ DOS Stub`).

Эталонный компилятор Stage 0 написан на чистом ISO C99 без сторонних библиотек (`foolish.h`, `lexer.c`, `parser.c`, `codegen.c`, `main.c`), а self-hosted компилятор Stage 1/2 живёт в [selfhost/](selfhost/) и проходит побайтовый бутстрап `stage1.c == stage2.c` (`--backend c` по умолчанию + `--native` / `--backend native` для Linux `ELF64`, Windows `win-x64` `.exe` и UEFI `uefi-x64` `BOOTX64.EFI`).

## Быстрый старт

```sh
# 1. Сборка компилятора (0 предупреждений с -std=c99 -O2 -Wall -Wextra -Wpedantic)
make

# 2. Версия и информация с векторным логотипом
./foolish --version          # Stage 0 (C99): Foolish 2.4.0
build/foolish_s2 --version   # Stage 2 (self-hosted): Foolish 2.4.0
build/foolish_n2 --version   # Native x86_64 (0% C, 0% libc): Foolish 2.4.0
build/foolish_s2 info        # Компактный TrueColor-логотип + сводка (--ascii / --no-color)

# 3. Полный тестовый прогон Stage 0 (hosted-примеры, @test, freestanding 0 libc, os_hello)
make test

# 4. Бутстрап и полный прогон self-hosted компилятора (100% паритет + дифф со Stage 0)
make selfhost
make test-selfhost

# 5. Нативный бэкенд x86_64 + ELF64 + PE32+ + нативная самосборка (0% C, без gcc/clang/lld)
make selfhost-native
make test-native
build/foolish_s2 build --emit-ir examples/fib.fooli -o fib.ir
build/foolish_s2 build --native examples/hello.fooli -o hello
build/foolish_s2 build --native selfhost/main.fooli -o build/foolish_n1
build/foolish_s2 build --native --freestanding examples/os_hello/kernel.fooli -o kernel.elf
build/foolish_s2 build --native --target uefi-x64 examples/os_hello/boot.fooli -o BOOTX64.EFI
build/foolish_s2 build --native --target win-x64 examples/hello.fooli -o hello.exe
build/foolish_s2 run --native examples/hello.fooli   # на x86_64 или через qemu-x86_64

# 6. Проверка ключевых FTM-примеров под AddressSanitizer + UBSan
make test-asan

# 7. Проверка без вызова C-компилятора
./foolish check examples/hello.fooli
build/foolish_s2 check --native examples/hello.fooli

# 8. Запуск программы
./foolish run examples/hello.fooli

# 9. Запуск встроенных юнит-тестов (@test)
./foolish test examples/v10_test.fooli

# 10. Сборка в бинарник или C99
./foolish build examples/v08_demo.fooli -o v08_demo
./foolish build --emit-c examples/hello.fooli -o hello.c
```

> В проектах с `foolish.toml` команды `foolish build`, `foolish check`, `foolish run` и `foolish test` можно вызывать без указания имени файла.
>
> Цели `Makefile`: `make` (сборка `./foolish`), `make test` (полный прогон Stage 0 hosted/freestanding примеров и `os_hello`), `make selfhost` (3-ступенчатый бутстрап `stage1.c == stage2.c`), `make test-selfhost` (сравнение Stage 0 vs Stage 2 на всех примерах и регрессиях, `v10_test.fooli`, `foolish info`, freestanding `0 libc`, негативные тесты и FTM/ASan), `make selfhost-native` (полная нативная самосборка `build/foolish_s2 build --native selfhost/main.fooli -> build/foolish_n1`, детерминизм, `readelf` incl. `.comment`, `llvm-objdump`, а на `x86_64`/`qemu-x86_64` — `foolish_n1 == foolish_n2`), `make test-native` (`selfhost-native` + сборка чистых `ELF64` для `hello`, `fib`, `tests/native/01..15`, `--no-opt`, расширенный `asm(...)`, `--freestanding` `kernel_stub.fooli`/`os_hello/kernel.fooli`, `PE32+` `uefi-x64`/`win-x64` с проверкой DOS Stub, safety-кейсов, негативных тестов типизации, детерминизма и `diff` с `./foolish` при наличии `x86_64`/`qemu-x86_64`), `make test-asan`, `make clean`.

## Возможности Foolish 2.2.0 (Stage 0)

| Область | Что входит |
| --- | --- |
| **ООП и интерфейсы (v2.2.0, Stage 0)** | `struct Child extends Parent`, `raw struct Child extends Parent`, vtable (`FlV_*`), `super.method()`, `expr is TypeName`, `interface` + множественный/унаследованный `implements` (fat-pointer), `global` `struct`/`interface`/`list`/`map`, `try ... finally ... end` (с `catch` и без, включая `break`/`continue`/`return`). Подробности: [V22_CHANGELOG.md](V22_CHANGELOG.md) |
| **Новые builtins (v2.2.0, Stage 0)** | `sin`/`cos`/`tan`/`atan2`/`asin`/`acos`/`sinh`/`cosh`/`tanh`/`floor`/`ceil`/`round`/`fabs`/`fmod`/`exp`/`log`/`log2`/`log10`/`cbrt`/`hypot`/`is_nan`/`is_inf`, `time_us`/`time_ns`, `char_at`/`str_hash`, `mem_write_file`/`mem_read_file`, 0-libc `peek_f32`/`poke_f32`/`peek_f64`/`poke_f64`, `rotl64`/`rotr64` |
| **Типы и данные** | `int`, `i8`/`i16`/`i32`, `u8`/`u16`/`u32`/`u64`, `float`, `bool`, `str`, `"""..."""`, `u"..."` (UTF-16), `ptr`, `*T`, `fn(...) -> ...`, кортежи `(A, B)`, `[T; N]`, `T[]`, `map[K, V]`, `enum`, `struct`, `raw struct` / `packed raw struct`, `raw union` / `packed raw union`, `type` алиасы |
| **Дженерики и ФП** | Мономорфизируемые `fn[T]`, `struct[T]`, `raw struct[T]`, `raw union[T]`, вывод типов, незахватывающие лямбды (`fn(x: int) -> int = x * x`), `sort_by` |
| **Память (FTM)** | 3 контура без STW-пауз: **ARC** + **Bacon-Rajan** (циклы + `weak`) + линейные **зоны `zone`/`keep`** с авто-продвижением и опциональной потокобезопасностью (`Thread`/`Mutex`) |
| **Стандартная библиотека (hosted)** | Файлы и ФС, строки, математика, `rand`, `time_ms`, `sleep`, `exec`, `args`, `env`, RFC 8259 **JSON**, потоки `Thread`/`Mutex`, `try/catch/throw`, `defer`, `assert` |
| **Bare-metal и UEFI** | `--freestanding` (0 символов libc), `--target uefi-x64` / `win-x64` / `elf-x64` / custom triple, `--cc`, `-c`, `--linker-script`, `@abi("ms"\|"sysv")`, `@align`, `@section`, `@export`, `@noreturn`, `@used`, расширенный `asm(...)`, `volatile_load`/`volatile_store`, `compiler_barrier()`, `clz64`/`ctz64`/`popcnt64`/`bswap16/32/64`, `static_assert` |
| **Self-hosted компилятор (v1.2.0)** | Модульный компилятор в [selfhost/](selfhost/) со 100% паритетом со Stage 0 (`stage1.c == stage2.c`), `foolish info [--ascii]`, `make selfhost`, `make test-selfhost` |
| **Нативный бэкенд `x86_64` / `ELF64` / `PE32+` (v2.1b)** | Конвейер `cg_generate_ex` (семантический чекер на изолированном AST) → `ir.fooli` + `native_rt.fooli` → `x86_64.fooli` → `elf64.fooli` / `pe64.fooli` (0% C, без `gcc`/`clang`/`lld`): мономорфизируемые дженерики (`fn[T]`, `raw struct[T]`, `packed raw struct[T]`, `raw union[T]`, heap `struct[T]`, вывод типов, методы `self`, `type`-алиасы), расширенный `asm(...)` (`=r`/`+r`/`r`/`=a`/`=d`/`=c`/`Nd`/`i`, clobber, `rdtsc`/`cpuid`/`in*`/`out*`/`cr0..4`/`lgdt`/`lidt`/`invlpg`/`rdmsr`/`wrmsr`/барьеры/`add`/`sub`/`xor`/`xchg`), детерминированный оптимизатор IR (свёртка констант/переходов, strength reduction, copy prop, DCE) и `x86_64` (внутриблочный кэш регистров, `imm8`/`imm32`, флаг `--no-opt` / `-O0`), встроенный hosted Linux рантайм (`mmap`, `str`, `T[]`, `map[K, V]`, `try`/`catch`/`throw`, файлы/ФС/`exec`/`args`/`env`), полная раскрутка `defer` и перехват `[T; N]` OOB / `null`-deref / `null`-`fn` / `/0` / переполнения деления через `_fl_rt_throw`, предвычисление интерполяции в `show`, подписи компилятора (`ELF64 .comment` и `PE32+ DOS Stub` `Foolish v2.1b`), Windows `.exe` (`KERNEL32.dll`), UEFI `BOOTX64.EFI` (0 импортов), `make selfhost-native` (`foolish_n1`, `n1 == n2` на `x86_64`), `make test-native` и `tests/native/` (`01`..`15`) |
| **Диагностика, тесты и стабильность (v1.0–v2.1b)** | Вывод исходной строки и указателя `^` для всех ошибок (включая семантическую проверку типов перед IR в `--native`/`--emit-ir`, пустой `[]` без выводимого типа, неподдерживаемые конструкции native, неподдерживаемые `asm`-шаблоны и запрет `goto`+`defer` в hosted-режиме), предупреждения, `--deny-warnings`, `--no-warnings`, `foolish check`, `@test` и `foolish test`, `make test` / `make test-selfhost` / `make selfhost-native` / `make test-native` / `make test-asan` |

## Пример диагностики

```text
Error [app.fooli:4:9]: Assignment type mismatch: expected int, got str
   4 |     x = "hello"
     |         ^
```

## Документация и примеры

- Полная спецификация языка: [DOCS.md](DOCS.md)
- Карта архитектуры компилятора: [ARCHITECTURE.md](ARCHITECTURE.md)
- Self-hosted компилятор и нативный бэкенд `x86_64`/`ELF64`: [selfhost/README.md](selfhost/README.md)
- Тесты нативного бэкенда (`v2.0a`–`v2.1b`): [tests/native/](tests/native/) (`01`..`15`)
- Простой старт: [examples/hello.fooli](examples/hello.fooli), [examples/fib.fooli](examples/fib.fooli)
- Обзор возможностей v0.7–v0.9: [examples/v07_demo.fooli](examples/v07_demo.fooli), [examples/v08_demo.fooli](examples/v08_demo.fooli), [examples/v09_demo.fooli](examples/v09_demo.fooli)
- Проект с `foolish.toml`: [examples/v08_project/](examples/v08_project/)
- Юнит-тесты `@test`: [examples/v10_test.fooli](examples/v10_test.fooli)
- **UEFI-загрузчик + bare-metal ядро (`0 libc`)**: [examples/os_hello/](examples/os_hello/) ([README](examples/os_hello/README.md))

```sh
# Проверка и сборка связки UEFI + ядро:
foolish check --target uefi-x64 examples/os_hello/boot.fooli
foolish check --target elf-x64 examples/os_hello/kernel.fooli
foolish build --target uefi-x64 --cc clang examples/os_hello/boot.fooli -o BOOTX64.EFI
foolish build --target elf-x64 --cc clang --linker-script examples/os_hello/kernel.ld examples/os_hello/kernel.fooli -o kernel.elf
```
