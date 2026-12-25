# Foolish OS Hello (`examples/os_hello/`)

Минимальная автономная связка **UEFI-загрузчик + bare-metal ядро**, целиком написанная на Foolish `--freestanding` (**0 символов libc**).

## Состав

- [boot_info.fooli](boot_info.fooli) — общий контракт передачи управления (`Framebuffer`, `MemRegion`, `BootInfo`, `KernelEntry` с `@align` и `static_assert`).
- [boot.fooli](boot.fooli) — UEFI-приложение (`@abi("ms")`, `@export("efi_main")`, таблицы UEFI `EfiSystemTable`, `EfiBootServices`, `EfiGraphicsOutputProtocol`, путь `u"\\foolish\\kernel.elf"`, заливка экрана и полоса прогресса через `volatile_store`, валидация ELF64-заголовка и передача `BootInfo`).
- [kernel.fooli](kernel.fooli) — ядро x86_64 (`@export("kernel_main")`, `@abi("sysv")`, `@section(".text.boot")`, шахматный фон и 8×8 bitmap-надпись `"FOOLISH OS"` в линейный фреймбуфер `*u32` через `volatile_store`, остановка через `asm("hlt")` в `@noreturn`-цикле).
- [kernel.ld](kernel.ld) — ELF64 линкер-скрипт с базовым адресом `0x00100000` (1 MiB).
- [foolish.toml](foolish.toml) — конфиг сборки `kernel.elf`.

## Проверка и сборка

```sh
# 1. Статическая проверка без вызова C-компилятора
foolish check --target uefi-x64 boot.fooli
foolish check --target elf-x64 kernel.fooli

# 2. Сборка UEFI-загрузчика (PE32+ BOOTX64.EFI)
mkdir -p build/esp/EFI/BOOT build/esp/foolish
foolish build --target uefi-x64 --cc clang boot.fooli -o build/esp/EFI/BOOT/BOOTX64.EFI

# 3. Сборка ядра (ELF64 kernel.elf) через foolish.toml
foolish build
cp build/kernel.elf build/esp/foolish/kernel.elf

# 4. Объектные файлы (проверка 0 символов libc)
foolish build --freestanding --target uefi-x64 --cc clang -c boot.fooli -o build/boot.o
foolish build --freestanding --target elf-x64  --cc clang -c kernel.fooli -o build/kernel.o
```

## Запуск в QEMU с OVMF

```sh
qemu-system-x86_64 \
  -machine q35 \
  -m 256M \
  -bios /usr/share/OVMF/OVMF.fd \
  -drive format=raw,file=fat:rw:build/esp \
  -serial stdio
```

> Примечание: в текущей реализации `boot.fooli` проверяет наличие уже загруженного ELF64-образа в `g_kernel_stage` (в качестве каркаса для следующего шага с чтением файла через `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL`), заполняет `BootInfo` и рисует экран загрузки с полосой прогресса через GOP.
