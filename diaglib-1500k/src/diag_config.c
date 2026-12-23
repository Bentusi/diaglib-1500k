/**************************************************************************************************
 * Filename:   diag_config.c
 * Purpose:    总体配置的实现：端口与运行参数的校验、缺省值填充、板级配置绑定与能力协商。
 *
 * 需求牵引（合同 CMIOT-202602458 交付-1 / 交付-2 及功能级需求 R1.2/R4.1/R4.2/R5.2/R6.2/
 *             R7.3/R8.3/R9.2/R10.2/R11.2/R12.2）：
 *   诊断库必须能装到不同板卡上运行。板卡之间差异很大：有的只有串口，有的没有贴 ECC
 *   颗粒，有的 SPI NOR 没有预留诊断扇区，有的 GPIO 没有做对外直连。如果库把“所有
 *   功能都必须存在”写死，一块裁剪过的板子就会满屏报错，无法区分“硬件确实没做”和
 *   “硬件坏了”。因此本文件把“板级是否具备条件”集中做一次协商：
 *     - 缺失的板级配置项 = 该项功能禁用，并记录到 absent（不是诊断错误）；
 *     - 只把配置完整、前提成立的功能记为 present，调度器才为它建立时间片。
 *
 * 本文件只做三件事（不认识任何寄存器地址，也不推进时间片）：
 *   1) port_check()：检查移植层提供的时钟、临界区、诊断工作区是否满足最低要求；
 *   2) config_check()：填入运行参数缺省值，检查分片对齐和板级结构版本；
 *   3) diag_config_bind_board()：逐项判断功能级硬件前提，算出 present / absent 能力位。
 *
 * 为什么配置分三层（见 diag_config.h）且本文件只管其中两层：
 *   diag_port_t     与操作系统/CPU 相关（时钟、关中断、日志、RAM/ROM 区间）；
 *   diag_config_t   与运行策略相关（时间窗、分片大小、分组开关、遇错是否停止）；
 *   diag_board_conf_t 与具体板卡原理图相关（有哪些通道、环回走线、从设备清单等）。
 *   本文件把运行层与板级层校验后绑定给调度器，芯片层寄存器地址仍留在 src/periph/，
 *   从而换板只改板级配置、换系统只改移植层，互不牵连。
 *
 * 重要限制：
 *   - 所有配置均按 const 静态数据传入，本文件只保存 board 指针，不复制、不修改；
 *     调用方必须保证该配置对象在整个诊断生命周期内有效（通常放 .rodata 或全局 const）；
 *   - diag_config_load() 成功会立即绑定板级配置并刷新能力位，失败则返回错误，
 *     调度器不会进入 ready 状态，后续诊断调用会得到 ERR_DIAG_NOT_INIT；
 *   - 能力位只表示“板级前提具备”，不代表芯片寄存器表里一定有对应寄存器；功能项
 *     自己的 ready() 还会再检查芯片层表项是否存在，两级都通过才会真正建立时间片。
 **************************************************************************************************/

#include <string.h>

#include "diag_config.h"
#include "diag_internal.h"
#include "errno_diag.h"
#include "ram_diag.h"

/* 板级绑定状态：库只保存指针，配置数据由调用方（板级工程）以 const 静态数组提供 */
static const diag_board_conf_t *s_board;
static uint32_t                 s_feat_present;
static uint32_t                 s_feat_absent;

/* ---- 端口校验 ----
 *
 * 检查移植层是否提供了库运行所必需的能力，以及 RAM/ROM 诊断区间是否合法。
 * 为什么要在这里严格拒绝：
 *   - now_us 是时间窗核算和功能诊断时基比对的唯一时间来源，缺失会导致调度器无法
 *     判断是否超窗，必须在入口就拒绝；
 *   - crit_enter/crit_exit 用来包住指令诊断和 RAM“备份-改写-恢复”过程，缺失会让
 *     中断插进来读到被改写的内存或破坏寄存器上下文；
 *   - RAM/ROM 区间必须非空、按 8 字节对齐且至少能容纳一个 RAM 分片（1024 字节上限
 *     内的默认分片 512 字节），否则 RAM 扫描会越过工作区误伤业务数据。
 * 注意：delay_us 与 log 是可选回调，这里不强制；缺失 delay_us 时功能级诊断
 * 会在 ready() 阶段自行禁用，缺失 log 时库内日志静默丢弃。
 */
