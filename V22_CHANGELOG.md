# Foolish v2.2.0 / v2.3.0 / v2.4.0 — Changelog & Release Status

Полный список изменений и исправлений в Stage 0 (`foolish.h`, `lexer.c`, `parser.c`, `codegen.c`, `main.c`) и self-hosted/native `x86_64` компиляторе (`selfhost/`).

---

## 00. Новое в v2.4.0 — полный паритет всех stage (Stage 0 / Stage 1 / Stage 2 / Native x86_64)

- **Единая версия `Foolish 2.4.0`** во всех компиляторах, баннерах, `logo.fooli`, `elf64.fooli` (`.comment`), `pe64.fooli` (DOS Stub), `ir.fooli` (`--emit-ir`) и `Makefile`.
- **Stage 0 (`foolish.exe`)**:
  - `codegen.c`: автоинициализация глобальных `list`/`map` и выполнение `init_stmts` в `test_mode`; запрет `init` в `--freestanding`; добавлены `STMT_STOP`/`STMT_GOTO` в `stmt_is_terminator`.
  - `lexer.c`: пропуск ведущего UTF-8 BOM (`0xEF 0xBB 0xBF` на строке 1, колонке 1).
  - `main.c`: `fl_system_cmd()` для корректного экранирования кавычек в Windows `cmd.exe /c`.
- **Stage 1/2 C99 (`selfhost/codegen.fooli`, `lexer.fooli`, `main.fooli`)**:
  - Полный порт всех возможностей v2.2/v2.3 (`interface`/`implements`, `extends`, `super`, `is`, OOP vtables & `_fl_vcall_*` interface thunks, `try/catch/finally`, `init`, `synchronized`, циклические импорты, `type_name`/`type_id`, UTF-16/байтовые строки, расширенные math/time/float-mem/rotate builtins).
  - Исправлено: `cg_printf_spec(TyFloat)` переведён с `"%g"` на `"%.15g"` (паритет со Stage 0 и точность `tests/v22_full.fooli:210`), `peek_f32`/`poke_f32`/`peek_f64`/`poke_f64`/`rotl64`/`rotr64` подняты выше `cg_fs_disallow(...)` для работы в `--freestanding`, глобальные `TyIface` инициализируются `{ NULL, NULL }`, пропуск UTF-8 BOM и убран дубликат `0x` в `lexer.fooli`, исправлено `exec_cmd` под Windows.
  - **3-ступенчатый бутстрап**: `stage1.c == stage2.c` (`12,720,006` байт, `SHA256 = FEADE5CAB972A28A7423BF903BA96712874BA802338011E7397DA634C7000D62`), **41/41 PASS** в полном наборе паритета C99 (вкл. `v22_full`, `v22_oop_finally`, `v23_features`, `v08_project`, `v10_test`, круговой импорт, UTF-8 BOM, 8 freestanding 0-libc модулей и 10 негативных проверок с `^`).
