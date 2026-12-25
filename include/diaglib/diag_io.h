#ifndef __DIAG_IO_H__
#define __DIAG_IO_H__

/**************************************************************************************************
 * Filename:   diag_io.h
 * Purpose:    诊断库自用的寄存器访问层，给所有“读/写外设寄存器”的动作套上两道保护。
 *
 * 需求背景（交付-1 / 交付-2 的总体约束，也是 R2.3 运行期配置监测的前提）：
 *   本库同时支持“上电全范围诊断”和“运行中周期诊断”。上电阶段允许写寄存器做自检
 *   （写模板再恢复原值）；运行阶段绝不能再写外设，否则可能改掉业务正在使用的串口波特率、
 *   中断路由、DMA 配置等，造成业务通信中断或数据错乱。为了不依赖每张寄存器表都标对，
 *   这里把“当前允许不允许写”做成统一入口：
 *     1) 阶段写保护：运行阶段（DIAG_PHASE_RUN）的任何写请求不落到硬件，而是调用
 *        diag_io_write_blocked() 记账并打印日志；测试可据此断言运行期外设写次数为 0；
 *     2) 可切换后端：板端直接访问内存映射的外设寄存器；主机模拟（DIAG_HOST_SIM）
 *        则转发到模拟寄存器表，使没有 2K1500 板卡时也能验证调度、只读约束和故障注入。
 *
 * 术语说明（面向不熟悉底层的读者）：
 *   - MMIO（Memory-Mapped I/O，内存映射输入输出）：外设寄存器被映射到一段地址，
 *     用普通的内存读写指令访问，读/写宽度必须与寄存器位宽一致；
 *   - 未缓存地址（uncached）：直接落到设备的总线地址，不经过 CPU 缓存，避免读到旧值；
 *   - 物理地址：芯片内部设备地址，不含虚拟地址映射基址；本库用 TO_UNCAC() 把它
 *     转成可直接访问的未缓存窗口地址。
 *
 * 硬件设计/移植约束：
 *   - 所有对外设寄存器的写都必须通过 DIAG_WRITE / writeq / writel / writew / writeb，
 *     不允许在别的文件里用裸指针直接赋值，否则运行期只读约束会被绕过；
 *   - 读写宽度由寄存器表的 bitwidth 决定（8/16/32/64 位对应 1/2/4/8 字节），
 *     宽度不对可能触发总线异常或读到错误值；
 *   - 诊断独占缓冲区（DMA 描述符环、报文缓冲）走 diag_mem_read32/write32，不经过
 *     外设写保护，但只能在上电阶段做，且地址必须来自板级配置声明的诊断专用区间；
 *   - 运行阶段连“恢复原值”的写也不能发生，所以运行期只安排纯读的时间片。
 **************************************************************************************************/

#include <stdint.h>

#ifndef DIAG_UNCAC_BASE
#define DIAG_UNCAC_BASE (0x8000000000000000ULL)
#endif

#ifndef DIAG_PHYS_MASK
#define DIAG_PHYS_MASK (0x0000FFFFFFFFFFFFULL)
#endif

#define TO_UNCAC(x) (DIAG_UNCAC_BASE | ((uint64_t)(x) & DIAG_PHYS_MASK))
#define TO_PHYS(x)  (((uint64_t)(x)) & DIAG_PHYS_MASK)

/*  cached(0x9...) -> uncached(0x8...)：清掉 DMW 选择位 60，与原 ram_diag.c 同 */
#define CACHE_TO_UNCACHE(addr) (((uint64_t)(addr)) & 0xEFFFFFFFFFFFFFFFULL)

/* ---- 阶段写保护与写操作统计（由 diag_sched.c 的状态机提供实现）---- */

/*
 * 当前是否允许真正写外设：只有已完成 diag_init 且处于上电阶段（DIAG_PHASE_BOOT）
 * 才返回 1。运行阶段、未初始化阶段一律返回 0，调用方的写请求会被拦下。
 */