static int port_check(const diag_port_t *port)
{
    if ((port == NULL) || (port->now_us == NULL) || (port->crit_enter == NULL) || (port->crit_exit == NULL))
    {
        return ERR_DIAG_PARAM;
    }
    if ((port->ram_base == 0) || (port->ram_len < RAM_DIAG_MAX_SLICE) || (port->rom_base == 0) ||
        (port->rom_len == 0))
    {
        return ERR_DIAG_PARAM;
    }
    /* 诊断单元为 8 字节，工作区长度必须对齐 */
    if (((port->ram_len % 8) != 0) || ((port->rom_len % 8) != 0))
    {
        return ERR_DIAG_PARAM;
    }
    return 0;
}

/* ---- 运行参数缺省填充与校验 ----
 *
 * 规则说明（面向不熟悉配置的读者）：
 *   - window_us：单次 diag_run_step() 允许占用的最长时间。填 0 时使用默认 1000us，
 *     这个值应小于主控周期扣除业务任务后的空闲余量，否则会挤占业务；
 *   - ram_bytes_per_slice：RAM 每片扫描字节数。必须是 8 的倍数且不超过 1024 字节
 *     （内部备份缓冲区大小），填 0 或超限时回退默认 512 字节，避免一次备份溢出；
 *   - rom_bytes_per_slice：常量区每片 CRC 字节数，必须 8 字节对齐，填 0 用默认 4096；
 *   - group_mask：本次诊断参与的分组开关，填 0 用 DIAG_GRP_ALL（全开）；
 *   - stop_on_error：上电全诊断是否遇到第一个错误就停止。默认 0，即继续跑完，
 *     方便一次性拿到完整故障清单；只有业务要求“快速失败”时才置 1；
 *   - board 结构带 size 与 version 字段：库按版本判断调用方头文件是否与库一致，
 *     不一致直接报参数错误，避免新库读旧结构体尾部越界。
 * 注意：逐项验证“8 的倍数”必须在填充缺省值之后做，否则填 0 的默认值会被误判。
 */
static int config_check(const diag_config_t *cfg, diag_config_t *out)
{
    (void)memset(out, 0, sizeof(*out));
    out->window_us           = DIAG_DEF_WINDOW_US;
    out->ram_bytes_per_slice = DIAG_DEF_RAM_SLICE_BYTES;
    out->rom_bytes_per_slice = DIAG_DEF_ROM_SLICE_BYTES;
    out->group_mask          = DIAG_GRP_ALL;
    out->stop_on_error       = 0u; /* 上电默认跑完全部项，一次拿到完整故障清单 */
    if (cfg != NULL)
    {
        *out = *cfg;
    }
    if (out->window_us == 0)
    {
        out->window_us = DIAG_DEF_WINDOW_US;
    }
    if ((out->ram_bytes_per_slice == 0) || (out->ram_bytes_per_slice > RAM_DIAG_MAX_SLICE))
    {
        out->ram_bytes_per_slice = DIAG_DEF_RAM_SLICE_BYTES;
    }
    if (out->rom_bytes_per_slice == 0)
    {
        out->rom_bytes_per_slice = DIAG_DEF_ROM_SLICE_BYTES;
    }
    if (out->group_mask == 0)
    {
        out->group_mask = DIAG_GRP_ALL;
    }
    if (((out->ram_bytes_per_slice % 8) != 0) || ((out->rom_bytes_per_slice % 8) != 0))
    {
        return ERR_DIAG_PARAM;
    }
    if (out->board != NULL)
    {
        if ((out->board->version != DIAG_BOARD_CONF_VERSION) || (out->board->size < sizeof(diag_board_conf_t)))
        {
            return ERR_DIAG_PARAM; /* 结构版本不符：调用方与库不是同一套头文件 */
        }
    }
    return 0;
}

