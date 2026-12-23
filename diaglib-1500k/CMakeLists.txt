cmake_minimum_required(VERSION 3.15)
project(diaglib_1500k C ASM)

# =================================================================================================
# diaglib-1500k：LS2K1500 自诊断库（独立构建，不依赖 MCI3R_AMC01 的驱动/应用目录）
#
# 两种构建：
#   1) 目标机静态库（默认；交付环境用龙芯 loongarch64-gnu-elf 工具链）
#        cmake -S . -B build-arm -DCMAKE_C_COMPILER=<cross>-gcc -DCMAKE_ASM_COMPILER=<cross>-gcc
#        cmake --build build-arm
#      本机（Arch Linux）已装 extra 仓库的 loongarch64-linux-gnu-{gcc,binutils,glibc}，可直接：
#        cmake -S . -B build-loongarch -DCMAKE_C_COMPILER=loongarch64-linux-gnu-gcc \
#              -DCMAKE_ASM_COMPILER=loongarch64-linux-gnu-gcc && cmake --build build-loongarch
#      产物 build-*/libdiag1500k.a，供 loongarch64-gnu-elf 工程链接。
#   2) 主机模拟自检/应用（无板卡时验证调度与只读约束）
#        cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
#      产物 build-host/diag_test（回归用例，全绿返回 0）与 build-host/diag_host_app（主机应用示例）。
#      板端应用 main/main_board.c 随目标机工程（port/diag_port_template.c + libdiag1500k.a）编译。
# =================================================================================================

option(DIAG_HOST_SIM "构建主机模拟自检程序（不编译 LoongArch 汇编）" OFF)
option(DIAG_INSTALL  "安装库与头文件" OFF)

set(DIAG_INC ${CMAKE_CURRENT_SOURCE_DIR}/include/diaglib)

file(GLOB DIAG_SRCS CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/periph/*.c"
     "${CMAKE_CURRENT_SOURCE_DIR}/src/feat/*.c")
set(DIAG_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(DIAG_HOST_SIM)
    find_program(HOST_CC NAMES gcc cc)
    if(NOT HOST_CC)
        message(FATAL_ERROR "DIAG_HOST_SIM 需要主机 gcc")
    endif()

    file(GLOB DIAG_SIM_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/port/host/sim/*.c")
    set(DIAG_HOST_COMMON_SRCS
        ${DIAG_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/port/host/diag_sim.c
        ${DIAG_SIM_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/port/board_template_conf.c)

    # 回归用例（原 main.c 的全部断言与故障注入）
    add_executable(diag_test
        ${DIAG_HOST_COMMON_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/main/test_main.c)
    # -Wall -Wextra 与主控工程一致；-Wno-unused-parameter 关掉端口包装的大量占位形参
    target_compile_options(diag_test PRIVATE -std=gnu11 -O1 -g -Wall -Wextra -DDIAG_HOST_SIM)
    target_include_directories(diag_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${DIAG_INC} ${DIAG_SRC_DIR})

    # 主机应用示例：上电全范围诊断 + 运行期周期诊断
    add_executable(diag_host_app
        ${DIAG_HOST_COMMON_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/main/main_host.c)
    target_compile_options(diag_host_app PRIVATE -std=gnu11 -O1 -g -Wall -Wextra -DDIAG_HOST_SIM)
    target_include_directories(diag_host_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${DIAG_INC} ${DIAG_SRC_DIR})
else()
    # 目标机：与 MCI3R_AMC01 用同一套工具链与选项，避免 ABI 不一致
    set(DIAG_C_FLAGS_DEFAULT "-march=loongarch64 -mstrict-align -O0 -Wall -Wextra -nostdinc -ffreestanding")
    set(DIAG_C_FLAGS "${DIAG_C_FLAGS_DEFAULT}" CACHE STRING "诊断库 C 编译选项")
    set(DIAG_ASM_FLAGS "-march=loongarch64" CACHE STRING "诊断库汇编编译选项")

    enable_language(C ASM)
    add_library(diag1500k STATIC
        ${DIAG_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/asm/inst_diag.S
        ${CMAKE_CURRENT_SOURCE_DIR}/src/asm/gen_reg_diag.S
        ${CMAKE_CURRENT_SOURCE_DIR}/src/asm/conf_reg_diag.S)

    target_include_directories(diag1500k PUBLIC ${DIAG_INC})
    # 源码里既有 <diaglib/xx.h> 也有 "xx.h" 两种包含写法，与主机模拟构建一致补上 include/ 顶层
    target_include_directories(diag1500k PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_include_directories(diag1500k PRIVATE ${DIAG_SRC_DIR}) # periph 文件引用 diag_groups.h
    # -nostdinc 会把 stddef.h/stdarg.h 这类自述头也挡掉，显式补回编译器自带的那一份
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=include
                    OUTPUT_VARIABLE DIAG_CC_FREESTANDING_INC
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(DIAG_CC_FREESTANDING_INC)
        # 该目录与编译器隐式搜索路径重名，CMake 会把它从 -I 里去掉，配合 -nostdinc 后
        # stdint.h 反而找不到；用 SHELL: 原始选项绕过 CMake 的去重。
        target_compile_options(diag1500k PRIVATE "SHELL:-I ${DIAG_CC_FREESTANDING_INC}")
    endif()
    # string.h 等 libc 声明来自工具链 sysroot（龙芯 gnu-elf 工具链内置 newlib；本机用
    # loongarch64-linux-gnu-glibc 头文件替代，只编译声明、不链接）。有则补，无则保持原状。
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-sysroot
                    OUTPUT_VARIABLE DIAG_CC_SYSROOT
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    foreach(DIAG_SYSROOT_INC "usr/include" "include")
        if(DIAG_CC_SYSROOT AND IS_DIRECTORY "${DIAG_CC_SYSROOT}/${DIAG_SYSROOT_INC}")
            target_compile_options(diag1500k PRIVATE "SHELL:-isystem ${DIAG_CC_SYSROOT}/${DIAG_SYSROOT_INC}")
        endif()
    endforeach()
    # 业务方只需再提供 diag_port_t 的四个回调，不再需要把驱动头文件塞给诊断库
    separate_arguments(DIAG_C_FLAGS) # 整串会被当成单个 -march 取值，必须拆成列表
    target_compile_options(diag1500k PRIVATE ${DIAG_C_FLAGS})
    target_compile_options(diag1500k PRIVATE -pthread)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/asm/inst_diag.S
                                PROPERTIES COMPILE_FLAGS "${DIAG_ASM_FLAGS}")

    if(DIAG_INSTALL)
        install(TARGETS diag1500k ARCHIVE DESTINATION lib)
        install(DIRECTORY include/diaglib DESTINATION include)
    endif()
endif()
