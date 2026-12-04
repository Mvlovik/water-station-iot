# Water — сборка и отладка в VS Code

Проект переведён на сборку через CMake + GNU Tools for STM32 из состава
STM32CubeIDE. Исходный код (`Core/`, `Drivers/`, `.ioc`) не изменялся.

## Что установлено

- VS Code и расширения:
  - C/C++ (`ms-vscode.cpptools`)
  - CMake Tools (`ms-vscode.cmake-tools`)
  - Cortex-Debug (`marus25.cortex-debug`)
  - Serial Monitor (`ms-vscode.vscode-serial-monitor`)
  - Hex Editor (`ms-vscode.hexeditor`)
  - ARM assembly (`dan-c-underwood.arm`)
  - STM32CubeIDE for VS Code (`STMicroelectronics.stm32-vscode-extension`)
- Компилятор: `arm-none-eabi-gcc` 14.3.1 из STM32CubeIDE.
- Ninja 1.13.2 (`C:\stm32\tools\ninja\ninja.exe`).
- CMake 4.1.
- OpenOCD и ST-LINK GDB server из STM32CubeIDE.

STM32CubeIDE остаётся установленным: он нужен для CubeMX (`.ioc`) и
поставляет компилятор. Ежедневная работа — в VS Code.

Если CubeMX добавит новый `.c`-файл, добавь его в список `CORE_SOURCES`
в `CMakeLists.txt` (список явный, чтобы в сборку не попадало лишнее).

## Сборка

Из терминала VS Code:

```powershell
cmake --preset debug
cmake --build --preset debug
```

Или:

- `Ctrl+Shift+B` — задача **Build**;
- панель CMake Tools → preset **debug** → Build.

Результат:

```text
build/debug/Water.elf
build/debug/Water.bin
build/debug/Water.hex
build/debug/Water.map
```

Старая папка `Debug/` от STM32CubeIDE не используется и не изменяется.

## Прошивка

Подключить ST-LINK и выполнить задачу:

- **Flash (ST-LINK)** — через `STM32_Programmer_CLI.exe`;
- **Flash (OpenOCD)** — альтернатива через OpenOCD.

Обе задачи сначала собирают проект.

## Отладка

`F5` → **Debug (OpenOCD / ST-LINK)**.

Конфигурация использует:

- OpenOCD из STM32CubeIDE;
- `interface/stlink.cfg`, `target/stm32f0x.cfg`;
- SVD `STM32F0x2.svd` (периферия в отладчике);
- `runToEntryPoint: main`;
- предварительную сборку **Build**.

Точки останова, шаги, просмотр переменных и регистров работают через
Cortex-Debug. Плагин STM32CubeIDE for VS Code установлен дополнительно:
в нём есть Build Analyzer, просмотр регистров и менеджер ST-LINK.

## Serial Monitor

Расширение **Serial Monitor** установлено. Для UART STM32→ESP используется
`19200 8N1`. Если подключаться к ST-LINK VCP, выбрать соответствующий COM-порт.

## Если изменился путь к инструментам

CMake-файл `cmake/arm-none-eabi.cmake` автоматически ищет компилятор по маске:

```text
C:/ST/STM32CubeIDE_*/STM32CubeIDE/plugins/com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.*/tools/bin/arm-none-eabi-gcc.exe
```

Если путей несколько, берётся последний. При необходимости путь можно задать
вручную:

```powershell
cmake --preset debug -DARM_TOOLCHAIN_PATH="C:/path/to/tools/bin"
```

Пути к OpenOCD, STM32_Programmer_CLI и SVD находятся в
`.vscode/tasks.json` и `.vscode/launch.json`.

## Текущее состояние исходников

На момент настройки `Core/Src/main.c:264` содержит известную ошибку:

```c
Button_Update(&btnWateringToggle);   // переменная не объявлена
```

Поэтому сборка реального проекта останавливается на `main.c`. Это не ошибка
CMake: во временной копии с заменой на `btnWateringOutdoor` проект полностью
собирается и линкуется (`Water.bin` ≈ 24.9 КБ, FLASH 30 КБ). Исходный код по
просьбе не изменялся.