- **Native `x86_64` (`selfhost/ir.fooli`, `native_rt.fooli`, `x86_64.fooli`, `pe64.fooli`, `main.fooli`)**:
  - **Hosted Windows `win-x64` PE32+ рантайм** в `native_rt.fooli` (0% C, 0% libc, только 7 импортов `KERNEL32.dll`, `iat_sz = 64`), включая `VirtualAlloc`/`VirtualFree`, файлы/ФС/`args`/`env`/`exec`, `time_us`/`time_ns`, `mem_write_file`/`mem_read_file`, UTF-16/байтовые строки, single-threaded `Mutex`, и 24 pure IEEE-754 math builtins.
  - Полное понижение в `ir.fooli`: OOP vtable и `is`, интерфейсы fat-pointer с динамическим выбором `itbl` по runtime `tid`, 3-уровневый `super.` (через `method_owners`), `try/catch/finally` с раскруткой при `break`/`continue`/`return`/`throw`, `init`, `synchronized`, `Mutex`, `zone`/`keep` в hosted-режиме, `[T; N]`-литералы в конструкторах и аргументах, автоинициализация неинициализированных managed-структур, `type_name`/`type_id` для примитивов, `enum`-имена в `show`, null-проверки в `peek8..64`/`poke8..64`, `IrF32ToF64`/`IrF64ToF32`, `range step cannot be zero`, беззнаковая маска в `to_hex`/`to_bin`, бросаемый `assert` в hosted-режиме.
  - `x86_64.fooli` и `pe64.fooli`: исправлен `ir_has_rt` и ABI для `AbiMs`, сохранение `RSI`/`RDI` в `setjmp`/`longjmp`, `x64_emit_call_panic_raw` → `_fl_rt_throw` в hosted `win-x64`, `X64_DFIX_STR`/`X64_DFIX_FUNC` для таблиц указателей, Windows/UEFI 4 KiB stack guard-page probe для фреймов `>= 4096` байт, `SizeOfStackReserve` увеличен до `16 MiB` (`0x1000000`), `main.fooli` больше не включает `freestanding` для `elf-x64` без флага `--freestanding`, включён прямой запуск `run --native` на Windows.
  - **Верификация Native `x86_64` (45/47 прямых сравнений)**:
    - Windows `win-x64` (прямое исполнение): `15/15` `tests/native/*`, `hello`, `fib`, `v05_demo`, `v06_demo`, `v22_oop_finally`, `v22_full`, `v23_features`, `bug1..4`, `v24_extras` (круговой импорт + `f32`/`f64` + `rot` + `time_us`/`ns` + `mem_write_file`/`mem_read_file`), `run --native`, `--emit-ir`, PE32+ заголовки и детерминизм — **PASS**.
    - `uefi-x64` (`v09_uefi_stub`, `os_hello/boot`): `Subsystem=10`, `.reloc`, `v2.4.0` stub, детерминизм — **PASS**.
    - `elf-x64` (структурная проверка и детерминизм; WSL/QEMU в среде не установлены): `9/9` (`hello`, `fib`, `15_catch_null_oob`, `v22_oop_finally`, `v22_full`, `v23_features`, `kernel_stub`, `os_hello/kernel`, `fs_v24`) + `foolish_n1.elf` (`4,473,120` байт) — **PASS**.
    - **Нативный самохостинг на Windows (`win-x64`, 0% C, 0% libc, `KERNEL32.dll` only)**: `foolish_n1.exe` запускается (`--version`, `info --ascii`), компилирует и запускает `examples/hello.fooli` (`run --native`), собирает `foolish_n2.exe` (`n1` vs `n2`: 22 байта разницы — порядок `0`/`0x8000` в `_fl_os_page_free` и 1 ULP в `π`/`2π`/`1.908e-10` между `ucrt strtod` и `_fl_rt_to_float`), а **`foolish_n2.exe == foolish_n3.exe` побайтово (`4,895,232` байт, `SHA256 = D66886D402D3891371A605C1B427C669E2C4612F119B0C6880AED26D04383B73`)**.
  - **Честно отмеченные расхождения / ограничения**:
    - В `examples/v03_demo.fooli:40` в одной интерполяции `show` смешаны `del(scores, "Grace")`, `del(scores, "Grace")`, `len(scores)`. Native `x86_64` вычисляет строго слева направо (`del_grace=true del_again=false len_after=1`), а Stage 0/2 C99 — `false`/`true`/`2` из-за неспецифицированного порядка аргументов `printf` в MinGW GCC.
    - В native `win-x64` hosted не поддерживаются произвольные внешние C/DLL `extern`-вызовы (например, `puts` в `examples/v04_demo.fooli`).
    - Бинарники `elf-x64` и `uefi-x64` проверены структурно и на побайтовый детерминизм, без запуска под Linux/QEMU.

---

## 0. Новое в v2.3.0 (Stage 0)

- **Циклические импорты (`main.c`)**: взаимные `import "a.fooli"` ↔ `import "b.fooli"` больше не падают — каждый модуль загружается один раз и разрешается многопроходным `fl_codegen_ex`.
- **`init ... end` (аналог Java `<clinit>`)**: блоки статической инициализации собираются со всех импортированных модулей в порядке зависимостей и выполняются в начале `main()` (сразу после инициализации глобальных списков/карт).
- **`synchronized(mtx) ... end`**: потокобезопасная критическая секция поверх `Mutex`, автоматически освобождающая мьютекс при нормальном выходе, `throw`, `return`, `break` и `continue`.
- **Runtime Reflection Lite**: `type_name(expr) -> str` и `type_id(expr) -> int` (динамический тип для OOP heap-структур и интерфейсов, статический тип для примитивов и контейнеров).
- **Java UTF-16 & byte-buffer строки**: `utf16_len(s: str) -> int`, `utf16_at(s: str, idx: int) -> u16` (с корректными суррогатными парами для `> 0xFFFF` и проверкой границ) и `from_utf8_bytes(p: ptr, len: int) -> str`.
- **Исправленные реальные баги**:
  - При `break`/`continue` внутри `try/finally` в цикле (включая `synchronized`) `finally` теперь выполняется **до** `emit_cleanup_down_to(loop_scope)`, поэтому локальные переменные (например, `Mutex`) не обнуляются раньше `finally`.
  - В интерфейсных санках `_fl_ith_<Struct>_<Iface>_<method>` для OOP-структур вызов переведён на виртуальный `_fl_vcall_<Root>_<method>`, чтобы приведение базовой ссылки (`e: Entity` → `IDrawable`/`ITickable`) динамически вызывало переопределённые методы потомков (`EntityPig`, `EntityCow`, `EntitySheep`, `EntityZombie`).
  - В `emit_thread_runtime` автоматически регистрируется `Fl_FN_v_R_void` (`need_chk = true`), чтобы программы с `Mutex`/`synchronized` без `thread_spawn` компилировались с 0 ошибок и 0 предупреждений.