int diag_io_write_allowed(void);

/*
 * 记录一次真实发生的外设写（地址 / 字节宽度 / 写入值）。
 * 目前只累计次数，供测试比较修改寄存器表前后写操作数量是否变化，确认写型自检
 * 覆盖到了哪些寄存器；参数保留用于后续调试跟踪，不改变硬件状态。
 */
void diag_io_write_trace(uint64_t addr, uint32_t width, uint64_t val);

/*
 * 记录一次被写保护丢弃的外设写。运行阶段出现这种记录说明寄存器表把运行期
 * 不该写的项标成了写类型，属于库配置错误，测试会断言该计数恒为 0；
 * 主机模拟与板端都保留日志，便于定位是哪条写请求触发。
 */
void diag_io_write_blocked(uint64_t addr, uint32_t width, uint64_t val);

/*
 * ECAM（Enhanced Configuration Access Mechanism，PCIe 扩展配置访问）槽位里 BAR0 寄存器
 * 的地址：非缓存基址 0x1a000000 | dev<<11 | func<<8 | 0x10。
 * 语义与 mci 主控工程的 PCI_ADDR 宏一致：取的是该设备/功能配置空间偏移 0x10（BAR0），
 * 不是槽位开头（0x00 处是厂商/设备 ID）。2026-12 板端首测曾因少加 0x10 把设备 ID 当
 * 基址用，所有走 PCI 窗口的外设寻址全部异常；本函数主机与板端共用，口径由回归钉死。
 */
static inline uint64_t diag_pci_cfg_addr(uint32_t dev, uint32_t func)
{
    return 0x800000001a000000ULL | (((uint64_t)dev) << 11) | (((uint64_t)func) << 8) | 0x10ULL;
}

/* ---- 后端：真实 MMIO ---- */
#if !defined(DIAG_HOST_SIM)
#define readq(x) (*(volatile uint64_t *)(uintptr_t)(x))
#define readl(x) (*(volatile uint32_t *)(uintptr_t)(x))
#define readw(x) (*(volatile uint16_t *)(uintptr_t)(x))
#define readb(x) (*(volatile uint8_t *)(uintptr_t)(x))

#define diag_raw_writeq(v, x) (*(volatile uint64_t *)(uintptr_t)(x) = (uint64_t)(v))
#define diag_raw_writel(v, x) (*(volatile uint32_t *)(uintptr_t)(x) = (uint32_t)(v))
#define diag_raw_writew(v, x) (*(volatile uint16_t *)(uintptr_t)(x) = (uint16_t)(v))
#define diag_raw_writeb(v, x) (*(volatile uint8_t *)(uintptr_t)(x) = (uint8_t)(v))

/*
 * PCIe 配置空间基址：从 ECAM 槽位的 BAR0（配置头偏移 0x10）读出该设备实际窗口基址，
 * 按 8 字节对齐后返回。走受控读接口，避免裸指针常量在主机模拟环境崩溃。
 * 参数 dev/func 为 PCIe 设备号/功能号。
 */
static inline uint64_t diag_pci_addr(uint32_t dev, uint32_t func)
{
    volatile uint64_t *bar0 = (volatile uint64_t *)(uintptr_t)diag_pci_cfg_addr((dev), (func));
    return (uint64_t)(*bar0) & 0xFFFFFFFFFFFFFFF8ULL;
}

#define PCI_ADDR(dev, func) diag_pci_addr((dev), (func))

/* ---- 后端：主机访问模型 ---- */
#else

uint64_t diag_sim_read(uint64_t addr, uint32_t width);
void     diag_sim_write(uint64_t addr, uint32_t width, uint64_t val);
uint64_t diag_sim_pci_addr(uint32_t dev, uint32_t func);

