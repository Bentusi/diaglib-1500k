/**************************************************************************************************
 * Filename:   diag_port_template.c
 * Purpose:    板端移植模板：把diaglib-1500k接到现有驱动上。
 *             复制本文件到你的工程（或直接把里面的函数搬进 diag_class.c），
 *             然后在 main() 里 diag_init(&g_diag_port, &cfg) 之前确保 bspInit() 已完成。
 *             必选：
 *               now_us     —— 时间片核算。用 rdtime.d（LoongArch 计时器，64 位不担心溢出）。
 *                             原 src/diag/diagnostic.c 里的 udelay() 也是它，本模板复用同一定时源。
 *               crit_enter/exit —— 关/开全局中断（CSR_CRMD.IE）。
 *                             注意：指令诊断与通用寄存器诊断会占用 t0~t8/a0 等暂存寄存器，
 *                             RAM 分片在"备份-改写-恢复"之间存在窗口，两者都必须在临界区内。
 *               ram_base/len —— 诊断独占工作区。工程里已有 _ram_diag_start 段（见 link.lds），
 *                             原 diag_class.c 用的 70MB 区域即由此而来，直接沿用即可。
 *               rom_base/len —— 需做 CRC 漂移检测的常量区（代码段/参数区），按内存划分文档填写。
 *             可选但功能级诊断必需：
 *               delay_us   —— 用 rdtime.d 忙等；PWM/UART/I2C/GPIO/GMAC 等回环等待依赖它，
 *                             缺失时这些功能项会按“前提未满足”自动禁用。
 *             入口：
 *               diag_port_instance() —— 返回已绑定链接段工作区的端口实例，供 main_board.c 使用。
 * 合同需求:   交付-2 芯片诊断库的移植前提：now_us 是 R1.2/R10.2 的比对基准，delay_us 是全部功能级需求的硬前提
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include <stdint.h>
#include <stdarg.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"

/* 工程既有能力 */
#include "loongarchregs.h" /* csr_readq / csr_writeq / CSR_CRMD_IE */
#include "timer.h"         /* drdtime() */
#include "stdio.h"         /* vprintk() */

/* rdtime.d 的计数频率：2K1500 默认 100MHz（1 tick = 10ns）。若板级改过时钟需同步改这里。 */
#define DIAG_TIME_TICK_HZ (100000000ULL)
#define DIAG_TIME_TICKS_PER_US (DIAG_TIME_TICK_HZ / 1000000ULL)

static uint64_t diag_now_us_impl(void)
{
    return drdtime() / DIAG_TIME_TICKS_PER_US;
}

static diag_irq_flags_t diag_crit_enter_impl(void)
{
    uint64_t crmd = csr_readq(LOONGARCH_CSR_CRMD);

    if ((crmd & CSR_CRMD_IE) != 0)
    {
        csr_writeq(crmd & ~CSR_CRMD_IE, LOONGARCH_CSR_CRMD);
        /* 关中断后需同步流水线，保证后续访存不被重排到关中断之前 */
        __asm__ __volatile__("bar 0x10" ::: "memory");
    }
    return (diag_irq_flags_t)crmd;
}

static void diag_crit_exit_impl(diag_irq_flags_t flags)
{
    if ((flags & CSR_CRMD_IE) != 0)
    {
        csr_writeq((uint64_t)flags, LOONGARCH_CSR_CRMD);
    }
}

static void diag_log_impl(const char *fmt, va_list ap)
{
    /* 复用工程自带的轻量打印，避免诊断库引入 libc stdio */
    vprintk(fmt, ap);
}

/*
 * 忙等延时：功能级诊断“发激励 -> 等待响应 -> 比对”的硬前提。
 * 等待发生在库包裹的临界区内，不能睡眠让出 CPU，因此只能按 rdtime.d 自旋。
 * 运行期只读诊断项不调用它；主要消耗在上电阶段的门控/超时等待。
 */
static void diag_delay_us_impl(uint32_t us)
{
    uint64_t start = drdtime();
    uint64_t ticks = (uint64_t)us * DIAG_TIME_TICKS_PER_US;

    while ((drdtime() - start) < ticks)
    {
        /* 空循环等待计数器走够 ticks */
    }
}

/*
 * 诊断工作区。
 * _ram_diag_start / _ram_diag_end 由链接脚本给出（原工程只给了起点，
 * 这里建议在 link.lds 里补一个 _ram_diag_end，避免把长度硬编码成 70MB 这种魔法数）。
 */
extern char _ram_diag_start[];
extern char _ram_diag_end[];

/* 常量区 CRC 监测范围：默认盯代码段。也可换成参数副本区等"运行期不该变"的区域。 */
extern char __text_start[];
extern char __text_end[];

static const diag_port_t g_diag_port = {
    .now_us     = diag_now_us_impl,
    .crit_enter = diag_crit_enter_impl,
    .crit_exit  = diag_crit_exit_impl,
    .delay_us   = diag_delay_us_impl, /* 上电阶段功能诊断的门控/超时等待 */
    .log        = diag_log_impl,
    .ram_base   = 0,    /* 运行时填，见 diag_port_bind() */
    .ram_len    = 0,
    .rom_base   = 0,
    .rom_len    = 0,
};

/* 端口里带链接符号的字段只能在运行时填 */
static diag_port_t s_port;

void diag_port_bind(void)
{
    s_port             = g_diag_port;
    s_port.ram_base    = (uint64_t)_ram_diag_start;
    s_port.ram_len     = (uint64_t)(_ram_diag_end - _ram_diag_start);
    s_port.rom_base    = (uint64_t)__text_start;
    s_port.rom_len     = (uint64_t)(__text_end - __text_start);
}

/* 板端应用（main/main_board.c）通过该接口取得已绑定链接段工作区的端口实例 */
const diag_port_t *diag_port_instance(void)
{
    diag_port_bind();
    return &s_port;
}

/*
 * 配置：window_us 取"主控周期 - 各任务实测占用"的余量。
 * 依据 docs/调试记录.md 的周期耗时实测（15ms 周期，任务合计约 9ms），
 * 这里给 1000us 作为单窗口上限，RAM 每片 512B、常量区每片 4KB。
 * 上板后请用 diag_run_status().max_span_us 与各片 max_us 复核并收紧。
 */
static const diag_config_t g_diag_cfg = {
    .window_us           = 1000u,
    .ram_bytes_per_slice = 512u,
    .rom_bytes_per_slice = 4096u,
    .group_mask          = DIAG_GRP_ALL,
    .stop_on_error       = 0u, /* 上电跑完全部项，便于一次拿到完整故障清单 */
};

/* 板端启动入口：先绑定链接段工作区并装载配置，再执行一次上电全范围诊断。 */
int diag_board_setup(void)
{
    int err;

    diag_port_bind();
    err = diag_init(&s_port, &g_diag_cfg);
    if (err != 0)
    {
        return err;
    }
    return diag_boot_diag();
}
