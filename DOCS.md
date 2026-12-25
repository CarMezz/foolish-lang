# Foolish Language Specification (v2.4.0 — Full Stage 0 / Stage 1 / Stage 2 / Native x86_64 Parity)

> Изменения релизов **v2.2.0 / v2.3.0** (Stage 0: `extends` + vtable + `super` + `is`, `interface`/`implements` с виртуальным dispatch через `_fl_vcall_*`, циклические импорты, `init ... end` (`<clinit>`), `synchronized(mtx) ... end`, `try/finally` без `catch` и при `break`/`continue`, `global` `struct`/`interface`/`list`/`map`, `type_name`/`type_id`, `utf16_len`/`utf16_at`/`from_utf8_bytes`, расширенные math/time/string/float-mem/rotate builtins, фикс MinGW GCC 16 `-O2` `setjmp`, 7 импортов `KERNEL32.dll` в `pe64.fooli`, а также статус синхронизации `selfhost/`) полностью задокументированы в [V22_CHANGELOG.md](V22_CHANGELOG.md).

**Foolish** (`.fooli`) — компилируемый системный язык без виртуальной машины и без stop-the-world сборщика мусора. Эталонный компилятор **Stage 0 (v1.1.0)** написан на чистом C99 без сторонних библиотек, транслирует код в C99 и автоматически вызывает `gcc -std=c99 -O2` или `clang -std=c99 -O2` (с `-lm` / `-pthread` на POSIX при необходимости). **Self-hosted компилятор (v1.2.0)** в `selfhost/` обеспечивает 100% паритет со Stage 0 (`stage1.c == stage2.c`), а этапы **v2.0a–v2.1** добавляют собственный оптимизирующий нативный бэкенд **`x86_64` + генераторы статических `ELF64` и `PE32+` + встроенный hosted Linux рантайм `selfhost/native_rt.fooli`** (`--native` / `--backend native` / `--no-opt` / `-O0` / `--emit-ir`, `--target elf-x64|win-x64|uefi-x64`, **0% C, 0% libc, без вызова `gcc`/`clang`/`lld`**; по умолчанию остаётся `--backend c`), доведённый до полной нативной самосборки `selfhost/main.fooli -> build/foolish_n1` (`make selfhost-native`, `n1 == n2` на `x86_64`).

