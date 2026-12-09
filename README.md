<p align="center">
  <img src="docs/assets/condr-logo.jpg" alt="C.O.N.D.R. — Command Operating Node Data Router" width="900">
</p>

[![Build kernel](https://github.com/Ghostoraner/C.O.N.D.R/actions/workflows/build.yml/badge.svg)](https://github.com/Ghostoraner/C.O.N.D.R/actions/workflows/build.yml)
[![Project](https://badgen.net/badge/Project/experimental/orange)](https://github.com/Ghostoraner/C.O.N.D.R)
![C++23](https://badgen.net/badge/C++/23/blue)
![NASM](https://badgen.net/badge/Assembly/NASM/grey)
![Freestanding](https://badgen.net/badge/Environment/Freestanding/black)
![Arch](https://badgen.net/badge/Architecture/x86_64/grey)
![Boot](https://badgen.net/badge/Boot/Limine/purple)
![QEMU](https://badgen.net/badge/Emulator/QEMU/orange)
[![Last Commit](https://badgen.net/github/last-commit/Ghostoraner/C.O.N.D.R)](https://github.com/Ghostoraner/C.O.N.D.R/commits/main)
[![License](https://badgen.net/badge/License/MIT/green)](LICENSE)

# C.O.N.D.R.

**Command Operating Node Data Router** is an experimental 64-bit x86 operating
system written in freestanding C++23 and NASM. It boots through Limine on BIOS
and UEFI systems.

> This is an early hobby OS, not a secure or production-ready system. The shell
> runs in kernel mode.

## Features

- Limine boot, x86_64 entry point, GDT, IDT and interrupt stubs

- Remapped 8259 PIC, 100 Hz PIT ticks and interrupt-driven PS/2 input queue

- Timer-preemptive single-CPU kernel task scheduler with independent stacks (`nord::arch::scheduler`); the task index grows on demand and task records come from a configurable slab cache

- Process lifecycle with `ready`/`running`/`blocked`/`zombie` states, `exit(status)` and `wait`, plus full address-space, page and kernel-stack reclamation

- Blocking `ipc_receive`, `read_char` and `sleep_ms`: tasks park in `blocked` and wake on IPC traffic, keyboard IRQs or PIT deadlines instead of busy-waiting

- Ring 3 user tasks with per-process address spaces and an ELF64 loader

- NVMFS-backed `spawn(path, argv, envp)`: loads an ELF64 file from storage and builds a System V AMD64 initial stack with argv, envp and an auxiliary vector

- NX page protections for user data/stack pages, plus guard pages below kernel and user task stacks

- Demand-paged user memory: `brk` and anonymous `mmap` backed by a Ring 3 page-fault handler, with fault-safe `copy_from_user`/`copy_to_user` validation

- Stable exception reports with register dumps, frame-pointer call stacks, and ELF symbol lookup

- Physical page allocator, kernel heap, and virtual memory management

- 32-bit Limine framebuffer with a 12x22 console font

- PS/2 keyboard input and framebuffer command console

- User-mode keyboard input: a single user task can take keyboard focus, read characters with a blocking syscall, and return focus to the console; stack-backed waiter lists let an unbounded number of readers wait at once

- 32-bit `NodeId` (`u32`) architecture integrated across IPC, capability rights, and NVMFS storage handles

- Dynamically sized NVMFS node and tag registries backed by the kernel heap instead of fixed tables

- Preemption-safe spinlocks around PMM, NVMFS, and IPC state; every IPC connection gets its own endpoint pair

- Block device abstraction layer (`BlockDevice`) with VirtIO-blk driver registration

- Two-slot NVMFS snapshot mechanism with CRC persistence over block devices

- Kernel-level automated unit testing framework (`kernel/test/`) covering PMM and heap boundary cases, address spaces and `brk`/`mmap` demand paging with permission/negative-case and leak checks, scheduler growth and blocking sleep, process lifecycle and reclamation, NVMFS registry growth, IPC queue saturation and blocking receive, snapshot corruption rejection, keyboard queue, scalable waiter list, full `read_char` block/wake cycle and focus rules

- Freestanding command tokenizer with quoted arguments

## Build and run

Required tools: `g++` with C++23 support, `ld`, `nasm`, `make`, `git`,
`python3`, `qemu-system-x86_64`, and either `xorriso` or `genisoimage`. A dedicated
`x86_64-elf` cross-compiler is recommended; the Makefile falls back to the
host compiler and linker.

```sh
make            # build/condr.elf
make iso        # build/condr.iso (clones Limine on first use)
make usb-iso    # build/condr-usb.iso, hybrid BIOS/UEFI image (requires xorriso)
make run        # boot C.O.N.D.R. in QEMU
make debug      # boot QEMU paused for GDB
```

Click the QEMU window to give the guest keyboard focus. `Ctrl+Alt+3` switches to
the COM1 serial console; `Ctrl+Alt+1` returns to the framebuffer. Press `Ctrl+C`
in the launching terminal to stop QEMU.

For USB writing instructions and firmware notes, see [docs/USB_BOOT.md](docs/USB_BOOT.md).
The upcoming kernel milestones are tracked in [docs/ROADMAP.md](docs/ROADMAP.md).

## NVMFS & Storage

NVMFS means **Node Vector Memory File System**. It is a flat registry of typed
objects, not a pathname-based filesystem. Each node has a 32-bit ID (`u32`), type, name,
optional container ID and a byte stream. Tags are stored in a separate fixed
index and queried by key/value. `vault` and `directory` nodes can contain other
objects, but there are no POSIX paths.

Persistence is handled via a two-slot snapshot mechanism with CRC validation utilizing the abstract `BlockDevice` layer (backed by VirtIO-blk).

At boot the kernel installs a small `args` ELF program into NVMFS, so
`spawn args alpha beta` exercises the storage-backed ELF loader and the System V
initial stack.

## Console

The guest uses short, object-oriented commands rather than POSIX commands:

| Command | Action |
| --- | --- |
| `vault [NAME]` | List vaults or create one |
| `ls [ID]` | List the current container or a container ID |
| `cd ID`, `cd ..` | Enter a vault/directory object or return to its container |
| `pwd` | Show the current object context |
| `mkdir NAME`, `touch NAME` | Create directory/file objects in the current container |
| `new TYPE NAME` | Create a `file`, `directory`, `vault`, `device` or `process` node |
| `find KEY=VALUE` | Find objects through the tag index |
| `stat ID`, `rm ID` | Inspect or delete an object |
| `tag ID KEY VALUE`, `untag ID KEY VALUE` | Add or remove a tag |
| `put ID "TEXT"`, `add ID "TEXT"`, `get ID` | Replace, append or read a stream |
| `sync` | Write the current NVMFS snapshot to disk |
| `kbd-demo` | Launch the keyboard reader demo on demand |
| `spawn PATH [ARGS...]` | Load an ELF file from NVMFS, run it with arguments and wait for its status |
| `test` | Run automated kernel unit test suite |
| `memtest` | Execute memory and heap subsystem checks |
| `storagetest` | Test block device storage and snapshots |
| `sys`, `check`, `ver`, `reboot`, `help` | Status, self-test, version, reboot and help |
| `ps` | List kernel tasks and context-switch counts |

Example session on a fresh boot:

```text
vault research
cd 1
touch "boot notes"
ls
tag 2 topic kernel
find topic=kernel
put 2 "Limine enters the kernel"
get 2
stat 2
test
sys
```

IDs are monotonically assigned during each boot, so example IDs change after
creating or deleting objects. The tokenizer supports single and double quotes.

## User-mode syscalls

User programs may enter the kernel with `int 0x80` or the native `syscall`
instruction. Both use one dispatcher; the native ABI takes the number in `RAX`,
arguments in `RDI`/`RSI`/`RDX`/`R10`/`R8`/`R9`, and returns the result in `RAX`
with errors as negated `errno` values. The native entry validates canonical
user RIP/RSP inside the current address space before dispatch and before
`SYSRETQ`; an invalid context retires the task instead of loading it. NMI uses
a dedicated IST2 stack, and entry state lives in a per-CPU structure. Only CPU
0 is supported today (`MAX_CPUS = 1`); SMP needs GS-based per-CPU state and
per-CPU TSS/IST stacks.

| No. | Name | Action |
| --- | --- | --- |
| 1 | `write` | Print a buffer to the console |
| 2 | `exit` | Terminate the calling task with the `RDI` status |
| 3 | `service_register` | Register an IPC service by name |
| 4 | `service_connect` | Connect to a named IPC service |
| 5 | `service_accept` | Accept an incoming connection |
| 6 | `ipc_send` | Send a message on a handle |
| 7 | `ipc_receive` | Block until a message arrives on a handle |
| 8 | `read_char` | Block until one character arrives; requires keyboard focus |
| 9 | `kbd_focus` | `RDI != 0` takes keyboard focus, `RDI == 0` returns it to the console |
| 10 | `wait` | Wait for a child (`RDI` pid, `<= 0` for any) and collect its status |
| 11 | `sleep_ms` | Sleep for `RDI` milliseconds, waking on a PIT tick |
| 12 | `spawn` | Load an ELF file from NVMFS (`RDI` path, `RSI` argv, `RDX` envp) and return the child pid |
| 13 | `brk` | Set the program break (`RDI`; `0` queries it) |
| 14 | `mmap` | Create anonymous demand-zero pages (`RDI` hint, `RSI` length, `RDX` prot, `R10` flags) |
| 15 | `open` | Open a NVMFS file (`RDI` path, `RSI` flags, `RDX` mode) |
| 16 | `close` | Close a per-process descriptor (`RDI`) |
| 17 | `read` | Read up to `RDX` bytes from a descriptor into a user buffer |
| 18 | `write` | Write up to `RDX` bytes from a user buffer to a descriptor |
| 19 | `dup` | Duplicate a descriptor, sharing the open-file offset |
| 20 | `kill` | Send `SIGINT` (2), `SIGKILL` (9) or `SIGTERM` (15) to `RDI` pid; `0` checks access |

`exit` leaves a zombie record until the parent calls `wait`, which reclaims the
child's address space, pages, kernel stack and task record. Tasks with no living
parent are reclaimed automatically. `read_char` returns `1` on success, `-1` for
an invalid buffer and `-11` when the caller does not hold focus. While a user
task holds focus, console input is suspended. Focus is released automatically
when the task exits. `ipc_receive` and `sleep_ms` block until a message arrives
or a PIT deadline expires; no syscall busy-waits for its wakeup.

Supported signals use default terminate semantics with exit status
`128 + signal`; repeated pending posts collapse in a per-process bitmask, and
`SIGKILL` is delivered first. Posting to a blocked task wakes it, and delivery
happens at scheduler safe points before returning to user mode. Ctrl+C is
routed only to the shell's foreground child, not to the shell itself.

Each task has an independent descriptor table. Descriptors 0/1/2 are stdin,
stdout and stderr; `dup` shares the same open-file description and offset;
`spawn` inherits the parent's descriptors; and task exit closes every remaining
descriptor. Reading stdin blocks only the calling task while it owns keyboard
focus; without focus, or after losing focus while blocked, it returns
`-EAGAIN`. NVMFS files support `O_RDONLY`, `O_WRONLY`, `O_RDWR`, `O_CREAT`,
`O_EXCL`, `O_TRUNC` and `O_APPEND`.

`spawn` loads an ELF64 file from a flat NVMFS name and returns the child pid.
The kernel builds the System V AMD64 initial stack (`argc`, `argv`, `envp`, and
an auxv ending in `AT_NULL`) before entering Ring 3.

`brk` and `mmap` manage a private demand-paged user region. `brk` keeps the
exact requested byte address and only page-aligns physical allocation and
release; shrinking frees only pages fully above the new break. `mmap` honors
`PROT_READ`, `PROT_WRITE`, `PROT_EXEC` and `PROT_NONE`, enforces read-only and
inaccessible mappings, and rejects unsupported `PROT_*`/flag bits. The first
access to a page raises a page fault; the kernel decodes read/write/instruction-
fetch from the error code, allocates a zero-filled page, applies the mapping
permissions and retries only legitimate demand faults. Present protection or
NX violations are never retried; they terminate the task with status
`128 + 14`. Instruction fetch requires `PROT_EXEC`, and on CPUs with NX the
kernel marks non-executable mappings NX. `copy_from_user` and `copy_to_user`
walk the current address space, resolve demand-zero pages and enforce access
rights, so an invalid pointer returns an error instead of faulting the kernel.
The built-in `mem` and `exec` programs exercise this path, including real Ring 3
reads, writes and instruction fetches; run them with `spawn mem` and
`spawn exec` (plus `spawn exec read|none|write|prnone` for the negative cases).

The `kbd-demo` program (`user/kbd_demo.asm`) shows the flow: it takes focus,
reads five characters, echoes them, and returns focus to the console. It is not
started automatically; run it from the console with `kbd-demo`.

## Debugging

Run `make debug`, then in another terminal run:

```sh
./scripts/gdb-attach.sh
```

## Screenshots

<p align="center">
  <img src="docs/assets/screenshot-console.png" alt="C.O.N.D.R. Console and Boot" width="800">
</p>
<p align="center">
  <em>Kernel initialization, VirtIO-blk registration, and console command execution.</em>
</p>

## License

The C.O.N.D.R. source code is offered under the MIT License; see `LICENSE`.
The embedded `LatGrkCyr-12x22` console font is a separate third-party asset
licensed under GPL-2.0. Its source and attribution are documented in
`THIRD_PARTY_NOTICES.md`.

See [CONTRIBUTING.md](CONTRIBUTING.md) for contribution guidelines and
[SECURITY.md](SECURITY.md) for vulnerability reporting.

[![Architecture diagram of ghostoraner/c.o.n.d.r](https://gitdiagram.com/ghostoraner/c.o.n.d.r/diagram.png)](https://gitdiagram.com/ghostoraner/c.o.n.d.r?utm_source=readme&utm_medium=picture)

---

# C.O.N.D.R. (Русский)

**Command Operating Node Data Router** — экспериментальная 64-битная ОС для
x86, написанная на freestanding C++23 и NASM. Загружается через Limine в BIOS
и UEFI.

> Это ранний hobby-проект, не предназначенный для безопасной или промышленной
> эксплуатации. Shell работает в режиме ядра.

## Возможности

* Загрузка Limine, точка входа x86_64, GDT, IDT и обработчики прерываний
* Переназначенный PIC 8259, тики PIT 100 Гц и очередь ввода PS/2 через IRQ
* Однопроцессорный планировщик задач ядра с вытеснением по таймеру и отдельными стеками (`nord::arch::scheduler`); индекс задач растёт динамически, а записи задач берутся из настраиваемого slab-кэша
* Жизненный цикл процесса с состояниями `ready`/`running`/`blocked`/`zombie`, `exit(status)` и `wait`, а также полное освобождение адресного пространства, страниц и стека ядра
* Блокирующие `ipc_receive`, `read_char` и `sleep_ms`: задачи переходят в `blocked` и просыпаются по IPC, IRQ клавиатуры или дедлайну PIT без busy-wait
* Пользовательские задачи Ring 3 с собственными адресными пространствами и загрузчиком ELF64
* Поддержка `spawn(path, argv, envp)`: загрузка ELF64 из NVMFS и построение начального стека System V AMD64 с argv, envp и auxiliary vector
* NX-защита страниц данных и стека, guard-страницы под стеками задач ядра и пользователя
* Пользовательская память по требованию: `brk` и анонимный `mmap` через обработчик page fault Ring 3, плюс безопасная проверка `copy_from_user`/`copy_to_user`
* Стабильные отчёты об исключениях: дамп регистров, стек вызовов по frame pointer и имена функций из таблицы символов ELF
* Физический аллокатор страниц, куча ядра и управление виртуальной памятью
* Framebuffer Limine 32 bpp со шрифтом консоли 12x22
* Ввод с PS/2-клавиатуры и графическая командная консоль
* Ввод с клавиатуры для user mode: одна пользовательская задача может взять фокус клавиатуры, читать символы блокирующим syscall и вернуть фокус консоли; списки ожидания на стеке задач не ограничивают число читателей
* Архитектура 32-битных `NodeId` (`u32`), интегрированная в IPC, права возможностей и хранилище NVMFS
* Динамические реестры узлов и тегов NVMFS на куче ядра вместо фиксированных таблиц
* Спинлоки с отключением вытеснения вокруг PMM, NVMFS и состояния IPC; каждое IPC-соединение получает собственную пару endpoint'ов
* Абстракция блочных устройств (`BlockDevice`) с регистрацией драйвера VirtIO-blk
* Двухслотовый механизм снапшотов NVMFS с защитой CRC поверх блочного слоя
* Модуль автоматического юнит-тестирования ядра (`kernel/test/`) для граничных случаев PMM и кучи, адресных пространств и demand paging `brk`/`mmap` с проверкой прав, негативных случаев и утечек, роста планировщика и блокирующего сна, жизненного цикла и освобождения процессов, роста NVMFS, переполнения очередей IPC и блокирующего приёма, отказа от повреждённых снапшотов, очереди клавиатуры, масштабируемого списка ожидания, полного цикла блокировки/пробуждения `read_char` и правил фокуса
* Freestanding-токенизатор команд с поддержкой аргументов в кавычках

## Сборка и запуск

Нужны `g++` с поддержкой C++23, `ld`, `nasm`, `make`, `git`,
`qemu-system-x86_64` и `xorriso` либо `genisoimage`. Рекомендуется отдельный
кросс-компилятор `x86_64-elf`; Makefile умеет использовать host compiler/linker.

```sh
make            # сборка build/condr.elf
make iso        # сборка build/condr.iso (при первом запуске клонируется Limine)
make usb-iso    # сборка build/condr-usb.iso, hybrid BIOS/UEFI (нужен xorriso)
make run        # запуск C.O.N.D.R. в QEMU
make debug      # запуск QEMU с паузой для GDB
```

Щёлкни по окну QEMU, чтобы передать клавиатуру гостевой системе. `Ctrl+Alt+3`
переключает на serial-консоль COM1, `Ctrl+Alt+1` возвращает framebuffer.
Остановить QEMU можно через `Ctrl+C` в терминале запуска.

Инструкция по записи на USB и примечания по прошивкам: [docs/USB_BOOT.md](docs/USB_BOOT.md).
Следующие этапы разработки ядра: [docs/ROADMAP.md](docs/ROADMAP.md).

## NVMFS и Хранилище

NVMFS расшифровывается как **Node Vector Memory File System**. Это плоский
реестр типизированных объектов, а не файловая система с путями. У узла есть
32-битный ID (`u32`), тип, имя, необязательный ID контейнера и поток байтов. Теги
хранятся в отдельном фиксированном индексе и ищутся по паре ключ/значение.
Узлы `vault` и `directory` могут содержать другие объекты, но POSIX-путей нет.

Персистентность обеспечивается двухслотовым механизмом снапшотов с проверкой CRC через абстракцию `BlockDevice` (на базе VirtIO-blk).

При загрузке ядро устанавливает в NVMFS небольшую ELF-программу `args`, поэтому
`spawn args alpha beta` проверяет загрузчик из хранилища и начальный стек System V.

## Командная консоль

Используются короткие объектные команды, а не POSIX-команды:

| Команда | Действие |
| --- | --- |
| `vault [NAME]` | Показать vault-объекты или создать vault |
| `ls [ID]` | Показать объекты текущего контейнера или указанного ID |
| `cd ID`, `cd ..` | Войти в vault/directory или вернуться в контейнер-родитель |
| `pwd` | Показать текущий контекст объектов |
| `mkdir NAME`, `touch NAME` | Создать directory/file-объект в текущем контейнере |
| `new TYPE NAME` | Создать узел типа `file`, `directory`, `vault`, `device` или `process` |
| `find KEY=VALUE` | Найти объекты через теговый индекс |
| `stat ID`, `rm ID` | Показать или удалить объект |
| `tag ID KEY VALUE`, `untag ID KEY VALUE` | Добавить или удалить тег |
| `put ID "TEXT"`, `add ID "TEXT"`, `get ID` | Заменить, дописать или прочитать поток |
| `sync` | Записать текущий снапшот NVMFS на диск |
| `kbd-demo` | Запустить демонстрацию чтения клавиатуры по требованию |
| `spawn PATH [ARGS...]` | Загрузить ELF из NVMFS, запустить с аргументами и дождаться статуса |
| `test` | Запустить набор автоматических юнит-тестов ядра |
| `memtest` | Выполнить проверки подсистемы памяти и кучи |
| `storagetest` | Проверить блочное хранилище и снапшоты |
| `sys`, `check`, `ver`, `reboot`, `help` | Статус, самопроверка, версия, перезагрузка и помощь |
| `ps` | Список kernel-задач и число переключений контекста |

Пример с чистой загрузки:

```text
vault research
cd 1
touch "boot notes"
ls
tag 2 topic kernel
find topic=kernel
put 2 "Limine enters the kernel"
get 2
stat 2
test
sys
```

ID назначаются последовательно во время загрузки, поэтому примерные значения
меняются после создания или удаления объектов. Токенизатор поддерживает
одинарные и двойные кавычки.

## Системные вызовы для user mode

User-программы входят в ядро через `int 0x80` или `syscall`. Номер вызова
передаётся в `RAX`, аргументы — в `RDI`/`RSI`/`RDX`/`R10`/`R8`/`R9`, результат
возвращается в `RAX`; ошибки кодируются отрицательным `errno`.

| №  | Имя | Действие |
| --- | --- | --- |
| 1 | `write` | Вывести буфер в консоль |
| 2 | `exit` | Завершить вызывающую задачу со статусом из `RDI` |
| 3 | `service_register` | Зарегистрировать IPC-сервис по имени |
| 4 | `service_connect` | Подключиться к IPC-сервису по имени |
| 5 | `service_accept` | Принять входящее подключение |
| 6 | `ipc_send` | Отправить сообщение по дескриптору |
| 7 | `ipc_receive` | Ждать сообщение по дескриптору |
| 8 | `read_char` | Ждать один символ; требует фокуса клавиатуры |
| 9 | `kbd_focus` | `RDI != 0` берёт фокус клавиатуры, `RDI == 0` возвращает его консоли |
| 10 | `wait` | Ждать дочернюю задачу (`RDI` pid, `<= 0` — любую) и получить статус |
| 11 | `sleep_ms` | Спать `RDI` миллисекунд, просыпаясь по тику PIT |
| 12 | `spawn` | Загрузить ELF из NVMFS (`RDI` путь, `RSI` argv, `RDX` envp) и вернуть pid ребёнка |
| 13 | `brk` | Установить границу программы (`RDI`; `0` — запрос текущей) |
| 14 | `mmap` | Создать анонимные страницы по требованию (`RDI` подсказка, `RSI` длина, `RDX` prot, `R10` flags) |
| 15 | `open` | Открыть файл NVMFS (`RDI` путь, `RSI` флаги, `RDX` режим) |
| 16 | `close` | Закрыть дескриптор процесса (`RDI`) |
| 17 | `read` | Прочитать до `RDX` байтов из дескриптора в буфер пользователя |
| 18 | `write` | Записать до `RDX` байтов из буфера пользователя в дескриптор |
| 19 | `dup` | Дублировать дескриптор с общей позицией чтения/записи |
| 20 | `kill` | Послать `SIGINT` (2), `SIGKILL` (9) или `SIGTERM` (15) процессу `RDI`; `0` проверяет доступ |

Native-вход проверяет canonical RIP/RSP и диапазон user-адресов до `SYSRETQ`;
невалидный контекст завершает задачу, а не загружает его. NMI использует
отдельный IST2-стек, а состояние входа хранится в per-CPU структуре. Сейчас
поддерживается только CPU 0 (`MAX_CPUS = 1`); для SMP нужны GS-based per-CPU
состояние и отдельные TSS/IST-стеки.

`exit` оставляет zombie-запись, пока родитель не вызовет `wait`; тот освобождает
адресное пространство, страницы, стек ядра и запись задачи. Задачи без живого
родителя освобождаются автоматически. `read_char` возвращает `1` при успехе,
`-1` при неверном буфере и `-11`, если вызывающая задача не владеет фокусом.
Пока user-задача держит фокус, ввод в консоль приостановлен. Фокус снимается
автоматически при завершении задачи. `ipc_receive` и `sleep_ms` блокируют
задачу до прихода сообщения или тика PIT соответственно.

Поддерживаемые сигналы имеют стандартное действие завершения со статусом
`128 + signal`; повторные отправки одного сигнала сворачиваются в битовой маске
процесса, а `SIGKILL` обрабатывается первым. Отправка заблокированной задаче
будит её, а доставка выполняется в безопасных точках планировщика перед
возвратом в user mode. Ctrl+C посылает сигнал только foreground-процессу shell.

Каждая задача имеет независимую таблицу дескрипторов. Дескрипторы 0/1/2 — это
stdin, stdout и stderr; `dup` разделяет тот же open-file description и позицию;
`spawn` наследует дескрипторы родителя; завершение задачи закрывает все её
дескрипторы. Чтение stdin блокирует только задачу-читателя, пока она владеет
фокусом клавиатуры; без фокуса или после потери фокуса во время ожидания
возвращается `-EAGAIN`. Для файлов NVMFS поддерживаются `O_RDONLY`, `O_WRONLY`,
`O_RDWR`, `O_CREAT`, `O_EXCL`, `O_TRUNC` и `O_APPEND`.

`spawn` загружает ELF64 из плоского имени NVMFS и возвращает pid ребёнка. Ядро
строит начальный стек System V AMD64 (`argc`, `argv`, `envp` и auxv с
терминатором `AT_NULL`) перед переходом в Ring 3.

`brk` и `mmap` управляют приватной пользовательской памятью по требованию.
`brk` хранит точную запрошенную границу и выравнивает по страницам только
физическое выделение и освобождение; при уменьшении освобождаются лишь
страницы, целиком лежащие выше новой границы. `mmap` поддерживает
`PROT_READ`, `PROT_WRITE`, `PROT_EXEC` и `PROT_NONE`, запрещает запись в
read-only отображения и отклоняет неподдерживаемые биты `PROT_*`/flags.
Первое обращение к странице вызывает page fault; ядро определяет из кода
ошибки чтение, запись или выборку инструкции, выделяет заполненную нулями
страницу, применяет права отображения и повторяет только корректный demand
fault. Нарушения прав на присутствующей странице и NX никогда не повторяются:
задача завершается со статусом `128 + 14`. Выборка инструкции требует
`PROT_EXEC`, а при поддержке NX неисполняемые отображения помечаются NX.
`copy_from_user` и `copy_to_user` обходят адресное пространство, материализуют
страницы `brk`/`mmap` и проверяют права доступа, поэтому неверный указатель
возвращает ошибку, а не роняет ядро. Встроенные программы `mem` и `exec`
проверяют этот путь, включая реальные чтение, запись и выборку инструкций в
Ring 3; запускай их командами `spawn mem` и `spawn exec` (негативные режимы:
`spawn exec read|none|write|prnone`).

Программа `kbd-demo` (`user/kbd_demo.asm`) показывает весь сценарий: берёт
фокус, читает пять символов, повторяет их и возвращает фокус консоли. Она не
запускается автоматически; запусти её из консоли командой `kbd-demo`.

## Отладка

Выполни `make debug`, затем в другом терминале:

```sh
./scripts/gdb-attach.sh
```

## Скриншоты

<p align="center">
  <img src="docs/assets/screenshot-console.png" alt="C.O.N.D.R. Console and Boot" width="800">
</p>
<p align="center">
  <em>Инициализация ядра, регистрация VirtIO-blk и выполнение команд в консоли.</em>
</p>

## Лицензия

Исходный код C.O.N.D.R. распространяется по лицензии MIT; см. `LICENSE`.
Встроенный шрифт `LatGrkCyr-12x22` — отдельный сторонний ресурс под GPL-2.0.
Источник и атрибуция указаны в `THIRD_PARTY_NOTICES.md`.

Правила участия описаны в [CONTRIBUTING.md](CONTRIBUTING.md), а порядок
сообщения об уязвимостях — в [SECURITY.md](SECURITY.md).

[![Architecture diagram of ghostoraner/c.o.n.d.r](https://gitdiagram.com/ghostoraner/c.o.n.d.r/diagram.png)](https://gitdiagram.com/ghostoraner/c.o.n.d.r?utm_source=readme&utm_medium=picture)
```