/*
 * 装载配置的入口：先校验端口，再校验并补全运行参数，最后绑定板级配置。
 * 任何一步失败都不修改调度器的已装载状态（调用方 diag_init 会直接返回参数错误），
 * 保证“失败不留半套配置”。成功返回 0，out 中为已补全默认值的最终运行参数。
 */
int diag_config_load(const diag_port_t *port, const diag_config_t *cfg, diag_config_t *out)
{
    int err;

    err = port_check(port);
    if (err != 0)
    {
        return err;
    }
    err = config_check(cfg, out);
    if (err != 0)
    {
        return err;
    }
    diag_config_bind_board(out->board);
    return 0;
}

/*
 * 介质诊断（SDIO / eMMC）的前提判断：
 * 需要板级配置对象存在、读写钩子都提供、诊断保留区长度非零。
 * 为什么不要求擦除钩子：本库只对诊断保留区做按块对齐的写-读比对，不擦除介质，
 * 擦除和上电初始化由业务驱动负责；这样可以避免误擦文件系统或引导区。
 */
static int diag_media_conf_ok(const diag_media_conf_t *m)
{
    return (m != NULL) && (m->write != NULL) && (m->read != NULL) && (m->diag_len != 0);
}

/* ---- 板级能力协商 ----
 *
 *   每项能力都要同时满足“板级前提”和“库侧可执行”两类条件，任一不满足就记为缺失（禁用）：
 *     - 板级前提：本文件逐条校验，等价于对硬件设计的要求（见 diag_config.h 第 3 段注释）；
 *       例如 PWM 环回必须有两条不同通道、预计频率、输入时钟和容差；SPI NOR 必须提供
 *       擦/写/读三个钩子和非空诊断区；GMAC 必须提供诊断独占的描述符环和报文缓冲；
 *     - 库侧可执行：所需寄存器在芯片层表里存在、所需钩子齐备。第二类的核对在
 *       diag_sched.c 建片时做（功能项的 ready() 回调），因为要把“寄存器缺失”体现为
 *       时间片不存在，而不是建一堆空转时间片白占主控周期。
 *
 *   结果位图约定：
 *     present = 当前板级配置下条件具备、可以建立功能诊断时间片的能力；
 *     absent  = DIAG_FEAT_ALL 中未被 present 覆盖的能力，即板上缺失或未确认。
 *     board == NULL（未提供板级配置）时两者都置 0，表示“未知”，并非“全部缺失”，
 *     这时调度器不裁剪通道、只跑芯片层通用寄存器诊断，不做功能级诊断。
 */

/*
 * 绑定板级配置并重新计算能力位。
 * 每次调用都会完整覆盖上一次的能力结果，因此换板/重新初始化后不会残留旧板能力。
 * 各功能项的判断条件就是其“硬件设计前提”的可执行表达：
 *   PWM 环回：主从通道号有效且不同、频率/时钟关系合理、容差非零；
 *   SPI NOR：擦/写/读钩子齐全且诊断区长度非零；
 *   DDR ECC：板级明确声明 ECC 颗粒已贴且引导已使能（present=1）；
 *   GMAC 回环：模式非空、描述符环和报文缓冲地址非零、缓冲能容纳两帧最小以太网帧；
 *   UART 通信：至少一个通道填了环回或流量监控模式；
 *   I2C 通信：至少有一个从设备条目；
 *   GPIO 直连：至少有一对直连引脚；
 *   HPET 比对：计数频率和容差非零；
 *   SDIO/eMMC 介质：读写钩子和非空诊断保留区。
 */