Релиз **v1.1.0** сохраняет полную обратную совместимость с v0.1–v1.0 и включает исправления критических багов аудита (`defer` при множественных `return`, двухпроходная очистка `_fl_gc_garbage` в сборщике циклов Bacon-Rajan), доработанные флаги bare-metal линковки (`-fno-pie -no-pie -static -Wl,--build-id=none` для GCC `--target elf-x64` / `--linker-script` и диагностика не-MinGW GCC для `--target uefi-x64`) и тестовый контур `Makefile` (`make test`, `make test-asan`). Этап **v2.1** описан в [разделе 12](#12-нативный-бэкенд-x86_64-native_rtfooli-и-нативная-самосборка-v21).

## 1. Сборка компилятора, CLI и `foolish.toml`

```sh
make                 # собирает ./foolish (-std=c99 -O2 -Wall -Wextra -Wpedantic)
make test            # запускает все hosted-примеры, @test, проверки freestanding (0 libc) и os_hello
make selfhost        # 3-ступенчатый бутстрап selfhost/ (stage1.c == stage2.c)
make test-selfhost   # дифф Stage 0 vs Stage 2, v10_test, info, регрессии, freestanding 0 libc, ASan
make selfhost-native # полная нативная самосборка build/foolish_n1 (0% C, 0% libc, n1 == n2 на x86_64)
make test-native     # selfhost-native + ELF64 (01..14, --no-opt, asm, freestanding), PE32+, safety, детерминизм, diff
make test-asan       # прогоняет FTM-примеры под -fsanitize=address,undefined (если доступно)
make clean           # удаляет объектные файлы, временные тестовые артефакты и бинарник
```

```sh
foolish --version | -V                               # Stage 0 / Stage 2 / Native: Foolish 2.4.0
foolish info [--ascii | --no-color]                  # selfhost: логотип + сводка
foolish build [file.fooli] [-o out] [--emit-c | --emit-ir] [--native | --backend <c|native>] [--no-opt | -O0]
              [--freestanding] [-c] [--cc <compiler>] [--target <uefi-x64|elf-x64|triple>]
              [--linker-script <file.ld>] [--cflag <f>...] [--ldflag <f>...] [-l<lib>...]
              [--deny-warnings] [--no-warnings]
foolish check [file.fooli] [--native | --backend <c|native>] [--no-opt | -O0] [--freestanding]
              [--target <uefi-x64|elf-x64|triple>] [--deny-warnings] [--no-warnings]
foolish run [--native | --backend <c|native>] [--no-opt | -O0] [--deny-warnings] [--no-warnings] [file.fooli | --] [args...]
foolish test [file.fooli | dir] [--deny-warnings] [--no-warnings]
```

- `--native` / `--backend native` (только `selfhost/`) — компилирует напрямую через нативный конвейер `x86_64` + `ELF64` без вызова `gcc`/`clang`/`ld` (см. раздел 12).
- `--backend c` — C99-бэкенд (используется по умолчанию).
- `--emit-ir` (только `selfhost/`) — выводит текстовый дамп линейного 3-адресного IR в `stdout` или в файл `-o <path>` без генерации бинарника.
- `foolish check` — выполняет полный фронтенд- и семантический цикл (лексер, парсер, импорт модулей, проверку типов, мономорфизацию, проверки `--freestanding`, `static_assert` и предупреждения) **без** вызова C-компилятора и **без** создания выходных файлов. Работает и с `foolish.toml`.
- `foolish test` — встроенный раннер юнит-тестов (только hosted-режим):
  - Запускает каждую функцию с атрибутом `@test` внутри `try/catch`, печатает `PASS <name>` / `FAIL <name>: <ошибка>` и итог `N passed, M failed`, возвращая ненулевой код выхода при любом провале.
  - Если передан файл — запускает `@test`-функции из него (инструкции верхнего уровня вне функций при этом не исполняются, поэтому `@test` можно размещать прямо в модулях).
  - Если передана директория — рекурсивно ищет и запускает все `*_test.fooli` (в отсортированном порядке).
  - Если путь не указан — использует `entry` из `foolish.toml` либо ищет `*_test.fooli` в `.` и `tests/`.
- `--deny-warnings` — превращает статические предупреждения в ошибки компиляции (доступен в `build`, `check`, `run`, `test`).
- `--no-warnings` — подавляет вывод статических предупреждений.
- `--emit-c` — сохраняет сгенерированный C99 (по умолчанию `<stem>.c`) без вызова C-компилятора.
- `--freestanding` — генерирует автономный C99 без `<stdio.h>`, `<stdlib.h>`, `<string.h>` и рантайма (только `<stdint.h>`, `<stdbool.h>`, `<stddef.h>` и явно указанные `extern`-заголовки). Без `--linker-script` и `--target uefi-x64` компилирует объектный файл (`-c`, по умолчанию `<stem>.o`). Можно сочетать с `--emit-c`.
- `--cc <compiler>` — переопределение C-компилятора (например, `clang`, `x86_64-elf-gcc`). Clang автоматически распознаётся как по имени, так и через `--version` (работает даже если `gcc` является алиасом на `clang`).
- `--target <name>` — пресеты и произвольные target-триплы:
  - `uefi-x64` — автоматически включает `--freestanding`; для Clang добавляет `--target=x86_64-unknown-windows -mno-red-zone -fno-stack-protector -fshort-wchar` (для GCC — `-mno-red-zone -fno-stack-protector -fshort-wchar`); при линковке без `-c` передаёт `-nostdlib -fuse-ld=lld -Wl,-subsystem:efi_application -Wl,-entry:efi_main` (для Clang) или `-nostdlib -Wl,-subsystem,efi_application -Wl,-e,efi_main` (для MinGW GCC; для Linux/non-MinGW GCC без `-c` и `--emit-c` выводится понятная ошибка с подсказкой использовать `--cc clang` или MinGW-тулчейн). Выход по умолчанию: `<stem>.efi` или `<stem>.o` при `-c`.
  - `elf-x64` — автоматически включает `--freestanding`; добавляет `-mno-red-zone -fno-stack-protector` и для Clang `--target=x86_64-unknown-none-elf` (для GCC — `-fno-pie`, а при линковке без `-c` также `-no-pie -static -Wl,--build-id=none`, чтобы исключить `.interp` и PIE-таблицы). При наличии `--linker-script` без `-c` и Clang+`ld.lld` компилирует объектный файл через `-c` и линкует напрямую через `ld.lld -T <file.ld>` (иначе через `cc -T <file.ld> -nostdlib`). Выход по умолчанию: `<stem>.elf` при указании `--linker-script` или `<stem>.o` при `-c`.
  - Произвольный трипл (например, `aarch64-unknown-none-elf`) — передаётся компилятору как `--target=<triple>`.
- `-c` — компиляция только в объектный файл `.o` без линковки (работает в hosted и `--freestanding`).
- `--linker-script <file.ld>` — пробрасывает `-T <file.ld> -nostdlib` при линковке freestanding-ядра.
- `--cflag <flag>` и `--ldflag <flag>` (можно указывать многократно) — дополнительные флаги компилятору и линкеру.
- `-l<lib>` — пробрасывается компилятору C при hosted-сборке (например, `-lm`, `-lz`).
- При использовании `Thread`/`Mutex` в hosted-режиме компилятор автоматически подключает `<pthread.h>` и добавляет флаг `-pthread` на POSIX (на Windows — `<windows.h>` / `<process.h>` / `_beginthreadex` и `CRITICAL_SECTION`).
- `foolish run` использует `TMPDIR` (Windows: `TEMP`/`TMP`), затем `/tmp`, затем `.`.

### Диагностика ошибок и предупреждения (v1.0.0)

При любой ошибке лексера, парсера, семантики или `foolish.toml` компилятор выводит исходную строку и указатель `^` (или `^~~~`) точно под проблемной колонкой:

```text
Error [app.fooli:12:9]: Assignment type mismatch: expected int, got str
  12 |     x = "hello"
     |         ^
```

Статические предупреждения выводятся в том же формате `Warning [file:line:col]: ...` (с дедупликацией для мономорфизированных дженериков):

- **Неиспользуемая локальная переменная** — предупреждение на локальной переменной, которая ни разу не читается и не берётся по адресу (переменные с префиксом `_`, например `_tmp` или `_`, и параметры функций не предупреждаются).
- **Недостижимый код** — предупреждение на первом исполняемом операторе в том же блоке сразу после `return`, `break`, `continue`, `throw` или прямого вызова `@noreturn`-функции (`label` сбрасывает недостижимость).

Флаги `--deny-warnings` и `--no-warnings` управляют предупреждениями во всех командах CLI.

### Конфиг проекта `foolish.toml`

Если вызвать `foolish build`, `foolish check`, `foolish run` или `foolish test` без указания `.fooli`-файла, компилятор ищет `foolish.toml` в текущей директории. Встроенный парсер INI/TOML-формата (без внешних библиотек) поддерживает комментарии `# ...`, заголовки секций `[...]` и поля:

```toml
name = "myapp"
entry = "src/main.fooli"
output = "build/myapp"         # опционально
target = "uefi-x64"            # опционально (v0.9)
cc = "clang"                   # опционально (v0.9)
linker_script = "kernel.ld"    # опционально (v0.9)
freestanding = false           # опционально (true | false)
libs = ["m"]                   # опционально (hosted)
cflags = ["-fno-pic"]          # опционально (v0.9)
ldflags = ["-Map=kernel.map"]  # опционально (v0.9)
```

- `entry` — обязательный путь к точке входа.
- `output`, `target`, `cc`, `linker_script`, `freestanding`, `libs`, `cflags`, `ldflags` — опциональны; поддерживаются многострочные массивы и висячая запятая.
- Флаги CLI дополняют (`-l`, `--cflag`, `--ldflag`) или переопределяют (`-o`, `--target`, `--cc`, `--linker-script`, `--freestanding`) настройки из `foolish.toml`.
- Для передачи аргументов программе при запуске через `foolish.toml` используйте `foolish run -- arg1 arg2`.

## 2. Лексика и литералы

- Идентификаторы: `[A-Za-z_][A-Za-z0-9_]*`. Комментарии: `# ...`. Блоки закрываются словом `end`.
- Точка с запятой `;` запрещена как разделитель инструкций (`Unexpected ';' (Foolish does not use semicolons)`) и допускается **только** внутри типа фиксированного массива `[T; N]`.
- Ключевые слова памяти v0.7: `zone`, `keep`.
- Контекстные слова `raw`, `packed`, `union`, `step`, `sizeof`, `type`, `weak` (в полях `struct`) не зарезервированы глобально: они сохраняют совместимость с существующими переменными (например, `raw = "..."`, `union = 1`, `type = "..."`). Типы `MemStats`, `Json`, `Thread`, `Mutex` также не являются ключевыми словами лексера.
- Целочисленные литералы:
  - Десятичные: `0`, `42`, до `9223372036854775807` (тип `int`).
  - Шестнадцатеричные: `0xFF`, `0x1A2B`, `0xFFFF_FFFF_FFFF_FFFF` (поддерживается `_`).
  - Двоичные: `0b1010_0101`, `0b10100101` (поддерживается `_`).
  - Значения `0x`/`0b` больше `INT64_MAX` автоматически имеют тип `u64`.
- Символьные литералы: `'A'`, `'\n'`, `'\t'`, `'\r'`, `'\0'`, `'\\'`, `'\''`, `'\"'` — имеют тип `u8` (значение `0..255`). Пустой `''` или многосимвольный литерал — ошибка компиляции.
- Вещественные литералы: `3.14`, `0.5`, `1e10`, `2.5e-3`. После `.` цифры трактуются как индексы кортежа (поэтому `t.0.1` разбирается как вложенный доступ).
- Однострочные строки: `"..."`, escape `\n`, `\t`, `\r`, `\\`, `\"`, интерполяция `{expr}`, литеральные скобки `{{`/`}}`.
- **Многострочные строки (v0.8)**: `"""..."""` — сохраняют переносы строк (`\r\n` и `\n`), поддерживают экранирование (`\n`, `\t`, `\r`, `\\`, `\"`), интерполяцию `{expr}` (в т.ч. с вложенными `"..."` и `"""..."""`) и литеральные скобки `{{`/`}}`. В `--freestanding` допускаются многострочные строки без интерполяции (как `const char *`).
- **UTF-16 строковые литералы (v0.9)**: `u"..."` — имеют тип `*u16` (указатель на статический нуль-терминированный массив `static const uint16_t _fl_u16_N[] = { ..., 0u };` без `<uchar.h>`). Поддерживают ASCII, UTF-8 символы из исходника (кодирование в UTF-16LE с суррогатными парами для кодовых точек `> U+FFFF`) и escape-последовательности `\n`, `\r`, `\t`, `\0`, `\\`, `\"`, `\uXXXX` (некорректные `\u` и одиночные суррогаты отклоняются). Интерполяция `{expr}` не выполняется. **Полностью работают в `--freestanding` и hosted.**
- Булевы и нулевой указатель: `true`, `false`, `null`.

## 3. Типы данных, алиасы (`type`) и объединения (`raw union`)

### Алиасы типов (`type`)

```foolish
type Byte = u8
type BytePtr = *Byte
type Handler = fn(u32) -> i32
type IntPair = (int, int)
type IntBox = Box[int]
```

- Объявляются только на верхнем уровне, могут ссылаться друг на друга и на специализации дженериков в любом порядке (циклы отклоняются ошибкой компиляции), импортируются через `import`, работают в hosted и `--freestanding`.

### Примитивные и встроенные объектные типы

| Тип | C99 | По умолчанию | Описание |
| --- | --- | --- | --- |
| `int` | `int64_t` | `0` | Знаковое 64-битное целое |
| `i8` | `int8_t` | `0` | Знаковое 8-битное целое (`-128..127`) |
| `i16` | `int16_t` | `0` | Знаковое 16-битное целое (`-32768..32767`) |
| `i32` | `int32_t` | `0` | Знаковое 32-битное целое |
| `u8` | `uint8_t` | `0` | Беззнаковый байт (`0..255`) |
| `u16` | `uint16_t` | `0` | Беззнаковое 16-битное целое |
| `u32` | `uint32_t` | `0` | Беззнаковое 32-битное целое |
| `u64` | `uint64_t` | `0` | Беззнаковое 64-битное целое |
| `float` | `double` | `0.0` | Вещественное 64-битное (IEEE 754) |
| `bool` | `bool` | `false` | Логический тип |
| `str` | `FlStr` (hosted) / `const char *` (`--freestanding`) | `""` | Неизменяемая строка (в hosted: `{ const char *data; FlStrBuf *owner; }`, литералы имеют `owner = NULL`) |
| `ptr` | `void *` | `null` | Нетипизированный сырой указатель |
| `Json` | `FlJson *` (hosted) | `null` | Управляемое FTM-значение JSON (v0.8, `can_cycle = true`, поддержка `zone`/`keep`) |
| `Thread` | `FlThread *` (hosted) | `null` | Дескриптор потока ОС (v0.8, всегда выделяется в ARC-куче) |
| `Mutex` | `FlMutex *` (hosted) | `null` | Мьютекс для синхронизации потоков (v0.8, всегда выделяется в ARC-куче) |

### Типизированные указатели (`*T`)

- `*T` (`*u8`, `*u16`, `*VgaCell`, `**u8`, `*fn(u8) -> i32`), где `T` — фиксированный или примитивный тип (включая `raw struct`, `raw union`, `[T; N]`, кортежи из фиксированных типов, `enum`, `ptr`, а в hosted также `str`). Суффикс `[]` связывается слабее `*`, поэтому `*u8[]` означает список указателей `(*u8)[]`. По умолчанию `null`.
- Разыменование `*p` (чтение и запись `*p = val`, составное присваивание `*p += 1`).
- Индексирование `p[i]` / `p[i] = val` (арифметика указателя с шагом `sizeof(T)`).
- Авто-разыменование для `*raw struct`, `*raw union` и `*tuple`: `p.field`, `p.field = val`, `p.method(...)`, `p.0`, `p[i].method(...)`.
- `addr_of(lvalue)` возвращает `*T` (для `[T; N]` — указатель `*T` на первый элемент).
- В hosted-режиме обращение через `null` (`*p`, `p[i]`, `p.field`, `p.method()`) проверяется и бросает ошибку через `try/catch`; в `--freestanding` — прямой доступ. **Полностью работает в `--freestanding`.**
- Поддерживаются самоссылочные `raw struct` через указатель (например, `next: *Node` или `next: *ListNode[T]`).

### Функциональные типы (`fn(T1, T2) -> R`) и анонимные функции (лямбды, v0.8)

- Синтаксис типа: `fn(int, int) -> int`, `fn(u32)` (для `void`), `fn() -> bool`. По умолчанию `null`.
- Имя обычной функции верхнего уровня можно использовать как значение: в локальных переменных, `global`, `const`, полях `struct`/`raw struct`, списках и `[fn(u8); 4]`, передавать в функции и возвращать из них.
- **Анонимные функции (лямбды, v0.8)**:
  - Однострочная форма: `sq = fn(x: int) -> int = x * x`
  - Блочная форма:
    ```foolish
    apply(nums, fn(x: int) -> int
        return x + 1
    end)
    ```
  - Форма без возвращаемого значения: `fn() ... end` / `fn(x: u8) ... end`.
  - Лямбды без захвата внешнего состояния компилируются в обычные `static`-функции C99 (`_fl_i_lam_N`) и полностью совместимы с функциональными типами `fn(...) -> ...` — поэтому работают как в hosted, так и в `--freestanding`.
  - Попытка захватить локальную переменную, параметр или `self` внешней функции отклоняется понятной ошибкой компиляции.
- Вызов: `cb(10, 20)`, `handlers[i](code)`, `dev.on_tick(5)`, `make_fn(true)(41)`.
- В C99 генерируются именованные `typedef` (`Fl_FN_*`). В hosted-режиме вызов `null`-функции проверяется типизированным хелпером `fl_chk_FN_*` и бросает ошибку через `try/catch`; в `--freestanding` — прямой вызов без libc. **Полностью работает в `--freestanding`.**

### Кортежи (`(T1, T2, ...)`)

- От 2 до 8 элементов. Литерал `(a, b)` (`(expr)` остаётся обычным выражением в скобках).
- Доступ по индексу: `t.0`, `t.1`, вложенный `t.1.0` (чтение, запись, составное присваивание, `addr_of`).
- Распаковка: `q, r = divmod(10, 3)` (`_` пропускает элемент). Правая часть вычисляется ровно один раз.
- В C99 генерируются как value-struct `Fl_Tup_*`. Кортежи из фиксированных типов **полностью работают в `--freestanding`**.

### Объединения (`raw union` и `packed raw union`, v0.8)

```foolish
raw union Bits
    as_u32: u32
    as_i32: i32
    bytes: [u8; 4]
end

packed raw union PackedReg
    head: PackedHead
    bytes: [u8; 5]
end
```

- Компилируются в C99 `union` (для `packed` — `__attribute__((packed))`).
- Поля допускают только типы фиксированного размера (числа, `bool`, `ptr`, `*T`, `fn(...)`, `enum`, `raw struct`, другие `raw union`, `[T; N]`). Строки `str`, списки `T[]`, словари `map`, `Json`, heap `struct` и `weak`-поля запрещены ошибкой компиляции.
- Циклические определения по значению отклоняются.
- Объявление `u: Bits` обнуляет объединение (`{0}`); позиционный конструктор `Bits(1, 2)` запрещён. Поддерживаются доступ к полям (`u.as_u32`, `u.bytes[0]`), методы `fn`, `sizeof(Bits)`, `addr_of(u)`. **Полностью работает в `--freestanding`.**

### Остальные составные типы

- **Фиксированные массивы `[T; N]`**: массивы фиксированной длины (`N` — положительная целочисленная константа `1..67108864`). Поддерживаются вложенные `[[T; M]; N]`, литералы по ожидаемому типу, `len(buf)`, `addr_of(buf)` (`*T`), `for x in buf` и `for i, x in buf`. **Работают в `--freestanding`.**
- **Списки `T[]` (произвольная вложенность)**: динамические массивы (только hosted), передаются по ссылке (`FlL_* *`), проверка границ через `try/catch`.
- **Словари `map[K, V]`**: ключи `str` или `int` (в т.ч. через `type`-алиасы), значения — любой поддерживаемый тип (только hosted). Отсутствующий ключ бросает исключение в `try/catch`.
- **`raw struct Name ... end` / `packed raw struct Name ... end`**: value-структуры без кучи (`__attribute__((packed))` для `packed`), только фиксированные поля. Методы `fn` получают указатель `self`. **Полностью работают в `--freestanding`.**
- **`struct Name ... end`**: heap-структуры (только hosted), передаются по ссылке (`FlS_<Name> *`), начинаются с заголовка `FlObj hdr`. Поддерживают контекстный модификатор поля **`weak`**, значение по умолчанию и сравнение с `null`.
- **`enum Name ... end`**: значения `Name.Variant`, сравнение `==`/`!=`, вывод по имени варианта в hosted. **Работают в `--freestanding`.**

### Правила присваивания и приведение `expr as Type`

- Целочисленные литералы (включая `'A'`) неявно подходят к любому целочисленному типу, если значение попадает в диапазон.
- Безопасное неявное расширение: `i8` → `i16` → `i32` → `int`; `u8` → `u16`/`u32`/`u64`/`i16`/`i32`/`int`; `u16` → `u32`/`u64`/`i32`/`int`; `u32` → `u64`/`int`; любой целый тип → `float`.
- Указатели, функции и управляемые ссылки:
  - Любой `*T` неявно приводится к `ptr`.
  - Литерал `null` неявно присваивается `ptr`, `*T`, `fn(...)` и (в hosted) heap `struct`, `Json`, `Thread`, `Mutex`, и сравнивается с ними через `==`/`!=`.
  - Переменная типа `ptr` и указатель другого типа `*A` требуют явного `as`.
- Явное приведение `expr as Type`: между всеми числовыми типами, `bool` → целый тип, `ptr` ↔ `*T` ↔ `*B` ↔ `u64` (через `uintptr_t`).

## 4. Дженерики (обобщённые функции и структуры, v0.8)

Дженерики реализуются через **мономорфизацию в C99**: для каждого уникального набора конкретных аргументов типа компилятор порождает отдельную специализацию с искажённым внутренним именем (`_fl_i_<fn>__G__<types>`, `FlR_<Struct>__G__<types>`, `FlS_<Struct>__G__<types>`). Неиспользуемые шаблоны не порождают кода и символов.

```foolish
fn clamp[T](val: T, lo: T, hi: T) -> T
    if val < lo -> return lo
    if val > hi -> return hi
    return val
end

raw struct Pair[A, B]
    first: A
    second: B
    fn get_first() -> A = self.first
end

struct Box[T]
    value: T
    fn get() -> T = self.value
end

type IntBox = Box[int]
```

- Вызов с явными аргументами типа: `clamp[int](15, 0, 10)`, `clamp[u32](x, 10, 500)`.
- Вызов с автоматическим выводом типов по аргументам: `clamp(15, 0, 10)`, `clamp(u, 0, 100)`, `clamp(0, u, 300)`, `first_or([], 99)`. Конфликтующие типы (например, `clamp(1, "hi", 3)`) отклоняются ошибкой.
- Конструкторы обобщённых структур: `Pair[int, u8](10, 2)`, выведенный `Pair(42, 3.5)`, через алиас `IntBox(42)`.
- Разрешение неоднозначности `handlers[i](code)` и `clamp[int](...)` выполняется автоматически (если имя до `[` — локальная переменная, `global` или `const`, конструкция трактуется как вызов элемента массива).
- Поддерживаются методы у generic-структур, рекурсивные generic-функции, самоссылочные generic-структуры (`struct GNode[T] { val: T; next: GNode[T] }`, `raw struct ListNode[T] { val: T; next: *ListNode[T] }`) и импорт generic-объявлений через `import`.
- Generic-функции, `raw struct[T]` и `raw union[T]` **полностью работают в `--freestanding`**.
- В hosted-режиме мономорфизированные heap `struct[T]` полностью интегрированы с FTM (ARC, `zone`/`keep`, `trace`/`can_cycle`, `weak`, детектор циклов).

## 5. Константы (`const`), глобальные (`global`) и локальные переменные

```foolish
const MAX_BUF = 4096
const MAGIC: u32 = 0xDEADBEEF

global counter: u32 = 0
global irq_table: [Handler; 4]
global g_mtx: Mutex = null
```

- `const` — верхний уровень, вычисляется на этапе компиляции (в т.ч. `fn`-указатели и `null`).
- `global` — верхний уровень, изменяемое глобальное состояние (типы фиксированного размера, а в hosted также `str`, `Json`, `Thread`, `Mutex`). Импортируется через `import`, работает в `--freestanding`.
- Обычные переменные `x = expr` и `x: T [= expr]` локальны для своей функции/метода/лямбды или верхнего уровня.

## 6. Операторы и приоритет

От низшего к высшему:

1. `or`
2. `and`
3. `not` (унарный)
4. `==`, `!=`, `<`, `<=`, `>`, `>=` (`ptr`, `*T`, `fn(...)`, heap `struct`, `Json`, `Thread`, `Mutex` сравниваются через `==`/`!=`)
5. `|` (битовое ИЛИ)
6. `^` (битовый XOR)
7. `&` (битовое И)
8. `<<`, `>>` (битовые сдвиги)
9. `+`, `-` (`+` также конкатенирует `str + str`)
10. `*`, `/`, `%` (`int / 0` и `int % 0` бросают исключение в hosted)
11. `as Type` (явное приведение)
12. Унарные `-`, `~`, `*` (разыменование `*p`)
13. Постфиксные `expr[i]`, `expr.field`, `expr.0`, `expr.method(args)`, `expr(args)`
14. Литералы (вкл. `"""..."""` и лямбды `fn(...)`), кортежи `(a, b)`, переменные, константы, функции-значения, вызовы (вкл. `f[T](...)`), конструкторы (вкл. `Pair[A, B](...)`), `sizeof(Type)`, `(expr)`

- **Составные присваивания**: `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`.
- Битовые операторы допускают только целочисленные операнды. `&&`, `||`, `!` запрещены.

## 7. Управление потоком, `assert`, `defer`, `asm`, модули и `extern`

- Условия: `if ... else if ... else ... end` и `if <cond> -> <stmt>`.
- Сопоставление: `match <expr>` (целые типы, `str`, `bool`, `enum`) с `case <pat> -> <stmt>`, блочными `case` и `else`.
- Циклы: `repeat <n>`, `for i in <start>..<end> [step <step_expr>]`, `for x in <items>`, `for i, x in <items>`, `while <cond>`, `break`, `continue`.
- **`assert <bool_expr>[, <str_expr>]`**: в hosted бросает исключение, в `--freestanding` вызывает `__builtin_trap()`.
- **`defer <simple_stmt>`**: LIFO-уборка (удобно для `defer mutex_unlock(m)`). Работает при `return`, `break`, `continue`, размотке `throw`/`try/catch` и в `--freestanding`.
- **`asm "<instruction>"`** и **расширенный `asm(...)` (v0.9)**:
  - Простая форма генерирует `__asm__ volatile("<instruction>");`.
  - Расширенная форма: `asm("template", out("=r", lval), inout("+r", lval), in("r", expr), clobber("memory"), clobber("cc"))` генерирует `__asm__ volatile("template" : ... : ... : ...);`.
  - `out` требует ограничение, начинающееся с `=`, и изменяемый скалярный/указательный lvalue; `inout` требует `+` и изменяемый lvalue; `in` принимает любое скалярное/указательное выражение; `clobber` принимает строку (`"memory"`, `"cc"` или имя регистра). Работает в hosted и `--freestanding`.
- **`static_assert <const_bool_expr>[, "msg"]` (v0.9–v1.0)**:
  - Разрешён на верхнем уровне (в т.ч. в `--freestanding`), внутри функций (включая generic `fn[T]`) и внутри тел `struct` / `raw struct` / `raw union` (включая generic-структуры, v1.0); импортируется через `import`.
  - Выражения без `sizeof` проверяются сразу на этапе семантики (`Error [file:line:col]: static_assert failed: ...`).
  - Выражения с `sizeof(Type)` подставляют вычисленные значения `const` как литералы и генерируют чистое C99-ограничение `typedef char _fl_sa_N[(expr) ? 1 : -1] __attribute__((unused));` (0 предупреждений при `-std=c99 -Wall -Wextra -Wpedantic`).
- **Системные, аппаратные и тестовые атрибуты `@...` (v0.9–v1.0)**:
  - Ставятся непосредственно перед `fn`, `extern fn`, `global`, `raw struct`, `raw union`, методами и функциональными типами (`@abi("ms") fn(ptr, *u16) -> u64`). Импортируются через `import`, работают в hosted и `--freestanding` (кроме `@test`).
  - `@abi("ms")` / `@abi("sysv")` — соглашение вызовов (`fn`, `extern fn`, тип `fn(...)`). При `--target uefi-x64`/`elf-x64` генерирует `__attribute__((ms_abi))` / `__attribute__((sysv_abi))` напрямую; на прочих целях — портативный макрос (`#if defined(__x86_64__) || defined(_M_X64)`). Несовместимые ABI при присваивании/передаче указателя функции отклоняются ошибкой типов.
  - `@align(N)` — выравнивание в байтах (`N` — целочисленная константа, степень двойки; `fn`, `global`, `raw struct`, `raw union`), генерирует `__attribute__((aligned(N)))`.
  - `@section(".name")` — размещение функции или `global` в указанной секции (`__attribute__((section(".name")))`).
  - `@export("sym_name")` — явное не-`static` имя символа в сгенерированном C/объектном файле (без префикса `_fl_fn_`/`_fl_g_`; дублирующиеся имена экспортируемых функций/`global` отклоняются ошибкой; для `extern fn` переопределяет вызываемое имя C-символа). Запрещён на методах и generic-шаблонах.
  - `@noreturn` — для функций/`extern fn` без возвращаемого типа (`__attribute__((noreturn))`; наличие возвращаемого типа — ошибка компиляции).
  - `@used` — предотвращает удаление символа оптимизатором (`__attribute__((used))`; для `fn` и `global`).
  - `@test` **(v1.0)** — помечает функцию верхнего уровня без аргументов и возвращаемого типа (`@test fn test_math() ... end`) как юнит-тест. Не вызывается в обычных `foolish build`/`run`; автоматически запускается в `try/catch` командой `foolish test`. Запрещён в `--freestanding`, на методах и generic-функциях.
- Старые команды: `label <name>`, `goto <name>`, `ask <var>`, `show <expr>`, `stop`.
- Ошибки: `try ... catch err ... end` и `throw <str_expr>` (в hosted на стеке `jmp_buf`, thread-local при использовании потоков).
- Модули: `import "path.fooli"` (импортирует `type`, `const`, `global`, `extern`, `enum`, `struct`, `raw struct`, `raw union`, `fn`, включая generic-шаблоны).
- FFI с C: `extern fn puts(s: str) -> i32`, `extern "stdlib.h" fn getenv(name: str) -> ptr`.

## 8. Управление памятью: Foolish Tri-Tier Memory (FTM, v0.7–v0.8, hosted)

Все управляемые объекты (`T[]`, `map[K, V]`, heap `struct` и `struct[T]`, `FlStrBuf`, `Json`, `Thread`, `Mutex`) начинаются с заголовка `FlObj hdr` (`rc`, `desc`, `zone`, `weaks`, `alloc_bytes`, `purple_idx`, `color`, `flags`).

```mermaid
flowchart TD
    A["Выделение управляемого объекта"] --> B{"Текущий _fl_cur_zone != NULL?"}
    B -- "Да" --> Z["Уровень 3: Линейная зона (bump 64 КБ, rc = FL_RC_ZONE)"]
    B -- "Нет" --> C["Уровень 1: ARC-куча (rc = 1, _fl_temps)"]
    Z -- "cross-tier write / keep / return" --> P["fl_promote_to: 2-проходное копирование + fix_weaks"]
    P --> C
    P --> Z2["Родительская зона (_fl_z.prev)"]
    Z -- "Выход / return / break / throw" --> R["fl_zone_exit O(1): weak cleanup + freelist"]
    C -- "rc == 0" --> F["Мгновенное освобождение (drop_raw + free)"]
    C -- "rc > 0 и can_cycle == true" --> B2["Уровень 2: _fl_purple (Bacon-Rajan)"]
    B2 -- "Порог 1024 или mem_collect_cycles()" --> GC["Сбор циклов + clear_weaks + free"]
    FS["Режим --freestanding"] -. "Полная изоляция: 0 libc, const char *, без FTM" .- A
```

- **Уровень 1 (ARC и `_fl_temps`)**: детерминированный retain/release, временные объекты сбрасываются на границе инструкции (`fl_tmp_drain`).
- **Уровень 2 (Bacon-Rajan и `weak`)**: циклические типы (heap `struct`, `struct[T]`, `Json` и контейнеры с ними) помещаются в `_fl_purple`; автоматический сбор при `_fl_purple_live >= 1024` либо вручную `mem_collect_cycles()`. `weak` разрешён только на полях heap `struct` к heap `struct`.
- **Уровень 3 (`zone` / `keep`)**: линейные bump-чанки по 64 КБ (`FL_ZONE_CHUNK_SIZE`) с пулом до 64 свободных чанков, вложенные зоны, авто-продвижение `fl_promote_to` с сохранением sharing/циклов/`weak`.
- **Потокобезопасность FTM (v0.8)**: при наличии `Thread`/`Mutex` в программе автоматически включаются:
  - thread-local (`FL_TLS_STATIC`: `__declspec(thread)` / `_Thread_local` / `__extension__ static __thread`) для `_fl_try_top`, `_fl_err_msg`, `_fl_cur_zone`, `_fl_temps`/`_fl_tmp_len`/`_fl_tmp_cap`, `_fl_in_free` и состояния `fl_rng_next`;
  - рекурсивный мьютекс (`FL_FTM_LOCK()` / `FL_FTM_UNLOCK()`) для счётчиков `rc`, статистики `_fl_stats`, пула `_fl_free_chunks`, буферов `_fl_purple` и `_fl_gc_garbage`, флагов `_fl_auto_collect`/`_fl_collecting` и списков `weak`-ссылок.
  - В однопоточных программах накладные расходы нулевые (`FL_TLS_STATIC` = `static`, lock/unlock = no-op, `-pthread` не линкуется).
- **Объекты `Thread` и `Mutex`** всегда выделяются напрямую в ARC-куче (`zone = NULL`), чтобы выход из `zone` не перемещал `pthread_mutex_t` и не уничтожал работающий поток.

## 9. Режим `--freestanding`

- Генерируются только `#include <stdbool.h>`, `<stddef.h>`, `<stdint.h>` и явно указанные `extern`-заголовки. Строки остаются `const char *`; FTM, ARC, `FlObj`, зоны и сборщик циклов полностью отсутствуют (**0 символов libc**).
- Функции верхнего уровня экспортируются без `static` и без префикса `_fl_fn_`. `int main()` не генерируется. Внутренние мономорфизированные generic-функции и лямбды помечаются `static _fl_i_...`.
- **Разрешено:** все числовые типы (`i8`..`int`, `u8`..`u64`, `float`), `bool`, `ptr`, `*T`, `fn(...) -> ...`, **атрибуты `@abi`/`@align`/`@section`/`@export`/`@noreturn`/`@used`**, **незахватывающие лямбды**, **generic `fn[T]` / `raw struct[T]` / `raw union[T]`**, кортежи из фиксированных типов, `null`, символьные литералы `'A'`, строковые литералы (вкл. многострочные `"""..."""` без интерполяции и **UTF-16 `u"..."`**), `type`, `const`, `global`, `enum`, `raw struct`, `packed raw struct`, `raw union`, `packed raw union`, `[T; N]`, `sizeof(Type)`, `addr_of(lvalue)`, `asm` (простой и расширенный), `defer`, `assert` (`__builtin_trap()`), **`static_assert`**, `extern fn`, `fn`, `return`, `if`/`else`/`->`, `match` (кроме `str`), `repeat`, `for i in a..b [step s]`, `for [i,] x in arr`, `while`, `break`, `continue`, `label`/`goto`, арифметика, битовые операции, составные присваивания, распаковка кортежей, `as`, `len` (для `[T; N]`), **`u16_len`**, `ptr_add`, `peek8/16/32/64`, `poke8/16/32/64`, **`volatile_load`/`volatile_store`/`compiler_barrier`**, **`clz64`/`ctz64`/`popcnt64`/`bswap16`/`bswap32`/`bswap64`**, `abs` (для целых), `min`/`max`.
- **Запрещено** (строгая ошибка `Error [file:line:col]: ... not available in freestanding mode`): `show`, `ask`, `stop`, `try`/`catch`/`throw`, **`@test`**, интерполяция `{expr}` (вкл. в `"""..."""`), `str + str`, `str == str`, `match` на `str`, динамические списки `T[]`, `map`, heap `struct` (и generic heap `struct[T]`), `zone`, `keep`, `weak`, `mem_stats`, `mem_collect_cycles`, `mem_set_auto_collect`, `clear`, `sort_by`, **`Json` и `json_*`**, **`Thread`, `Mutex`, `thread_*`, `mutex_*`**, инструкции верхнего уровня вне функций, hosted-встроенные функции.

## 10. Встроенные функции

### Память, указатели и низкоуровневые операции

| Функция | Описание |
| --- | --- |
| `sizeof(Type) -> int` | Размер типа в байтах на этапе компиляции (поддерживает `raw union`). Доступна в `--freestanding`. |
| `addr_of(lvalue) -> *T` | Типизированный адрес переменной, `global`, поля `raw struct`/`raw union`/`struct`, элемента кортежа/`[T; N]`/`T[]`/`*T` или `[T; N]`. Доступна в `--freestanding`. |
| `mem_alloc(size: int) -> ptr` | Выделяет обнулённую память (`calloc`); при `size <= 0` или OOM — `throw`. |
| `mem_free(p: ptr)` | Освобождает память (`null` безопасно игнорируется). |
| `mem_copy(dst: ptr, src: ptr, n: int)` | Копирование `n` байт (`memmove`); проверка `n < 0` и `null`. |
| `mem_set(dst: ptr, val: u8, n: int)` | Заполнение `n` байт (`memset`); проверка `n < 0` и `null`. |
| `ptr_add(p: ptr, offset: int) -> ptr` | Побайтовая арифметика указателя. Доступна в `--freestanding`. |
| `peek8/16/32/64(p: ptr) -> u8/u16/u32/u64` | Чтение 1/2/4/8 байт. |
| `poke8/16/32/64(p: ptr, v: u8/u16/u32/u64)` | Запись 1/2/4/8 байт. |
| `volatile_load(p: *T) -> T` | Типизированное volatile-чтение (`*(volatile T *)p`) для примитивных/фиксированных типов (hosted: `null`-check в `try/catch`). Доступна в `--freestanding`. **(v0.9)** |
| `volatile_store(p: *T, val: T)` | Типизированная volatile-запись (`*(volatile T *)p = val`). Доступна в `--freestanding`. **(v0.9)** |
| `compiler_barrier()` | Барьер переупорядочивания компилятора (`__asm__ volatile("" ::: "memory")`). Доступна в `--freestanding`. **(v0.9)** |
| `clz64(x: u64) -> u32` | Число ведущих нулей (чистый C99, для `0` возвращает `64`). Доступна в `--freestanding`. **(v0.9)** |
| `ctz64(x: u64) -> u32` | Число младших нулей (чистый C99, для `0` возвращает `64`). Доступна в `--freestanding`. **(v0.9)** |
| `popcnt64(x: u64) -> u32` | Число единичных битов. Доступна в `--freestanding`. **(v0.9)** |
| `bswap16/32/64(x) -> u16/u32/u64` | Смена порядка байт. Доступны в `--freestanding`. **(v0.9)** |
| `u16_len(s: *u16) -> int` | Длина нуль-терминированной UTF-16 строки в единицах `u16` (hosted: проверка `null`). Доступна в `--freestanding`. **(v0.9)** |

### Телеметрия памяти и очистка (v0.7, hosted)

| Функция | Описание |
| --- | --- |
| `mem_stats() -> MemStats` | Снимок статистики FTM (`live_objects`, `live_bytes`, `zone_bytes`, `total_allocs`, `total_frees`, `zone_resets`, `promotions`, `cycles_collected`). |
| `mem_collect_cycles() -> int` | Принудительный проход сборщика циклов Bacon-Rajan. |
| `mem_set_auto_collect(enabled: bool)` | Включает/выключает авто-сбор при `_fl_purple_live >= 1024`. |
| `clear(arr: T[])` / `clear(m: map[K, V])` | Очистка контейнера на месте с release элементов и сохранением буфера. |

### JSON (новое в v0.8, hosted, RFC 8259)

| Функция | Описание |
| --- | --- |
| `json_parse(s: str) -> Json` | Полный парсер RFC 8259 (`null`, `bool`, `number`, `string` с escape и `\uXXXX` / суррогатными парами UTF-16, `array`, `object`, лимит глубины 512). При синтаксической ошибке делает `throw`. |
| `json_stringify(j: Json) -> str` | Сериализация в компактную строку JSON (при цикле делает `throw`; `NaN`/`Inf` кодируются как `null`). |
| `json_kind(j: Json) -> str` | Возвращает `"null"`, `"bool"`, `"number"`, `"string"`, `"array"` или `"object"`. |
| `json_has(j: Json, key: str) -> bool` | Проверка наличия ключа в объекте. |
| `json_get(j: Json, key: str) -> Json` | Получение значения по ключу объекта (отсутствующий ключ → `throw`). |
| `json_at(j: Json, idx: int) -> Json` | Доступ к элементу массива по индексу (проверка границ). |
| `json_len(j: Json) -> int` | Длина массива, объекта или строки (байт). |
| `json_as_str(j: Json) -> str` | Извлечение строки (иначе `throw`). |
| `json_as_int(j: Json) -> int` | Извлечение целого числа (иначе `throw`). |
| `json_as_float(j: Json) -> float` | Извлечение `float` (иначе `throw`). |
| `json_as_bool(j: Json) -> bool` | Извлечение `bool` (иначе `throw`). |
| `json_null() -> Json` | Создаёт JSON `null`. |
| `json_bool(b: bool) -> Json` | Создаёт JSON `bool`. |
| `json_int(n: int) -> Json` | Создаёт JSON целое число. |
| `json_float(x: float) -> Json` | Создаёт JSON число с плавающей точкой. |
| `json_str(s: str) -> Json` | Создаёт JSON строку. |
| `json_array() -> Json` | Создаёт пустой JSON массив. |
| `json_object() -> Json` | Создаёт пустой JSON объект. |
| `json_push(arr: Json, val: Json)` | Добавляет элемент в JSON массив. |
| `json_set(obj: Json, key: str, val: Json)` | Записывает или обновляет ключ JSON объекта. |

### Многопоточность (новое в v0.8, hosted)

| Функция | Описание |
| --- | --- |
| `thread_spawn(entry: fn()) -> Thread` | Запускает новый поток ОС (`pthread_create` / `_beginthreadex`), выполняющий `entry` (обычную функцию или лямбду без захвата). Автоматически очищает thread-local `_fl_temps` и `_fl_err_msg` при завершении потока. |
| `thread_join(t: Thread)` | Ожидает завершения потока (повторный вызов безопасен). |
| `mutex_new() -> Mutex` | Создаёт новый мьютекс (`pthread_mutex_t` / `CRITICAL_SECTION`). |
| `mutex_lock(m: Mutex)` | Блокирует мьютекс. |
| `mutex_unlock(m: Mutex)` | Разблокирует мьютекс (удобно использовать с `defer mutex_unlock(m)`). |

### Списки, строки и файлы (v0.6–v0.8, hosted)

| Функция | Описание |
| --- | --- |
| `sort(arr: int[] \| float[] \| str[])` | Сортировка списка на месте по возрастанию (`qsort`). |
| `sort_by(arr: T[], cmp: fn(T, T) -> int)` | Сортировка списка любого типа (включая структуры) на месте с компаратором-лямбдой (пирамидальная сортировка `O(1)` по памяти, безопасна при `throw`). **(v0.8)** |
| `reverse(arr: T[])` | Разворот списка любого типа на месте. |
| `slice(arr: T[], start: int, end_idx: int) -> T[]` | Новый список из `[start, end_idx)` (поддерживаются отрицательные индексы). |
| `upper(s: str) -> str` / `lower(s: str) -> str` | Перевод ASCII-символов в верхний/нижний регистр. |
| `append_file(path: str, content: str) -> bool` | Дозапись строки в конец файла (`"ab"`). |

### Остальные встроенные функции (v0.2–v0.5, hosted)

- Списки/словари/массивы: `push`, `pop`, `len` (также для `str` и `[T; N]`), `has`, `del`, `keys`.
- Файлы/ФС/рандом/система: `read_file`, `write_file`, `file_exists`, `read_bytes`, `write_bytes`, `list_dir`, `mkdir`, `remove_file`, `cwd`, `ord`, `chr`, `rand`, `sleep`, `exec`, `args`, `env`, `time_ms`.
- Преобразования: `to_str`, `to_int`, `to_float`, `to_hex`, `to_bin`.
- Строки: `split`, `join`, `trim`, `contains`, `starts_with`, `ends_with`, `replace`, `index_of`, `substr`.
- Математика: `abs`, `min`, `max`, `sqrt`, `pow`.

## 11. Примеры и структура проекта

- [examples/hello.fooli](examples/hello.fooli), [examples/fib.fooli](examples/fib.fooli) — v0.1.
- [examples/v02_demo.fooli](examples/v02_demo.fooli) — v0.2.
- [examples/v03_lib.fooli](examples/v03_lib.fooli), [examples/v03_demo.fooli](examples/v03_demo.fooli) — v0.3.
- [examples/v04_demo.fooli](examples/v04_demo.fooli), [examples/kernel_stub.fooli](examples/kernel_stub.fooli) — v0.4.
- [examples/v05_demo.fooli](examples/v05_demo.fooli), [examples/v05_kernel.fooli](examples/v05_kernel.fooli) — v0.5.
- [examples/v06_demo.fooli](examples/v06_demo.fooli), [examples/v06_kernel.fooli](examples/v06_kernel.fooli) — v0.6.
- [examples/v07_demo.fooli](examples/v07_demo.fooli) — v0.7 (FTM: 50k `zone`+`keep`, 10k ARC, циклы, `weak`, `clear()`).
- [examples/v08_demo.fooli](examples/v08_demo.fooli) — v0.8 (дженерики `fn[T]`/`struct[T]`/`raw struct[T]`/`type IntBox`, лямбды + `sort_by`, `raw union`/`packed raw union`, `"""..."""`, JSON parse/build/stringify внутри и вне `zone` + битый JSON в `try/catch`, `thread_spawn`/`thread_join`/`Mutex` + проверка `mem_stats()` `live=0 bytes=0 zone=0`).
- [examples/v08_kernel.fooli](examples/v08_kernel.fooli) — автономный `--freestanding` модуль v0.8 (`raw union`, `packed raw union`, `clamp[u32]`, `raw struct Pair[u32, u8]`, лямбда-обработчик, 0 символов libc).
- [examples/v08_project/](examples/v08_project/) — пример проекта с `foolish.toml` (`name`, `entry`, `output`, `freestanding = false`, `libs = ["m"]`), импортируемым generic-модулем `src/utils.fooli` и точкой входа `src/main.fooli`.
- [examples/v09_demo.fooli](examples/v09_demo.fooli) — v0.9 (`@align`, `@export`, `@used`, `@noreturn`, `@abi("ms")`, расширенный `asm` с `out`/`inout`/`in`/`clobber`, `volatile_load`/`volatile_store`, `compiler_barrier`, `clz64`/`ctz64`/`popcnt64`/`bswap16/32/64`, `u"..."` + `u16_len`, `static_assert` с `const` и `sizeof`).
- [examples/v09_uefi_stub.fooli](examples/v09_uefi_stub.fooli) — каркас UEFI-загрузчика (`--freestanding` / `--target uefi-x64` → PE32+ `BOOTX64.EFI`, `--target elf-x64 --linker-script` → ELF64 `kernel.elf`, `@abi("ms")`, `@export("efi_main")`, `@align(16)`/`@align(4096)`, `@section(".bss.uefi")`, `packed raw struct` `EfiTableHeader`/`Elf64Header`, `u"\\foolish\\kernel.elf"`, `static_assert`, `volatile_store`, `compiler_barrier`, 0 символов libc).
- [examples/v10_test.fooli](examples/v10_test.fooli) — набор юнит-тестов v1.0–v1.1 с `@test` (`assert`, `try/catch`, FTM-зоны + `defer` + `zone`/`keep` + `return`, дженерики + `static_assert` внутри generic-функций и структур, лямбды + `sort_by`, JSON, UTF-16, битовые примитивы, регрессии на `defer` с несколькими `return` и сборку циклических графов через `mem_collect_cycles()`).
- [examples/os_hello/](examples/os_hello/) — минимальная автономная связка **Foolish OS Hello** (`boot_info.fooli`, UEFI-загрузчик `boot.fooli` → `BOOTX64.EFI`, bare-metal ядро `kernel.fooli` → `kernel.elf` с шахматным фоном и 8×8 bitmap-надписью `"FOOLISH OS"` + `asm("hlt")`, `kernel.ld`, `foolish.toml`, `README.md`, 0 символов libc).
- Исходники компилятора Stage 0 (C99): `foolish.h`, `lexer.c`, `parser.c`, `codegen.c`, `main.c`, `Makefile`.
- Self-hosted компилятор и нативный бэкенд `x86_64`/`ELF64`: [selfhost/](selfhost/) ([selfhost/README.md](selfhost/README.md)), карта архитектуры — [ARCHITECTURE.md](ARCHITECTURE.md).
- Регрессионные и нативные тесты: `tests/selfhost_regressions/`, `tests/native/` (`01_arith.fooli` .. `15_catch_null_oob.fooli`).
- Краткий обзор и быстрый старт: [README.md](README.md).

## 12. Нативный бэкенд `x86_64`, `native_rt.fooli` и нативная самосборка (v2.1b)

Этапы **v2.0a–v2.1b** реализуют в `selfhost/` полностью автономный оптимизирующий конвейер генерации машинного кода `x86_64`, статических `ELF64` (Linux / bare-metal) и `PE32+` (`win-x64` `.exe` и UEFI `uefi-x64` `BOOTX64.EFI`), а также встроенный hosted Linux рантайм на самом Foolish (`selfhost/native_rt.fooli`):

`AST -> cg_generate_ex (семантическая проверка, изолированный AST) -> (+ native_rt в hosted Linux ELF64) -> selfhost/ir.fooli -> selfhost/x86_64.fooli -> selfhost/elf64.fooli | selfhost/pe64.fooli`

Перед `merge_native_rt` и понижением в IR во всех нативных командах (`build --native`, `build --emit-ir`, `check --native`, `run --native`) обязательно выполняется полная семантическая и типовая проверка пользовательского кода через `cg_generate_ex` на отдельном разобранном AST (чтобы `ir_lower_program_opt` получал нетронутый AST со всеми дженериками); для `win-x64` без `--freestanding` проверка идёт в hosted-режиме, а для `--freestanding`, `uefi-x64` и `elf-x64` — в freestanding-режиме (с учётом `--deny-warnings` и `--no-warnings`, без дублирования диагностик).

Генерация полностью детерминирована (побайтово воспроизводима), использует **0% C**, не вызывает `gcc`, `clang` или `lld` и не линкует `libc`. По умолчанию остаётся C99-бэкенд (`--backend c`), поэтому `stage1.c == stage2.c` сохраняется на 100%.

### 12.1. Использование из CLI (`build/foolish_s2` и `build/foolish_n1`)

```sh
# Полная нативная самосборка компилятора (0% C, 0% libc, без gcc/clang/ld)
make selfhost-native
build/foolish_s2 build --native selfhost/main.fooli -o build/foolish_n1

# Вывод текстового IR без сборки бинарника (stdout или -o <file.ir>)
build/foolish_s2 build --emit-ir examples/fib.fooli -o fib.ir

# Проверка совместимости исходника с нативным бэкендом v2.1b (семантика + IR)
build/foolish_s2 check --native examples/hello.fooli

# Отключение оптимизатора IR и x86_64-peephole (для отладки / сравнения)
build/foolish_s2 build --native --no-opt tests/native/14_opt_correctness.fooli -o t14_noopt

# Hosted static ELF64 x86_64 (vaddr 0x400000, chmod 0755, .symtab + native_rt + safety)
build/foolish_s2 build --native tests/native/11_heap_collections.fooli -o t11

# Freestanding bare-metal ELF64 (vaddr 0x100000, 0 syscall, 0 native_rt, .symtab + @export)
build/foolish_s2 build --native --freestanding examples/os_hello/kernel.fooli -o kernel.elf

# PE32+ UEFI приложение (Subsystem=10, 0 импортов DLL, .reloc, 0 native_rt)
build/foolish_s2 build --native --target uefi-x64 examples/os_hello/boot.fooli -o BOOTX64.EFI

# PE32+ Windows x64 консольный EXE (Subsystem=3, KERNEL32.dll IAT, 0 native_rt)
build/foolish_s2 build --native --target win-x64 examples/hello.fooli -o hello.exe

# Сборка и запуск ELF64 (напрямую на x86_64 или через qemu-x86_64)
build/foolish_s2 run --native examples/hello.fooli
```

### 12.2. Поддерживаемое подмножество языка и встроенный рантайм `native_rt.fooli` (`v2.1b`)

- **Базовый IR и новые возможности `v2.1` (все цели):** `i8`/`i16`/`i32`/`i64` (`int`), `u8`/`u16`/`u32`/`u64`, `float` (SSE2 `f64`), `bool`, `ptr`, `*T` (`ir_pointee_type`), `ir_lit_fits`/`ir_promote_int`, `'A'` → `u8`, `tab[k](x)`, предвычисление всех частей интерполяции в `show` до вывода, кортежи, `raw struct`/`packed`/`union`, `[T; N]`, `fn`-указатели и лямбды, `sret`, `@abi("ms"|"sysv")`, `@align`, `@export`, `@noreturn`, `@used`, `u"..."`/`u16_len`, `volatile_load`/`volatile_store`, `compiler_barrier()`, `clz64`/`ctz64`/`popcnt64`/`bswap*`, `defer`, `match`, `static_assert`.
  - **Дженерики (мономорфизация в `ir.fooli`):** обобщённые функции `fn[T, ...]` (явные аргументы, вывод типов, рекурсия, вызов дженерика из дженерика, неиспользуемые шаблоны не порождают IR), `raw struct[T]`, `packed raw struct[T]`, `raw union[T]`, heap `struct[T]` (вкл. самоссылочные `GNode[T]` и `raw struct ListNode[T]`, позиционные конструкторы, `type`-алиасы `type IntBox = Box[int]`, методы `self`).
  - **Расширенный `asm(...)` для `x86_64`:** `asm("template", out(...), inout(...), in(...), clobber(...))` в hosted и `--freestanding` (0 `syscall`); ограничения `=r`/`+r`/`r`/`=a`/`a`/`=d`/`d`/`=c`/`c`/`Nd`/`i`; clobber `memory`/`cc`/GPR; инструкции `rdtsc`, `cpuid`, `inb`/`outb`/`inw`/`outw`/`inl`/`outl`, `mov` (GPR и `cr0`/`cr2`/`cr3`/`cr4`), `lgdt`/`lidt`/`invlpg`, `rdmsr`/`wrmsr`, `cli`/`sti`/`hlt`/`pause`/`nop`/`mfence`/`lfence`/`sfence`, `add`/`sub`/`xor`/`xchg` с `%0`/`%1`/`%2`. Неподдерживаемые шаблоны отклоняются ошибкой с `^`.
  - **Оптимизатор IR и `x86_64` (по умолчанию включён в `--native`, отключается `--no-opt` / `-O0`):** свёртка констант и переходов, алгебраические упрощения (`x+0`, `x-0`, `x*1`, `x*0`, `x|0`, `x&0`, `x^0`, `x-x`), strength reduction (`* pow2 -> shl`, unsigned `/ pow2 -> shr`, unsigned `% pow2 -> and`), локальное распространение копий, DCE чистых инструкций и недостижимых блоков (без удаления `volatile_*`, `compiler_barrier()`, `asm`, `syscall`, `call`, `setjmp`/`longjmp`, перехватываемых `/0`, `%0`, `INT64_MIN / -1`), внутриблочный кэш регистров (`rax`/`rcx`/`rdx`/`r8..r11`) и короткие кодирования `imm8`/`imm32` для ALU/`cmp`/сдвигов/`IrCheckBounds`.
- **Hosted Linux `ELF64` (`selfhost/native_rt.fooli`, 0% C, 0% libc, НЕ подключается в `--freestanding`, `uefi-x64`, `win-x64`):**
  - Упакован как 33 коротких строковых чанка (`< 2000` байт, 0 `-Woverlength-strings` под `gcc -std=c99 -Wpedantic`), парсится и сливается в IR перед кодогенерацией поверх минимального слоя `__fl_syscall6` + `setjmp`/`longjmp` (`IrSyscall6`, `IrSetjmp`, `IrLongjmp`) и глобальных `_fl_rt_argc`/`_fl_rt_argv`/`_fl_rt_envp` из `_start`.
  - **Аллокатор кучи:** segregated free-list (12 классов 32..65536 байт) поверх `mmap`-арен по 4 МБ и `munmap` для крупных блоков (`_fl_rt_alloc`, `_fl_rt_realloc`, `_fl_rt_free`, `mem_alloc`, `mem_free`, `mem_copy`, `mem_set`).
  - **Heap `struct`:** позиционные конструкторы, поля, методы `self`, `==`/`!= null`, `null`-проверки, циклические ссылки.
  - **Динамические строки `str`:** `+`, `==`/`!=` (безопасно с `null`), `<..>=`, `match`, интерполяция `"{expr}"` в любых выражениях (вкл. `to_str(enum)`), `"""..."""`, `len`, `substr` (fast path с кэшем `_fl_rt_chr_tbl` для 1 байта), `index_of`, `contains`, `starts_with`, `ends_with`, `replace`, `trim`, `upper`, `lower`, `split`, `join`, `ord`, `chr`, `to_str`, `to_int`, `to_float`, `to_hex`, `to_bin`.
  - **Динамические списки `T[]`:** единый заголовок `{ len, cap, data, elem_size }` (1/2/4/8 байт и value-агрегаты), `T[][]`, `[a, b]`/`[]` (пустой литерал `[]` без выводимого типа элемента отклоняется ошибкой компиляции), `push`, `pop`, `len`, `clear`, `slice`, `reverse`, `sort` (итеративный bottom-up merge sort), `for x in arr` / `for i, x in arr`; выход за границы и `pop()` пустого списка бросают ошибку через `_fl_rt_throw` (перехватываются в `try/catch`).
  - **Словари `map[K, V]`:** открытая адресация (FNV-1a / splitmix64, tombstone, resize ×2) для `str` и `int` ключей (`m[k] = v`, `m[k]`, `has`, `del`, `len`, `keys`, `clear`); отсутствующий ключ бросает `"Key not found: <key>"` через `_fl_rt_throw`.
  - **Файлы, ФС, процессы, время и исключения:** `args()`, `env(name)`, `read_file`, `write_file`, `append_file`, `read_bytes`, `write_bytes`, `file_exists`, `remove_file`, `mkdir`, `cwd`, `list_dir` (`getdents64`), `exec(cmd)` (`fork`/`execve`/`wait4`), `time_ms` (`clock_gettime`), `sleep` (`nanosleep`), `abs`/`min`/`max`, `try`/`catch`/`throw` (на `IrSetjmp`/`IrLongjmp` с раскруткой `_fl_rt_try_top` и скрытыми try-фреймами для `defer`, перехватом `/0`, `%0`, `INT64_MIN / -1` через `_fl_rt_chk_div` и запретом сочетания `goto`/меток и `defer` в одной функции), маппинг `extern` `write`/`chmod`/`exit` компилятора `selfhost/` в `_fl_rt_sys_*`.
- **Не поддерживаются в `--native` `v2.1`:** `zone`/`keep`, `json`, `Thread`/`Mutex`, `ask`, `weak` и произвольные `extern`-вызовы в hosted-режиме (ошибка `Native backend (v2.1) does not yet support ...` с указателем `^`).

### 12.3. ABI, проверки безопасности, масштабирование и форматы `ELF64` / `PE32+`

- **Calling conventions:** System V AMD64 и `@abi("ms")` (32-байтный shadow space, сохранение `rbx, rbp, rdi, rsi, r12-r15`, 16-байтовое выравнивание).
- **Hosted-проверки безопасности (0 в `--freestanding`):** вне `try` ошибки безопасности пишут `Error: <msg>\n` в `stderr` и завершают процесс с `rc = 1` при OOB (`[T; N]`/`T[]`), разыменовании `null` (`*p`, `p.field`), вызове `null`-`fn`-указателя, `/0`, `%0`, `INT64_MIN / -1` (для `INT64_MIN % -1` возвращается `0`, как в Stage 0), `pop()` пустого списка, отсутствующем ключе `map` и ложном `assert`. Внутри `try/catch` (и при наличии `defer`) `[T; N]` OOB, `null`-разыменование (`*p`, `p.field`), вызов `null`-`fn`-указателя, `/0`, `%0`, `INT64_MIN / -1`, OOB `T[]`, `pop()` пустого списка и отсутствующий ключ `map` (`"Key not found: <key>"`) бросаются через `_fl_rt_throw` (в hosted Linux `ELF64` `x64_emit_call_panic_raw` вызывает `_fl_rt_throw` с NUL-терминированным сообщением в `RDI`) с полной раскруткой `defer`.
- **Метаданные компилятора в бинарниках:** `ELF64` содержит не-загружаемую секцию `.comment` (`SHF_MERGE | SHF_STRINGS`, `sh_addr = 0`, 0 байт в `PT_LOAD`) со строкой `"\0Foolish v2.1b (native x86_64) - made by CarMezz (and gemini)\0"`; `PE32+` (`.exe` и `BOOTX64.EFI`) содержит 16-битный DOS Stub (`int 21h`, `"Foolish v2.1b PE32+\r\nmade by CarMezz (and gemini)\r\n$"`, `e_lfanew = 0x90`).
- **Масштабирование под `selfhost/`:** O(1) FNV-1a хэш-таблицы в `ir.fooli` (`rodata_strs`, `sigs`, `structs`, `consts`), `x86_64.fooli` (`enc.syms`) и `elf64.fooli` (`seen`). `build/foolish_n1` (~4.0 МБ статический `ELF64`, 689 символов, 0 `PT_INTERP`, 0 `(bad)` / 0 `<unknown>`) собирается за считанные секунды без вызова C-компилятора.
- **Freestanding и `PE32+`:** 0 `syscall` и 0 `native_rt` в `--freestanding` (`assert` → `ud2`); `uefi-x64` (`BOOTX64.EFI`, `Subsystem=10`, **0 импортов DLL**, `.reloc`); `win-x64` (`.exe`, `Subsystem=3`, `KERNEL32.dll` IAT).

### 12.4. Тесты `tests/native/` и цели `make selfhost-native` / `make test-native`

- `tests/native/01_arith.fooli` .. `06_defer.fooli` — базовое покрытие v2.0a.
- `tests/native/07_regress.fooli` — регрессии аудита (`if/else if/else`, составные присваивания, top-level + `fn main()`).
- `tests/native/08_safety.fooli` — позитивные проверки безопасности (7 негативных кейсов `rc=1` проверяются в `make test-native`).
- `tests/native/09_v20b_features.fooli` — SSE2 `float`, кортежи, `fn`-указатели и лямбды, `sret`, `@abi("ms")`, `@export`, `u"..."`, битовые примитивы, `volatile_*`.
- `tests/native/10_narrow_addr.fooli` — узкие типы + промоушн литералов, `'A'` → `u8`, `addr_of`/`volatile_load`/`volatile_store`/`*p` на `[u8; 8]` и знаковых `i16`/`i32`, `tab[k](x)` и `INT64_MIN % -1 == 0`.
- `tests/native/11_heap_collections.fooli` — heap `struct` + связный список + методы, динамические `str` + `match` + интерполяция + `to_str(enum)`, `T[]` (`int[]`, `u8[]`, `str[]`, `Counter[]`, `int[][]`, `push`/`pop`/`slice`/`reverse`/`sort`/`for-each`), `map[str, int]`/`map[int, str]`, `try`/`catch`, файловый ввод-вывод и `args()`.
- `tests/native/12_defer_unwind.fooli` — раскрутка `defer` при `throw`, `/0`, `%0`, `INT64_MIN / -1`, `continue`/`break`, вложенных `try/catch`, `return` внутри `try`, стресс-цикл `100000` итераций `try/catch` + `defer`, порядок вывода `show "ok {side_effect()}"` и перехват OOB `T[]`, `pop()` пустого списка и отсутствующего ключа `map` (с именем ключа в `e`).
- `tests/native/13_generics_asm.fooli` — дженерики (`fn[T]`, вывод типов, рекурсия, cross-generic, `raw struct[T]`, `packed raw struct[T]`, `raw union[T]`, `ListNode[T]`, heap `struct[T]`, `GNode[T]`, `type`-алиас, методы `self`) и переносимый расширенный `asm(...)`.
- `tests/native/14_opt_correctness.fooli` — проверка корректности свёртки констант, алгебраических упрощений, strength reduction, DCE, горячих циклов, `volatile_load`/`volatile_store` + `compiler_barrier()` и перехвата `/0`, `%0`, `INT64_MIN / -1` в `try/catch` с `defer` (идентично на Stage 0, `--native` и `--native --no-opt`).
- `tests/native/15_catch_null_oob.fooli` — перехват в `try/catch` выхода за границы фиксированного массива `[T; N]` (положительный и отрицательный индекс), разыменования `null` (`*p`, `p.field` на `*raw struct`) и вызова `null`-`fn`-указателя с раскруткой `defer` и стресс-циклом на `10000` итераций (проверяет `len(e) > 0` и порядок `defer` для побайтового совпадения между Stage 0, `--native` и `--native --no-opt`).

Цель `make selfhost-native` собирает `build/foolish_n1` через `build/foolish_s2 build --native selfhost/main.fooli`, проверяет детерминизм (`n1 == n1_chk`), `readelf -h -l -s` + `readelf -p .comment` (`0 PT_INTERP`, `ET_EXEC`, `EM_X86_64`, `.comment` `"Foolish v2.1b"`, `.symtab`, `cli_main`), `llvm-objdump -d` (`0 (bad)`, `0 <unknown>`), а на `x86_64`/`qemu-x86_64` запускает `foolish_n1 --version` и `info --ascii`, собирает `hello`/`fib` и проверяет полную неподвижную точку `foolish_n1 == foolish_n2`. Цель `make test-native` запускает `selfhost-native` и проверяет все `01`..`15`, `--no-opt`, расширенный `asm(...)` (с `-M suffix` для GNU `objdump`), safety-кейсы, негативные тесты типизации (`check --native` и `build --native` с `^`), freestanding `kernel_stub.elf`/`os_hello/kernel.elf`, `PE32+` `uefi-x64`/`win-x64` (вкл. DOS Stub `Foolish v2.1b`) и детерминизм.
