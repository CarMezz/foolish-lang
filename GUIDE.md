# Полное руководство по программированию на Foolish v2.4.0

Практический гайд: от первой программы и синтаксиса до ООП, интерфейсов, `try/catch/finally`, FTM-памяти, многопоточности, нативной сборки `x86_64` (0% C, 0% libc) и `--freestanding`-ядер ОС.

> - Краткая спецификация и таблица приоритетов: [DOCS.md](DOCS.md)
> - История изменений и статус всех stage: [V22_CHANGELOG.md](V22_CHANGELOG.md)
> - Устройство компиляторов: [ARCHITECTURE.md](ARCHITECTURE.md)

---

## Оглавление

1. [Выбор компилятора и быстрый старт](#1-выбор-компилятора-и-быстрый-старт)
2. [Основы: переменные, типы, литералы и строки](#2-основы-переменные-типы-литералы-и-строки)
3. [Условия, циклы, `match`, `label`/`goto`/`stop`](#3-условия-циклы-match-labelgotostop)
4. [Функции, кортежи, лямбды и дженерики](#4-функции-кортежи-лямбды-и-дженерики)
5. [Списки, фиксированные массивы и словари](#5-списки-фиксированные-массивы-и-словари)
6. [`enum`, структуры, `raw struct`, `raw union`, ООП и интерфейсы](#6-enum-структуры-raw-struct-raw-union-ооп-и-интерфейсы)
7. [Модули, циклические импорты, `init` и `foolish.toml`](#7-модули-циклические-импорты-init-и-foolishtoml)
8. [Исключения, `defer`, `assert` и `synchronized`](#8-исключения-defer-assert-и-synchronized)
9. [Память FTM и работа с указателями](#9-память-ftm-и-работа-с-указателями)
10. [Шпаргалка по встроенным функциям](#10-шпаргалка-по-встроенным-функциям)
11. [Юнит-тесты `@test`](#11-юнит-тесты-test)
12. [Системное программирование и `--freestanding` (0 libc)](#12-системное-программирование-и---freestanding-0-libc)
13. [Нативный бэкенд `x86_64` (0% C, 0% libc)](#13-нативный-бэкенд-x86_64-0-c-0-libc)
14. [Типовой пример: всё вместе](#14-типовой-пример-всё-вместе)
15. [Частые ошибки и отличия C99 vs Native](#15-частые-ошибки-и-отличия-c99-vs-native)

---

## 1. Выбор компилятора и быстрый старт

В репозитории доступны три равнозначных компилятора версии **2.4.0**:

| Бинарник | Как устроен | Когда использовать |
| --- | --- | --- |
| `foolish.exe` | Stage 0 (эталон на C99) | Быстрая проверка, трансляция в C99 через `gcc`/`clang` |
| `build/foolish_s2.exe` | Stage 2 (self-hosted, собран через C99) | Полнофункциональный CLI с `info`, `--native`, `--emit-ir` и кросс-сборкой |
| `build/foolish_n2.exe` | Native `x86_64` (0% C, 0% libc, только `KERNEL32.dll`) | Полностью автономная нативная сборка под Windows/UEFI/ELF64 без C-компилятора |

### Первая программа (`hello.fooli`)

```fooli
# Комментарий начинается с '#'
name = "Foolish"
version = 2.4
show "Привет, {name} {version}!"
```

Запуск и сборка:

```sh
# Быстрый запуск через C99 (Stage 0 или Stage 2)
./foolish.exe run hello.fooli
./build/foolish_s2.exe run hello.fooli

# Прямой запуск через нативный бэкенд x86_64 (на Windows без gcc!)
./build/foolish_s2.exe run --native hello.fooli
./build/foolish_n2.exe run --native hello.fooli

# Сборка исполняемого файла
./foolish.exe build hello.fooli -o hello.exe
./build/foolish_s2.exe build --native --target win-x64 hello.fooli -o hello_native.exe

# Только проверка синтаксиса и типов (не запускает gcc и не создаёт файлов)
./build/foolish_s2.exe check hello.fooli

# Посмотреть сгенерированный C99 или 3-адресный IR
./build/foolish_s2.exe build --emit-c hello.fooli -o hello.c
./build/foolish_s2.exe build --emit-ir hello.fooli -o hello.ir

# Версия и информация о компиляторе
./build/foolish_s2.exe --version
./build/foolish_s2.exe info --ascii
```

Полезные флаги CLI:
- `--deny-warnings` — превращает предупреждения компилятора в ошибки.
- `--no-warnings` — скрывает предупреждения.
- `--no-opt` / `-O0` — отключает оптимизатор IR и `x86_64`-peephole при нативной сборке.
- `--freestanding` — режим без ОС и без libc (для загрузчиков и ядер).
- `--target <win-x64|elf-x64|uefi-x64|triple>` — выбор целевой платформы.

> **Важно про точку входа:** в Foolish код верхнего уровня (вне функций) исполняется автоматически. Если вы пишете `fn main()` (или `fn main() -> int`), в C99-бэкенде **нужно явно вызвать `main()`** (или `_ = main()`) в конце файла — нативный бэкенд вызывает `main` автоматически, только если нет кода верхнего уровня, но явный вызов работает одинаково везде.

---

## 2. Основы: переменные, типы, литералы и строки

### Объявление переменных, констант и глобальных

```fooli
const PI: float = 3.141592653589793
const LIMIT = 100              # тип выводится автоматически

global g_counter: int = 0      # глобальная переменная
global g_names: str[]          # автоинициализируется пустым списком при старте
global g_scores: map[str, int] # автоинициализируется пустой картой при старте

x = 42                         # int (64-битный знаковый)
y: i32 = -5                    # явная аннотация типа
u: u8 = 0xFF                   # беззнаковый байт
flag: bool = true
msg: str = "текст"
empty_val: ptr = null          # нетипизированный указатель
```

Если присвоить значение в `_`, оно вычисляется и отбрасывается:

```fooli
_ = compute_side_effect()
```

### Основные типы данных

| Категория | Типы |
| --- | --- |
| Целые знаковые | `int` (`i64`), `i8`, `i16`, `i32` |
| Целые беззнаковые | `u8`, `u16`, `u32`, `u64` |
| Вещественные и логические | `float` (`f64`), `bool` (`true` / `false`) |
| Строки и байты | `str` (UTF-8), символьный литерал `'A'` имеет тип `u8`, UTF-16 литерал `u"Hi"` (`*u16`) |
| Указатели | `ptr` (как `void *`), типизированные `*T` (например, `*u8`, `*MyStruct`) |
| Коллекции | `T[]` (динамический список), `[T; N]` (фиксированный массив), `map[K, V]` |
| Прочие | `(T1, T2, ...)` (кортеж), `fn(T1, T2) -> R` (указатель на функцию), `Json`, `Thread`, `Mutex` |

Алиасы типов:

```fooli
type Byte = u8
type BytePtr = *Byte
type IntPair = (int, int)
type BinOp = fn(int, int) -> int
```

### Литералы и приведение типов

```fooli
dec = 1_000_000       # десятичный (поддерживаются '_')
hex = 0xDEAD_BEEF     # шестнадцатеричный
bin = 0b1010_0101     # двоичный
ch = 'Z'              # u8 (90)
big: u64 = 0xCBF29CE484222325   # большие u64 (> INT64_MAX) лучше писать в hex

# Явное приведение: expr as Type
n = 3.9 as int        # 3
b = n as u8           # 3
f = n as float        # 3.0
```

### Строки, интерполяция и многострочный текст

```fooli
a = "Foolish"
b = 2
show "Язык {a}, версия {b}.4, фигурные скобки: {{ok}}"

multi = """
первая строка
вторая строка
"""

# Конкатенация и сравнение
full = a + " v" + to_str(b)
assert full == "Foolish v2"
```

---

## 3. Условия, циклы, `match`, `label`/`goto`/`stop`

В Foolish блоки закрываются словом `end` (фигурных скобок и отступов-как-синтаксиса нет, но читаемые отступы — хороший тон). Однострочное тело пишется через `->`.

### `if / else if / else`

```fooli
score = 82
if score >= 90
    show "Отлично"
else if score >= 70
    show "Хорошо"
else
    show "Нужно подтянуть"
end

if score == 82 -> show "Точно 82!"
```

### Циклы: `while`, `for`, `repeat`

```fooli
# while
k = 3
while k > 0
    show k
    k -= 1
end

# Диапазоны (верхняя граница включительна!)
for i in 0..4
    show i            # 0, 1, 2, 3, 4
end

# Диапазон с шагом (step 0 вызывает перехватываемую ошибку в hosted)
for i in 10..0 step -2
    show i            # 10, 8, 6, 4, 2, 0
end

# Обход списка или фиксированного массива
names = ["Ada", "Grace", "Linus"]
for name in names
    show name
end

# Обход с индексом
for i, name in names
    show "{i}: {name}"
end

# repeat N раз
repeat 3
    show "ok"
end
```

`break` и `continue` работают во всех циклах (включая вложенные `match` и `try/finally` — при выходе корректно срабатывают `defer` и `finally`).

### `match`

Работает по целым, `bool`, `str` и `enum`:

```fooli
cmd = "start"
match cmd
    case "start" -> show "Запуск"
    case "quit"
        show "Выход"
    else
        show "Неизвестная команда: {cmd}"
end
```

### `label`, `goto`, `stop`

Удобны для конечных автоматов и низкоуровневого кода:

```fooli
n = 3
label loop_start
if n == 0 -> goto done
show "T-{n}"
n -= 1
goto loop_start

label done
show "Пуск!"
stop
```

> В hosted-режиме нельзя смешивать `goto`/`label` и `defer` внутри одной и той же функции.

---

## 4. Функции, кортежи, лямбды и дженерики

### Функции

```fooli
fn add(a: int, b: int) -> int
    return a + b
end

# Короткая форма для одного выражения
fn square(x: int) -> int = x * x

# Процедура без возвращаемого значения
fn greet(who: str)
    show "Привет, {who}!"
end
```

### Кортежи и множественный возврат

```fooli
fn divmod(a: int, b: int) -> (int, int)
    return (a / b, a % b)
end

pair = divmod(17, 5)
assert pair.0 == 3 and pair.1 == 2

q, r = divmod(23, 4)
_, only_r = divmod(19, 7)
```

### Функции первого класса и лямбды

Лямбды в Foolish незахватывающие (без замыканий) и компилируются в обычные указатели на функции с нулевыми накладными расходами:

```fooli
type IntFn = fn(int, int) -> int

fn apply(a: int, b: int, op: IntFn) -> int = op(a, b)

res = apply(6, 7, fn(x: int, y: int) -> int = x * y)
assert res == 42

nums = [5, 1, 9, 2]
sort_by(nums, fn(a: int, b: int) -> int = b - a)   # по убыванию
```

### Дженерики

Мономорфизируемые обобщённые функции и структуры:

```fooli
fn pick_first<T>(a: T, b: T) -> T
    _ = b
    return a
end

struct Box<T>
    value: T
end

n = pick_first(10, 20)        # тип T выводится
s = pick_first<str>("a", "b") # явное указание типа
bx = Box<int>(42)
assert bx.value == 42
```

---

## 5. Списки, фиксированные массивы и словари

### Динамические списки `T[]`

```fooli
nums: int[] = [10, 20, 30]
push(nums, 40)
last = pop(nums)           # 40
nums[1] = 99
show "len={len(nums)} slice={len(slice(nums, 0, 2))}"

sort(nums)
reverse(nums)
clear(nums)

# Пустой список требует аннотацию типа:
empty_list: str[] = []
```

### Фиксированные массивы `[T; N]`

Размещаются по значению (на стеке или прямо внутри `raw struct`) и работают даже в `--freestanding`:

```fooli
buf: [u8; 4] = ['A', 'B', 'C', 'D']
assert len(buf) == 4 and buf[0] == 'A'
```

### Словари `map[K, V]`

```fooli
scores: map[str, int]
scores["Ada"] = 100
scores["Grace"] = 200
assert has(scores, "Ada")
assert scores["Ada"] == 100

ks = keys(scores)
removed = del(scores, "Grace")
assert removed and not del(scores, "Grace")
```

Обращение к несуществующему ключу `scores["missing"]` бросает перехватываемую ошибку (можно поймать в `try/catch`).

---

## 6. `enum`, структуры, `raw struct`, `raw union`, ООП и интерфейсы

### `enum`

```fooli
enum State
    Idle
    Run
    Dead
end

st = State.Run
show "state={st}"      # state=Run
```

### Управляемые структуры (`struct`) и ООП (`extends`, `super`, `is`)

Обычный `struct` хранится в куче под управлением FTM-памяти (поддерживает наследование, виртуальные методы, `super`, `is` и `interface`).

```fooli
struct Animal
    name: str
    fn speak() -> str = self.name + ": ..."
end

struct Dog extends Animal
    breed: str
    fn speak() -> str = super.speak() + " woof(" + self.breed + ")"
end

struct Puppy extends Dog
    months: int
    fn speak() -> str = super.speak() + " yip({self.months})"
end

p = Puppy("Luna", "husky", 5)
a: Animal = p

assert a.speak() == "Luna: ... woof(husky) yip(5)"   # виртуальный вызов
assert (a is Animal) and (a is Dog) and (a is Puppy)
assert type_name(a) == "Puppy"
assert type_id(a) > 0
```

### Интерфейсы (`interface`, `implements`)

Интерфейсы реализуются как fat-pointer `{ obj, vtbl }` (hosted-режим, запрещены в `--freestanding` и на `raw struct`):

```fooli
interface Named
    fn get_name() -> str
end

interface Greeter
    fn greet(who: str) -> str
end

struct Robot implements Named, Greeter
    id: int
    fn get_name() -> str = "R-{self.id}"
    fn greet(who: str) -> str = "BEEP#{self.id} " + who
end

r = Robot(42)
g: Greeter = r
assert g.greet("World") == "BEEP#42 World"
assert (g is Greeter) and (g is Robot)
assert type_name(g) == "Robot"

# Интерфейсы можно класть в списки, карты и глобальные переменные
gs: Greeter[] = [r]
assert gs[0] != null

# Вызов метода на null-интерфейсе бросает перехватываемое исключение
ng: Greeter = null
try
    _ = ng.greet("X")
catch err
    show "caught: {err}"
end
```

Если базовая ссылка `e: Base` фактически хранит потомка `Sub`, то приведение `i: Iface = e` сохраняет динамический тип `Sub` и для вызовов методов, и для `type_name`/`type_id`/`is`.

### Низкоуровневые типы (`raw struct`, `packed raw struct`, `raw union`)

Хранятся **по значению**, без заголовков FTM и vtable — идеальны для протоколов, аппаратных регистров и ядер ОС:

```fooli
packed raw struct VgaCell
    ch: u8
    attr: u8

    fn set_attr(a: u8)
        self.attr = a
    end
end

raw union Bits32
    u: u32
    f: i32
end

raw struct Vec2
    x: int
    y: int
    fn sum() -> int = self.x + self.y
end

raw struct Vec3 extends Vec2
    z: int
    fn sum3() -> int = self.x + self.y + self.z
end
```

Нельзя смешивать наследование `raw struct` и обычного `struct`, а также наследовать от `raw union`.

---

## 7. Модули, циклические импорты, `init` и `foolish.toml`

### Импорты (включая циклические)

```fooli
# a.fooli
import "b.fooli"
fn fa() -> int = 10 + fb()
show fa()

# b.fooli
import "a.fooli"
fn fb() -> int = 32
```

Повторные и взаимные импорты безопасно дедуплицируются; все импортированные файлы объединяются в единое плоское пространство имён.

### Блоки `init ... end`

Аналог Java `<clinit>`: выполняются один раз при старте программы в порядке зависимостей модулей (после инициализации глобальных списков/карт, до `main()` и кода верхнего уровня):

```fooli
global g_lut: map[str, int]

init
    g_lut["diamond"] = 56
    g_lut["gold"] = 41
end
```

Блоки `init` запрещены в `--freestanding`.

### Файл проекта `foolish.toml`

```toml
name = "my_app"
entry = "src/main.fooli"
output = "build/my_app"
target = "win-x64"         # или elf-x64 / uefi-x64 / triple
freestanding = false
libs = ["m"]
cflags = ["-O2"]
ldflags = []
```

После создания `foolish.toml` можно запускать `foolish build`, `foolish check`, `foolish run` и `foolish test` без указания пути к файлу.

---

## 8. Исключения, `defer`, `assert` и `synchronized`

### `try / catch / finally` и `throw`

Поддерживаются `try/catch`, `try/finally` (без `catch`) и `try/catch/finally`:

```fooli
try
    throw "boom"
catch err
    show "Поймано: {err}"
finally
    show "Выполнится всегда"
end
```

В `try/catch` перехватываются:
- явный `throw expr`;
- деление/остаток на `0` и переполнение деления `INT64_MIN / -1`;
- выход за границы списков и `[T; N]`;
- отсутствующий ключ `map`;
- разыменование `null`-указателя, `null`-интерфейса и вызов `null`-указателя на функцию;
- провалившийся `assert` (в hosted-режиме);
- ошибки `read_file`, `to_int`, `to_float`, `pop` на пустом списке и `step 0` в `for`.

### `defer`

Выполняется в обратном порядке (LIFO) при любом выходе из блока/функции: нормальном завершении, `return`, `break`, `continue` и `throw`:

```fooli
fn work()
    buf = mem_alloc(128)
    defer mem_free(buf)
    poke8(buf, 42)
    if peek8(buf) == 42 -> return   # mem_free(buf) всё равно вызовется!
end
```

### `assert` и `static_assert`

```fooli
static_assert(sizeof(u64) == 8, "нужна 64-битная платформа")
assert 2 + 2 == 4, "арифметика сломалась"
```

### `synchronized(mtx)`

Критическая секция поверх `Mutex`, автоматически отпускающая блокировку при обычном выходе, `return`, `break`, `continue` и `throw`:

```fooli
global g_mtx: Mutex = null
global g_hits: int = 0

init
    g_mtx = mutex_new()
end

synchronized(g_mtx)
    g_hits += 1
end
```

*(В нативном однопоточном рантайме `Mutex` реализован без потоков ОС, чтобы `synchronized` и раскрутка ошибок работали идентично C99.)*

---

## 9. Память FTM и работа с указателями

В hosted C99-режиме работает **Foolish Tri-Tier Memory (FTM)**:
1. **ARC** (подсчёт ссылок для обычных объектов).
2. **Bacon-Rajan** сборщик циклических ссылок (`mem_collect_cycles()`, `mem_set_auto_collect(bool)`).
3. **Zones** — временные арены с массовым освобождением и продвижением возвращаемого значения через `keep`:

```fooli
result: Animal = zone
    tmp = Puppy("Rex", "lab", 4)
    keep tmp          # автоматически продвигается наружу с сохранением типа Puppy
end
```

Доступны `weak`-поля (в C99) и телеметрия `mem_stats()` (`live`, `bytes`, `frees`, `zone_bytes`).

### Указатели и битовые операции

```fooli
val: u32 = 0
p: *u32 = addr_of(val)
*p = 0x12345678
assert *p == 0x12345678

raw_mem = mem_alloc(16)
defer mem_free(raw_mem)
poke_f32(raw_mem, 1.5)
poke_f64(ptr_add(raw_mem, 8), 2.75)
assert peek_f32(raw_mem) == 1.5
assert peek_f64(ptr_add(raw_mem, 8)) == 2.75

rot = rotl64(0x123456789ABCDEF0, 8)
assert rotr64(rot, 8) == 0x123456789ABCDEF0
```

`peek_f32`/`poke_f32`/`peek_f64`/`poke_f64`/`rotl64`/`rotr64` работают и в `--freestanding` (0 libc).

---

## 10. Шпаргалка по встроенным функциям

| Категория | Функции |
| --- | --- |
| Общие / преобразования | `show`, `ask`, `len`, `to_str`, `to_int`, `to_float`, `to_hex`, `to_bin`, `chr`, `ord`, `type_name`, `type_id` |
| Строки и UTF-16 | `split`, `join`, `trim`, `upper`, `lower`, `contains`, `starts_with`, `ends_with`, `replace`, `index_of`, `substr`, `char_at`, `str_hash`, `utf16_len`, `utf16_at`, `from_utf8_bytes` |
| Списки и карты | `push`, `pop`, `slice`, `sort`, `sort_by`, `reverse`, `clear`, `has`, `keys`, `del` |
| Математика | `abs`, `min`, `max`, `sqrt`, `cbrt`, `pow`, `hypot`, `exp`, `log`, `log2`, `log10`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan2`, `sinh`, `cosh`, `tanh`, `floor`, `ceil`, `round`, `fabs`, `fmod`, `is_nan`, `is_inf`, `rand` |
| Файлы и система | `read_file`, `write_file`, `append_file`, `read_bytes`, `write_bytes`, `mem_read_file(path, p, n) -> bool`, `mem_write_file(path, p, n) -> bool`, `file_exists`, `remove_file`, `mkdir`, `list_dir`, `cwd`, `args`, `env`, `exec`, `time_ms`, `time_us`, `time_ns`, `sleep_ms` |
| Память / биты / MMIO | `addr_of`, `sizeof`, `ptr_add`, `mem_alloc`, `mem_free`, `mem_copy`, `mem_set`, `peek8/16/32/64`, `poke8/16/32/64`, `peek_f32/f64`, `poke_f32/f64`, `rotl64`, `rotr64`, `clz64`, `ctz64`, `popcnt64`, `bswap16/32/64`, `volatile_load`, `volatile_store`, `compiler_barrier` |
| FTM (C99 hosted) | `mem_stats`, `mem_collect_cycles`, `mem_set_auto_collect` |
| JSON (C99 hosted) | `json_parse`, `json_stringify`, `json_kind`, `json_get`, `json_at`, `json_has`, `json_len`, `json_as_str/int/float/bool`, `json_null/bool/int/float/str/array/object`, `json_push`, `json_set` |
| Потоки (C99 hosted) | `thread_spawn`, `thread_join`, `mutex_new`, `mutex_lock`, `mutex_unlock` |

---

## 11. Юнит-тесты `@test`

Атрибут `@test` позволяет запускать тесты прямо встроенным раннером (`foolish test`):

```fooli
@test
fn test_math()
    assert 2 + 2 == 4
    assert hypot(3.0, 4.0) == 5.0
end
```

```sh
./foolish.exe test my_test.fooli
./build/foolish_s2.exe test examples/v10_test.fooli
```

Если передать каталог, компилятор рекурсивно найдёт и запустит все файлы `*_test.fooli`.

---

## 12. Системное программирование и `--freestanding` (0 libc)

В режиме `--freestanding` нет ОС, кучи, `show`, `try/catch`, `interface`, `init`, строк в куче, списков и карт — зато гарантирован **ноль символов libc** и полный доступ к железу:

```fooli
@noreturn
fn halt()
    while true
        asm "hlt"
    end
end

@export("kmain")
fn kmain() -> u64
    buf: [u8; 8]
    poke_f32(addr_of(buf[0]), 1.5)
    poke_f64(addr_of(buf[0]), 2.5)
    r = rotl64(0x123456789ABCDEF0, 8)
    return rotr64(r, 8) + (peek_f64(addr_of(buf[0])) as u64)
end
```

Полезные атрибуты:
- `@abi(ms)` / `@abi(sysv)` — соглашение о вызовах (например, для `efi_main`).
- `@export("имя")` — явное имя символа.
- `@align(N)` — выравнивание функции или глобальной переменной.
- `@section(".text.boot")` — размещение в конкретной секции.
- `@noreturn` — функция не возвращает управление.
- `@used` — не выкидывать символ.

Сборка примеров из репозитория:

```sh
# Ядро ELF64 (0 libc, без gcc/ld)
./build/foolish_s2.exe build --native --target elf-x64 --freestanding examples/os_hello/kernel.fooli -o kernel.elf

# Загрузчик UEFI PE32+ (Subsystem=10, 0 DLL-импортов)
./build/foolish_s2.exe build --native --target uefi-x64 examples/os_hello/boot.fooli -o BOOTX64.EFI

# Или через C99-эмиттер
./build/foolish_s2.exe build --freestanding --emit-c examples/kernel_stub.fooli -o kernel.c
```

---

## 13. Нативный бэкенд `x86_64` (0% C, 0% libc)

Компиляторы `build/foolish_s2.exe` и `build/foolish_n2.exe` умеют напрямую генерировать бинарники без вызова `gcc`, `clang` или `ld`:

```sh
# Windows x64 консольный .exe (KERNEL32.dll only, 7 импортов)
./build/foolish_s2.exe build --native --target win-x64 app.fooli -o app.exe
./build/foolish_n2.exe run --native app.fooli

# Статический Linux ELF64 (0 PT_INTERP, vaddr 0x400000)
./build/foolish_s2.exe build --native --target elf-x64 app.fooli -o app

# Текстовый дамп 3-адресного IR
./build/foolish_s2.exe build --emit-ir app.fooli -o app.ir

# Нативная самосборка компилятора (n2 == n3 побайтово!)
./build/foolish_n2.exe build --native --target win-x64 selfhost/main.fooli -o build/foolish_n3.exe
```

---

## 14. Типовой пример: всё вместе

```fooli
interface Shape
    fn area() -> float
end

struct Rect implements Shape
    w: float
    h: float
    fn area() -> float = self.w * self.h
end

struct ScaledRect extends Rect
    k: float
    fn area() -> float = super.area() * self.k * self.k
end

global g_shapes: Shape[]
global g_log: str = ""

init
    push(g_shapes, Rect(3.0, 4.0))
    push(g_shapes, ScaledRect(3.0, 4.0, 2.0))
end

fn main()
    total = 0.0
    try
        for s in g_shapes
            assert s != null
            total += s.area()
            show "{type_name(s)} area={s.area()}"
        end
    finally
        g_log = "done"
    end
    assert total == 60.0 and g_log == "done"
    show "TOTAL={total}"
end

main()
```

Запуск на всех трёх компиляторах выдаёт одинаковый вывод:

```text
Rect area=12
ScaledRect area=48
TOTAL=60
```

---

## 15. Частые ошибки и отличия C99 vs Native

1. **Не забудьте `main()` в конце файла** — в C99-бэкенде `fn main()` сама по себе не вызывается автоматически.
2. **Пустой список `[]` без типа** — пишите `xs: int[] = []` (компилятору нужен тип элемента).
3. **Несколько мутирующих вызовов внутри одного `show "..."`**: например, `show "{del(m, "a")} {len(m)}"`. В C99 порядок вычисления аргументов `printf` не специфицирован (в MinGW GCC — справа налево!), тогда как native `x86_64` вычисляет строго слева направо. Выносите мутацию в отдельную строку перед `show`.
4. **Большие беззнаковые 64-битные константы (`> 9223372036854775807`)** — записывайте в шестнадцатеричной форме (`0xCBF29CE484222325`).
5. **Ограничения native `x86_64` hosted** (всё это работает в `--backend c`):
   - `Json`, `thread_spawn`/`thread_join` и произвольные внешние C/DLL `extern`-вызовы (например, `puts`) поддерживаются в C99-бэкенде;
   - `zone`/`keep` в нативном бэкенде работают как лексический блок (с сохранением типа и продвигаемого значения), но без отдельной арены и сборщика циклов.
6. **UTF-8 BOM** — лексеры Stage 0 и Stage 2 автоматически пропускают ведущий BOM, но для переносимости лучше сохранять `.fooli` в UTF-8 без BOM.