void diag_config_bind_board(const diag_board_conf_t *board)
{
    uint32_t f = 0;
    uint32_t i;

    s_board = board;
    if (board == NULL)
    {
        s_feat_present = 0;
        s_feat_absent  = 0; /* 未知，而非缺失 */
        return;
    }

    /* PWM 环回：两通道不同、预计频率与输入时钟已知（频偏判定要以输入时钟折算分频值） */
    if ((board->pwm_loop != NULL) && (board->pwm_loop->master_ch != DIAG_BOARD_NO_CH) &&
        (board->pwm_loop->slave_ch != DIAG_BOARD_NO_CH) &&
        (board->pwm_loop->master_ch != board->pwm_loop->slave_ch) && (board->pwm_loop->freq_hz != 0) &&
        (board->pwm_loop->src_clk_hz > board->pwm_loop->freq_hz) && (board->pwm_loop->tol_ppm != 0))
    {
        f |= DIAG_FEAT_PWM_LOOPBACK;
    }
    if ((board->spi_nor != NULL) && (board->spi_nor->erase != NULL) && (board->spi_nor->write != NULL) &&
        (board->spi_nor->read != NULL) && (board->spi_nor->diag_len != 0))
    {
        f |= DIAG_FEAT_SPI_NOR;
    }
    if ((board->ecc != NULL) && (board->ecc->present != 0))
    {
        f |= DIAG_FEAT_DDR_ECC;
    }
    /* GMAC 内部回环：必须给到诊断独占的描述符环与报文缓冲（DMA 可达、非缓存） */
    if ((board->gmac_comm != NULL) && (board->gmac_comm->mode != DIAG_GMAC_COMM_NONE) &&
        (board->gmac_comm->desc_base != 0) && (board->gmac_comm->buf_base != 0) &&
        (board->gmac_comm->buf_len >= (2u * DIAG_GMAC_FRAME_LEN)))
    {
        f |= DIAG_FEAT_GMAC_COMM;
    }
    /* UART：至少一个通道填了有效模式 */
    for (i = 0; (board->uart_comms != NULL) && (i < board->uart_comm_cnt); i++)
    {
        if (board->uart_comms[ i ].mode != DIAG_UART_COMM_NONE)
        {
            f |= DIAG_FEAT_UART_COMM;
            break;
        }
    }
    if ((board->i2c_slaves != NULL) && (board->i2c_cnt != 0))
    {
        f |= DIAG_FEAT_I2C_COMM;
    }
    if ((board->gpio_pairs != NULL) && (board->gpio_cnt != 0))
    {
        f |= DIAG_FEAT_GPIO_PAIRS;
    }
    /* HPET 比对：频率必须已知，否则无从折算 */
    if ((board->hpet_cmp != NULL) && (board->hpet_cmp->tol_ppm != 0) && (board->hpet_cmp->cnt_hz != 0))
    {
        f |= DIAG_FEAT_HPET_CMP;
    }
    if (diag_media_conf_ok(board->sdio_media))
    {
        f |= DIAG_FEAT_SDIO_RW;
    }
    if (diag_media_conf_ok(board->emmc_media))
    {
        f |= DIAG_FEAT_EMMC_RW;
    }

    s_feat_present = f;
    s_feat_absent  = DIAG_FEAT_ALL & ~f;
}

/* 查询某一项功能能力是否具备。未绑定板级配置时返回 0（视为未知/不具备）。 */
int diag_board_feat(uint32_t bit)
{
    return (s_board != NULL) && ((s_feat_present & bit) != 0);
}

/* 板级协商表里查该外设组的约束（无板级配置或未列出返回 NULL=不裁剪） */
const diag_periph_conf_t *diag_board_periph(const char *group)
{
    uint32_t i;

    if ((s_board == NULL) || (group == NULL) || (s_board->periphs == NULL))
    {
        return NULL;
    }
    for (i = 0; i < s_board->periph_cnt; i++)
    {
        if ((s_board->periphs[ i ].group != NULL) && (strcmp(s_board->periphs[ i ].group, group) == 0))
        {
            return &s_board->periphs[ i ];
        }
    }
    return NULL;
}

const diag_board_conf_t *diag_board(void)
{
    return diag_int_ready() ? s_board : NULL;
}

/*
 * 对外查询能力协商结果。
 * 返回 0 表示查询成功并把 present/absent 写出；指针为空或尚未完成 diag_init
 * 时返回 ERR_DIAG_PARAM，避免调用方拿到未初始化的随机值。
 */
int diag_board_features(uint32_t *present, uint32_t *absent)
{
    if ((present == NULL) || (absent == NULL) || !diag_int_ready())
    {
        return ERR_DIAG_PARAM;
    }
    *present = s_feat_present;
    *absent  = s_feat_absent;
    return 0;
}
