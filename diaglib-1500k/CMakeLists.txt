cmake_minimum_required(VERSION 3.15)
project(diaglib_1500k C ASM)

# =================================================================================================
# diaglib-1500k：LS2K1500 自诊断库（独立构建，不依赖 MCI3R_AMC01 的驱动/应用目录）
#
# 两种构建：
#   1) 目标机静态库（默认）
#        cmake -S . -B build-arm && cmake --build build-arm
#      产物 build-arm/libdiag1500k.a，供 loongarch64-gnu-elf 工程链接。
#   2) 主机模拟自检（无板卡时验证调度与只读约束）
#        cmake -S . -B build-host -DDIAG_HOST_SIM=ON && cmake --build build-host
#      产物 build-host/diag_demo，直接运行（演示 + 断言）。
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
    add_executable(diag_demo
        ${DIAG_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/port/host/diag_sim.c
        ${DIAG_SIM_SRCS}
        ${CMAKE_CURRENT_SOURCE_DIR}/port/board_template_conf.c
        ${CMAKE_CURRENT_SOURCE_DIR}/main/main.c)
    # -Wall -Wextra 与主控工程一致；-Wno-unused-parameter 关掉端口包装的大量占位形参
    target_compile_options(diag_demo PRIVATE -std=gnu11 -O1 -g -Wall -Wextra -DDIAG_HOST_SIM)
    target_include_directories(diag_demo PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${DIAG_INC} ${DIAG_SRC_DIR})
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
    target_include_directories(diag1500k PRIVATE ${DIAG_SRC_DIR}) # periph 文件引用 diag_groups.h
    # -nostdinc 会把 stddef.h/stdarg.h 这类自述头也挡掉，显式补回编译器自带的那一份
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=include
                    OUTPUT_VARIABLE DIAG_CC_FREESTANDING_INC
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(DIAG_CC_FREESTANDING_INC)
        target_include_directories(diag1500k PRIVATE ${DIAG_CC_FREESTANDING_INC})
    endif()
    # 业务方只需再提供 diag_port_t 的四个回调，不再需要把驱动头文件塞给诊断库
    target_compile_options(diag1500k PRIVATE ${DIAG_C_FLAGS})
    target_compile_options(diag1500k PRIVATE -pthread)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/asm/inst_diag.S
                                PROPERTIES COMPILE_FLAGS "${DIAG_ASM_FLAGS}")

    if(DIAG_INSTALL)
        install(TARGETS diag1500k ARCHIVE DESTINATION lib)
        install(DIRECTORY include/diaglib DESTINATION include)
    endif()
endif()