- **Тесты v2.3.0 (`gcc -std=c99 -O2 -Wall -Wextra -Wpedantic`)**:
  - [tests/v23_features.fooli](tests/v23_features.fooli) (`init` `<clinit>`, `synchronized` с `throw`/`continue`/`break`, `type_name`/`type_id`, base→interface vtable dispatch, `utf16_len`/`utf16_at`/`from_utf8_bytes`): **PASS** (`V23_FEATURES_PASS`, 0 предупреждений).
  - Циклический импорт `a.fooli ↔ b.fooli` с порядком `init`: **PASS** (`CIRCULAR_IMPORT_PASS`, 0 предупреждений).
  - Повторные прогоны `v22_full`, `v22_oop_finally`, `v03_demo`, `check selfhost/main.fooli`: **PASS** (0 предупреждений).
  - Реальный проект `minecraft_foolish.exe` (15 `.fooli` модулей, **4 913 строк** Foolish v2.3.0, **515 488 байт**) собран и визуально проверен скриншотом.

---

## 1. Что добавлено

### ООП и интерфейсы
- **Одиночное наследование `extends`** (`struct Child extends Parent` и `raw struct Child extends Parent`): общий префикс полей в ISO C99, проверка циклов наследования, запрет смешивания `raw struct`/`struct` и наследования от `raw union`.
- **Виртуальная диспетчеризация (vtable)** для heap-структур:
  - Автоматические `FlV_<Root>`, `_fl_vptr`, `_fl_tid`, санки `_fl_vth_<Struct>_<method>` и однократно вычисляемые `_fl_vcall_<Root>_<method>` с проверкой `null`.
  - Сохранение динамического типа (`_fl_vptr`/`_fl_tid`) при продвижении между уровнями памяти FTM (`zone`).
  - Проверка совпадения сигнатуры переопределённого метода.
- **`super.method(args)`** — прямой невиртуальный вызов метода родительского класса.
- **`expr is TypeName`** — проверка динамического типа по таблице `_fl_parent_tid[]` (`null` → `false`).
- **Интерфейсы `interface` и `implements`** (Hosted, fat-pointer `{ FlObj *obj; const FlI_<Name> *vtbl; }`):
  - Поддержка одного и нескольких интерфейсов (`struct S implements A, B`), наследования интерфейсов потомками (`Child extends Parent`).
  - Статическая проверка полноты и точного совпадения сигнатур всех методов контракта.
  - Работает в переменных, параметрах функций, списках `Iface[]`, словарях `map[K, Iface]`, глобальных переменных, `== null` / `!= null`, при `zone`-продвижении и выбрасывает перехватываемую ошибку при вызове метода на `null`.
  - Запрещены в `--freestanding` и на `raw struct` (с диагностикой и указателем `^`).

### Глобальные переменные (Hosted)
- Поддержка **`global`** для heap-`struct`, **`interface`**, **`T[]` (list)** и **`map[K, V]`** с автоматическим ARC retain/release.
- Неинициализированные глобальные списки и словари автоматически создаются пустыми при старте `main()` (через `fl_lnew_*()` / `fl_mnew_*()` и `fl_assign_obj_val`), что исключает `null map write` / `null list` при первом обращении.

### Обработка ошибок и управление потоком
- **`try ... catch err ... finally ... end`**: `finally` выполняется при нормальном выходе, после `catch`, при повторном `throw` из `catch` и при `return` из `try`/`catch`.
- **`try ... finally ... end` (без `catch`)**: поддерживается нормальный выход, `return` из `try` и проброс исключения наружу после выполнения `finally`.
- **`finally` при `break` и `continue`**: отслеживается глубина через `loop_finally_stack[64]`, поэтому все вложенные `finally` внутри цикла выполняются в обратном порядке перед выходом/переходом итерации.
- Пустой `try ... end` без `catch` и `finally` отклоняется парсером.

