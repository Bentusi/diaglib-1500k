/**************************************************************************************************
 * Filename:   diag_config.c
 * Purpose:    总体配置的实现：端口与运行参数的校验/缺省填充、板级配置的绑定与能力协商。
 *             本文件不认识任何寄存器地址，也不推进时间片——它只回答两件事：
 *               1) 这次 diag_init() 的配置能不能用（不能用就报参数错误，不进入诊断阶段）；
 *               2) 这块板子上哪些诊断能力具备、哪些缺失（缺失=禁用，不算诊断错误）。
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

/* ---- 端口校验 ---- */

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

/* ---- 运行参数缺省填充与校验 ---- */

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

/* 介质诊断前提：控制器钩子齐备且诊断区非空 */
static int diag_media_conf_ok(const diag_media_conf_t *m)
{
    return (m != NULL) && (m->write != NULL) && (m->read != NULL) && (m->diag_len != 0);
}

/* ---- 板级能力协商 ----
 *
 *   每项能力都要同时满足"板级前提"和"库侧可执行"两类条件，任一不满足就记为缺失（禁用）：
 *     - 板级前提：本文件逐条校验，等价于对硬件设计的要求（见 diag_config.h 第 3 段注释）；
 *     - 库侧可执行：所需寄存器在芯片层表里存在、所需钩子齐备。
 *   第二类的核对在 diag_sched.c 建片时做（diag_feat_ready()），因为要把"寄存器缺失"
 *   体现为时间片不存在，而不是一堆空转的时间片。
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

    /* PWM 环回：两通道不同、标称频率与输入时钟已知（频偏判定要以输入时钟折算分频值） */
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
