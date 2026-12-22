#ifndef __DIAG_IO_H__
#define __DIAG_IO_H__

/**************************************************************************************************
 * Filename:   diag_io.h
 * Purpose:    诊断库自用的寄存器访问层。加入两道保护：
 *               1) 阶段门禁：运行阶段（DIAG_PHASE_RUN）的任何写请求被丢弃并计入审计，
 *                  使"运行诊断不改动外设"成为结构性保证，不依赖寄存器表；
 *               2) 访问后端可切换：DIAG_HOST_SIM 下转发到访问模型，便于在无 2K1500 板卡的
 *                  主机上验证调度与只读约束。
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

/* ---- 阶段门禁与写审计（由 diag_state 提供实现）---- */

/* 当前是否允许写外设：仅 DIAG_PHASE_BOOT 返回 1 */
int diag_io_write_allowed(void);

/* 记录一次实际发生的写（addr/width/val），用于清单核对与调试 */
void diag_io_write_trace(uint64_t addr, uint32_t width, uint64_t val);

/* 记录一次被门禁丢弃的写；host 模拟据此断言运行期零写 */
void diag_io_write_blocked(uint64_t addr, uint32_t width, uint64_t val);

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
 * PCIe 配置空间基址：从 ECAM 基址 0x1a000000 的 BAR0 读出实际配置空间基址。
 * 与工程原宏等价，但走受控读接口，避免裸指针常量在模拟环境崩溃。
 */
static inline uint64_t diag_pci_addr(uint32_t dev, uint32_t func)
{
    volatile uint64_t *cfg = (volatile uint64_t *)(uintptr_t)(0x800000001a000000ULL | (((uint64_t)dev) << 11) |
                                                           (((uint64_t)func) << 8));
    return (uint64_t)(*cfg) & 0xFFFFFFFFFFFFFFF8ULL;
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
 * 统一写入口：所有对外设的写都必须经此宏，运行阶段的写会被门禁拦下。
 * 宽度参数单位为字节，与 reg_t.bitwidth/8 一致。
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
 * 诊断独占缓冲区（DMA 描述符环、报文缓冲）的访问：不走外设写门禁。
 * 地址由板级配置给出（diag_gmac_comm_conf_t 的 desc_base/buf_base），必须是物理/不可缓存地址；
 * 库在这里只做"读写自己声明过的区间"，不构成对业务内存的访问。
 * 写这些地址的诊断项一律只在上电阶段执行，因此仍受"RUN 阶段不写"的整体约束。
 */
#ifndef DIAG_HOST_SIM

#define diag_mem_read32(x)     (*(volatile uint32_t *)(uintptr_t)(x))
#define diag_mem_write32(v, x) (*(volatile uint32_t *)(uintptr_t)(x) = (uint32_t)(v))

#else

#define diag_mem_read32(x)     (uint32_t)diag_sim_read((uint64_t)(x), 4)
#define diag_mem_write32(v, x) diag_sim_write((uint64_t)(x), 4, (uint64_t)(v))

#endif /* DIAG_HOST_SIM */

#endif /* __DIAG_IO_H__ */