### Новые встроенные функции (Builtins)
- **Математика** (автоматический `<math.h>`): `sin`, `cos`, `tan`, `atan2`, `asin`, `acos`, `sinh`, `cosh`, `tanh`, `floor`, `ceil`, `round`, `fabs`, `fmod`, `exp`, `log`, `log2`, `log10`, `cbrt`, `hypot`, `is_nan`, `is_inf`.
- **Время** (Hosted): `time_us() -> int`, `time_ns() -> int`.
- **Строки** (Hosted): `char_at(s: str, i: int) -> u8` (O(1) без аллокации подстроки, проверка границ с `throw`), `str_hash(s: str) -> u64`.
- **Низкоуровневая память и битовые операции** (Hosted и `--freestanding`, **0 libc**):
  - `peek_f32(p: ptr) -> float`, `poke_f32(p: ptr, v: float)`, `peek_f64(p: ptr) -> float`, `poke_f64(p: ptr, v: float)` (в `--freestanding` используют побайтовое копирование без `memcpy`).
  - `rotl64(x: u64, n: u32) -> u64`, `rotr64(x: u64, n: u32) -> u64`.
- **Бинарный ввод-вывод** (Hosted): `mem_write_file(path, ptr, size) -> bool`, `mem_read_file(path, ptr, size) -> bool`.

### Версионирование и Windows PE32+
- `FOOLISH_VERSION` в `foolish.h` и `SELFHOST_VERSION` в `selfhost/main.fooli` обновлены до **`2.2.0`**.
- В `selfhost/pe64.fooli` таблица импортов `KERNEL32.dll` расширена с 3 до 7 функций: `GetStdHandle`, `WriteFile`, `ExitProcess`, `LoadLibraryA`, `GetProcAddress`, `VirtualAlloc`, `VirtualFree` (`X64_PE_IAT_REL_OFF = 0x68` синхронизирован в `selfhost/x86_64.fooli`).

---

## 2. Что исправлено

1. **Критический краш `setjmp`/`longjmp` на Windows MinGW-W64 GCC 16.2.0 под `-O2`/`-O3`**:
   - Симптом: `v22_oop_finally`, `v03_demo`, `v06_demo`, `v07_demo` падали с `0xC0000005` внутри `ntdll!RtlVirtualUnwind` → `RtlUnwindEx` → `ucrtbase!.intrinsic_setjmpex`.
   - Исправление: в генерируемом hosted C99 коде перед `#include <setjmp.h>` добавлен `#define __USE_MINGW_SETJMP_NON_SEH` (под `#if defined(_WIN32) && defined(__MINGW32__)`), что переводит `setjmp` на `_setjmp(buf, NULL)` без сломанного SEH-раскручивания стека под `-O2`/`-O3`.
2. **Дублировавшиеся блоки `TY_IFACE` и повторное объявление `has_fin` в `codegen.c`**:
   - Удалены случайно попавшие ветки `TY_IFACE` внутри `gen_lvalue_ptr()` и `EXPR_FIELD` (оставлена только ветка в `EXPR_METHOD_CALL`).
   - Удалено дублирующее объявление `bool has_fin` в `STMT_TRY`.
   - Генерация `FlI_*`, `fl_assign_IF_*`, `_fl_icall_*`, `_fl_ith_*`, `_fl_itbl_*` перенесена перед `emit_value_arc_*`, `emit_list_impl` и `emit_map_impl`, чтобы контейнеры (`Iface[]`, `map[K, Iface]`, кортежи, `[Iface; N]`) компилировались без ошибок порядка объявлений.
3. **Недостающий `#include <time.h>` на `_WIN32` при использовании `rand`**: `<time.h>` теперь подключается безусловно при `cg->need_rand` вне ветки `#else`.
4. **`volatile` в `try/finally`**: флаги `_fl_fth_` и указатели сообщения `_fl_ferd_` / `_fl_fero_` помечены `volatile` для корректной работы под `-O2`.
5. **0-libc совместимость `peek_f32`/`poke_f32`/`peek_f64`/`poke_f64` в `--freestanding`**: `memcpy` заменён на побайтовый цикл без `<string.h>`.
6. **Предупреждения GCC `-Wall -Wextra -Wpedantic`**:
   - В `main.c` устранены предупреждения неиспользуемых переменных `has_lm`/`has_pthread` на `_WIN32` (`foolish.exe` собирается с **0 предупреждений**).
   - В генерируемых `fl_sleep`, `fl_lslice_*`, `fl_jb_push_n` добавлены фигурные скобки/переносы строк (устранены `-Wmisleading-indentation`).
