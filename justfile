chip := "GD32F470ZG"
speed := "4000"
port := "/dev/ttyACM0"
baud := "115200"

alias c := clean
alias b := build
alias ba := build-app
alias bb := build-boot
alias f := flash
alias m := monitor
alias r := run
alias s := sim
alias st := sim-term
alias sd := sim-debug
alias fmt := format

# ----------------------------------------------------------------------------
# 构建与清理
# ----------------------------------------------------------------------------

# 清理构建目录
clean:
    rm -rf build

# 构建主工程与 Bootloader（mode: Debug|Release|RelWithDebInfo|MinSizeRel）
build mode="Debug":
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE={{mode}} -DBUILD_TARGET=all -DEK_BENCH_TM=OFF -DEK_BENCH_LM=OFF
    ninja -C build

# 仅构建主工程 App（生成干净的 App compile_commands.json）
build-app mode="Debug":
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE={{mode}} -DBUILD_TARGET=app -DEK_BENCH_TM=OFF -DEK_BENCH_LM=OFF
    ninja -C build

# 仅构建 Bootloader（生成干净的 Bootloader compile_commands.json）
build-boot mode="Debug":
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE={{mode}} -DBUILD_TARGET=boot -DEK_BENCH_TM=OFF -DEK_BENCH_LM=OFF
    ninja -C build

# 使用 clang-format 格式化源码与头文件
format:
    fd -e c -e h . src include lib -x clang-format -i

# ----------------------------------------------------------------------------
# 烧录与串口监控
# ----------------------------------------------------------------------------

# 烧录带 CRC-32 元数据的 App（写入 SLOT0 及其末尾元数据，地址自动随 ek_board.h）
flash-app mode="Debug": (build-app mode)
    probe-rs download --speed {{speed}} --chip {{chip}} --binary-format hex ./build/main_signed.hex
    probe-rs reset --chip {{chip}}

# 烧录 Bootloader（写入 BOOT 分区）
flash-boot mode="Debug": (build-boot mode)
    probe-rs download --speed {{speed}} --chip {{chip}} ./build/bootloader.elf
    probe-rs reset --chip {{chip}}

# 一并烧录 Bootloader 与带 CRC-32 元数据的 App
flash-all mode="Debug": (build mode)
    probe-rs download --speed {{speed}} --chip {{chip}} ./build/bootloader.elf
    probe-rs download --speed {{speed}} --chip {{chip}} --binary-format hex ./build/main_signed.hex
    probe-rs reset --chip {{chip}}

# 烧录原始 main.elf（不含末尾元数据）
flash mode="Debug": (build-app mode)
    probe-rs download --speed {{speed}} --chip {{chip}} ./build/main.elf
    probe-rs reset --chip {{chip}}

# 复位芯片并打开串口监控
monitor:
    clear
    probe-rs reset --chip {{chip}}
    tio -b {{baud}} {{port}}

# 构建、烧录 main.elf 并打开串口监控
run mode="Debug": (flash mode) monitor

# 构建、烧录 Bootloader 并打开串口监控
bootloader mode="Debug": (flash-boot mode) monitor

# ----------------------------------------------------------------------------
# Renode 仿真
# ----------------------------------------------------------------------------

# Renode 仿真（GUI）：弹出 UART0 串口窗口，可直接敲键盘
sim: build
    renode scripts/renode/run.resc

# Renode 仿真（纯终端）：UART0 输出直接打印在本终端，不能输入
sim-term: build
    renode --plain --disable-gui -P -1 --hide-log scripts/renode/run_term.resc

# Renode 仿真 + Monitor + GDB：通过 nc 发命令，可调试
#   发命令: nc localhost 1234  →  usart0 WriteLine "help"
#   GDB  : arm-none-eabi-gdb build/main.elf -ex "target remote :3333"
sim-debug: build
    renode --plain --disable-gui --hide-log -e "machine StartGdbServer 3333" scripts/renode/run_term.resc

# ----------------------------------------------------------------------------
# 基准测试（Thread-Metric / Latency Measure）
# ----------------------------------------------------------------------------

# 构建 Thread-Metric 基准测试（case: basic|cooperative|preemptive|interrupt|interrupt_preemption|message|synchronization|memory）
tm case="basic" mode="Release" duration="30":
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE={{mode}} -DBUILD_TARGET=app -DEK_BENCH_TM={{case}} -DEK_BENCH_TM_DURATION={{duration}} -DEK_BENCH_LM=OFF
    ninja -C build

# 构建并烧录 Thread-Metric
tm-flash case="basic" mode="Release" duration="30": (tm case mode duration)
    probe-rs download --speed {{speed}} --chip {{chip}} ./build/main.elf
    probe-rs reset --chip {{chip}}

# 构建、烧录并监控 Thread-Metric
tm-run case="basic" mode="Release" duration="30": (tm-flash case mode duration)
    clear
    probe-rs reset --chip {{chip}}
    tio -b {{baud}} {{port}}

# 在 Renode 中仿真运行 Thread-Metric
tm-sim case="basic" mode="Release" duration="5": (tm case mode duration)
    renode --plain --disable-gui -P -1 --hide-log scripts/renode/run_term.resc

# 构建 Zephyr latency_measure 风格微基准（iters: 单项采样次数）
lm mode="RelWithDebInfo" iters="1000":
    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE={{mode}} -DBUILD_TARGET=app -DEK_BENCH_TM=OFF -DEK_BENCH_LM=ON -DEK_BENCH_LM_ITERS={{iters}}
    ninja -C build

# 构建并烧录 latency_measure
lm-flash mode="RelWithDebInfo" iters="1000": (lm mode iters)
    probe-rs download --speed {{speed}} --chip {{chip}} ./build/main.elf
    probe-rs reset --chip {{chip}}

# 构建、烧录并监控 latency_measure
lm-run mode="RelWithDebInfo" iters="1000": (lm-flash mode iters)
    clear
    probe-rs reset --chip {{chip}}
    tio -b {{baud}} {{port}}

# ----------------------------------------------------------------------------
# Kconfig 配置界面 (ESP-IDF Textual menuconfig)
# ----------------------------------------------------------------------------

# 交互配置主工程 (生成 include/ek_conf.h)
menuconfig:
    uv run --with esp-idf-kconfig lib/ek_platform/tools/menuconfig.py --config ek.config --out include/ek_conf.h

# 交互配置 Bootloader (生成 include/boot/ek_conf.h)
menuconfig-boot:
    uv run --with esp-idf-kconfig lib/ek_platform/tools/menuconfig.py --config boot.config --out include/boot/ek_conf.h