#define readq(x) diag_sim_read((uint64_t)(x), 8)
#define readl(x) diag_sim_read((uint64_t)(x), 4)
#define readw(x) diag_sim_read((uint64_t)(x), 2)
#define readb(x) diag_sim_read((uint64_t)(x), 1)

#define diag_raw_writeq(v, x) diag_sim_write((uint64_t)(x), 8, (uint64_t)(v))
#define diag_raw_writel(v, x) diag_sim_write((uint64_t)(x), 4, (uint64_t)(v))
#define diag_raw_writew(v, x) diag_sim_write((uint64_t)(x), 2, (uint64_t)(v))
#define diag_raw_writeb(v, x) diag_sim_write((uint64_t)(x), 1, (uint64_t)(v))

#define PCI_ADDR(dev, func) diag_sim_pci_addr((dev), (func))

#endif /* DIAG_HOST_SIM */

/*
 * 统一写入口：所有对外设寄存器的写都必须经此宏，运行阶段的写会被写保护拦下
 * 并计入 blocked 计数。宽度参数单位为字节（1/2/4/8），与寄存器表 reg_t.bitwidth/8 一致；
 * 先判断当前阶段是否允许写，再决定“记账并真正写硬件”还是“只记录被拦截”。
 * 用 do { ... } while (0) 包住，保证在 if/else 中当单条语句使用时不会被展开坏。
 */
#define DIAG_WRITE(width, addr, val)                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        uint64_t diag__v = (uint64_t)(val);                                                                            \
        uint64_t diag__a = (uint64_t)(addr);                                                                           \
        if (diag_io_write_allowed())                                                                                   \
        {                                                                                                              \
            diag_io_write_trace(diag__a, (uint32_t)(width), diag__v);                                                  \
            if ((width) == 8)                                                                                          \
                diag_raw_writeq(diag__v, diag__a);                                                                     \
            else if ((width) == 4)                                                                                     \
                diag_raw_writel((uint32_t)diag__v, diag__a);                                                           \
            else if ((width) == 2)                                                                                     \
                diag_raw_writew((uint16_t)diag__v, diag__a);                                                           \
            else                                                                                                       \
                diag_raw_writeb((uint8_t)diag__v, diag__a);                                                            \
        }                                                                                                              \
        else                                                                                                           \
        {                                                                                                              \
            diag_io_write_blocked(diag__a, (uint32_t)(width), diag__v);                                                \
        }                                                                                                              \
    } while (0)

#define writeq(v, x) DIAG_WRITE(8, x, v)
#define writel(v, x) DIAG_WRITE(4, x, v)
#define writew(v, x) DIAG_WRITE(2, x, v)
#define writeb(v, x) DIAG_WRITE(1, x, v)

/*
 * 诊断独占缓冲区（DMA 描述符环、报文缓冲）的访问：不走外设写保护。
 * 地址由板级配置给出（diag_gmac_comm_conf_t 的 desc_base / buf_base），必须是物理地址、
 * 不可缓存且 DMA 引擎可达；库在这里只读写自己声明的区间，不触碰业务内存。
 * 使用这些地址的功能诊断（GMAC 内部回环等）只在上电阶段执行，写缓冲只是准备测试数据，
 * 不会在运行期发生，因此仍满足“运行阶段不写外设”的总体约束。
 * 主机模拟后端同样把读写转发到模拟内存单元，便于在没有板卡时跑通回环。
 */
#ifndef DIAG_HOST_SIM

#define diag_mem_read32(x)     (*(volatile uint32_t *)(uintptr_t)(x))
#define diag_mem_write32(v, x) (*(volatile uint32_t *)(uintptr_t)(x) = (uint32_t)(v))

#else

#define diag_mem_read32(x)     (uint32_t)diag_sim_read((uint64_t)(x), 4)
#define diag_mem_write32(v, x) diag_sim_write((uint64_t)(x), 4, (uint64_t)(v))

#endif /* DIAG_HOST_SIM */

#endif /* __DIAG_IO_H__ */