7. **Автоинициализация глобальных `TY_LIST`/`TY_MAP`** в начале `main()`.

---

## 3. Проверенные тесты (`gcc -std=c99 -O2 -Wall -Wextra -Wpedantic`)

- Компилятор `foolish/foolish.exe` (`Foolish 2.2.0`): **0 ошибок, 0 предупреждений**.
- [tests/v22_full.fooli](tests/v22_full.fooli) (`interface`, множественный/унаследованный `implements`, `Iface[]`, `map[str, Measurable]`, `null` call throw, `zone`-продвижение, глобальные `Iface`/`int[]`/`map[str, int]`/`CounterBox`, `try/finally` без `catch`, `break`/`continue` с `finally`, вложенные `finally`, все 21 новых builtin): **PASS** (`V22_FULL_PASS`, 0 предупреждений).
- [tests/v22_oop_finally.fooli](tests/v22_oop_finally.fooli) (vtable `Animal -> Dog -> Puppy`, `super`, `is`, `raw struct extends`, `global` heap struct, `try/catch/finally`, математика, `mem_write_file`/`mem_read_file`): **PASS** (0 предупреждений).
- Примеры `hello`, `fib`, `v02_demo`, `v03_demo`, `v04_demo`, `v05_demo`, `v06_demo`, `v07_demo`, `v08_demo`, `v09_demo`: **10/10 PASS** (0 предупреждений).
- `examples/v10_test.fooli`: `foolish.exe check` **PASS** (`rc=0`).
- Регрессии `tests/selfhost_regressions/bug1..4`: **4/4 PASS** (у `bug1_break_continue_try` остаются 2 старых предупреждения GCC `-O2`: неиспользуемый `_fl_hv_1_i` и `-Wclobbered` на `_fl_fi_15`).
- Freestanding (0 libc, `-ffreestanding -c`): `kernel_stub`, `v05_kernel`, `v06_kernel`, `v08_kernel` + тест новых `peek_f32`/`poke_f32`/`peek_f64`/`poke_f64`/`rotl64`/`rotr64`: **5/5 PASS** (0 предупреждений).
- Негативные тесты (`missing_method`, `wrong_sig`, `raw_iface`, `fs_iface`, `try_empty`, `bug5_dup_func_neg`, а также ранее проверенные `neg_override`, `neg_cycle`, `neg_mix`): **все отклонены с `rc=1` и диагностикой `^`**.
- `foolish.exe check selfhost/main.fooli`: **PASS** (`rc=0`).
- Реальный проект: `minecraft_foolish/minecraft_foolish.exe` (3 960+ строк `.fooli`, `char_at`, `extends`, математика, бинарный I/O) пересобран с Foolish 2.2.0 и визуально проверен скриншотом.

---

## 4. Что ещё остаётся (честный статус / Roadmap)

- **Синхронизация `selfhost/`**: новые возможности Stage 0 v2.2.0 (`extends`/vtable/`super`/`is`, `interface`/`implements`, `try/finally` без `catch`, `finally` на `break`/`continue`, `global` `struct`/`interface`/`list`/`map`, новые builtins) пока **не перенесены** в `selfhost/ast.fooli`, `selfhost/parser.fooli`, `selfhost/codegen.fooli` и `selfhost/ir.fooli`.
- **Linux/WSL бутстрап**: на этой Windows-машине нет WSL/Linux, поэтому `make selfhost` (`stage1.c == stage2.c`) и `make test-native` (включая проверку нового `X64_PE_IAT_REL_OFF = 0x68` в `pe64.fooli`/`x86_64.fooli`) нужно прогнать на Linux/WSL перед публикацией релиза.
- **Функции для полного порта больших кодовых баз уровня Java/C#/Rust** (ещё не реализованы): пакеты/пространства имён, перегрузка методов/конструкторов, вложенные/анонимные классы, замыкания с захватом переменных, типизированная иерархия исключений, wildcard-дженерики, полная рефлексия (поля/методы/вызовы по имени), и полноценный `native_rt.fooli` на `win-x64`.
- Косметическая мелочь: убрать 2 оставшихся предупреждения GCC `-O2` в генерируемом `bug1_break_continue_try.c` (`_fl_hv_1_i` и `volatile` для счётчика цикла `for` внутри `try`).
