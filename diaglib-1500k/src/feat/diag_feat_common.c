/**************************************************************************************************
 * Filename:   diag_feat_common.c
 * Purpose:    功能级诊断的注册表。一行一项，字段顺序即 diag_feat_t。
 *             顺序 = 上电阶段的执行顺序，也是运行阶段一轮内的推进顺序；
 *             排在寄存器级各项之后（先证明控制器本身是好的，再跑一圈数据）。
 *
 *             est_us 说明：含门控等待的项（PWM 环回、介质擦写）标称值就是等待时间，
 *             上电阶段不受时间窗约束，但运行阶段绝不能排进去，故 run_ok=0。
 * 合同需求:   功能级需求索引：R1.1/R1.2（PWM 环回）、R4.1/R4.2/R7.2/R7.3（SPI NOR）、R5.2（DDR ECC）、R6.2（GMAC）、R8.2/R8.3（UART）、R9.2（I2C）、R10.2（HPET）、R11.2（GPIO 直连）、R12.2（SDIO/eMMC）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"

static const diag_feat_t g_feats[] = {
    { "feat_pwm_loop",  DIAG_FEAT_PWM_LOOPBACK, DIAG_GRP_COMM,  DIAG_SL_DEV_WR,   0u, 1100u,
        diag_feat_pwm_ready,   diag_feat_pwm_exec,    NULL },
    { "feat_uart_comm", DIAG_FEAT_UART_COMM,    DIAG_GRP_COMM,  DIAG_SL_DEV_WR,   1u, 200u,
        diag_feat_uart_ready,  diag_feat_uart_exec,   diag_feat_uart_reset },
    { "feat_i2c_probe", DIAG_FEAT_I2C_COMM,     DIAG_GRP_COMM,  DIAG_SL_DEV_WR,   0u, 400u,
        diag_feat_i2c_ready,   diag_feat_i2c_exec,    NULL },
    { "feat_gmac_loop", DIAG_FEAT_GMAC_COMM,    DIAG_GRP_COMM,  DIAG_SL_DEV_WR,   0u, 600u,
        diag_feat_gmac_ready,  diag_feat_gmac_exec,   NULL },
    { "feat_gpio_pair", DIAG_FEAT_GPIO_PAIRS,   DIAG_GRP_COMM,  DIAG_SL_DEV_WR,   0u, 200u,
        diag_feat_gpio_ready,  diag_feat_gpio_exec,   NULL },
    { "feat_spi_nor",   DIAG_FEAT_SPI_NOR,      DIAG_GRP_MEDIA, DIAG_SL_DEV_WR,   0u, 3000u,
        diag_feat_spim_ready,  diag_feat_spim_exec,   NULL },
    { "feat_sdio_rw",   DIAG_FEAT_SDIO_RW,      DIAG_GRP_MEDIA, DIAG_SL_DEV_WR,   0u, 3000u,
        diag_feat_sdio_ready,  diag_feat_sdio_exec,   NULL },
    { "feat_emmc_rw",   DIAG_FEAT_EMMC_RW,      DIAG_GRP_MEDIA, DIAG_SL_DEV_WR,   0u, 3000u,
        diag_feat_emmc_ready,  diag_feat_emmc_exec,   NULL },
    { "feat_hpet_cmp",  DIAG_FEAT_HPET_CMP,     DIAG_GRP_TIME,  DIAG_SL_READONLY, 1u, 60u,
        diag_feat_hpet_ready,  diag_feat_hpet_exec,   diag_feat_hpet_reset },
    { "feat_ddr_ecc",   DIAG_FEAT_DDR_ECC,      DIAG_GRP_RAM,   DIAG_SL_READONLY, 1u, 60u,
        diag_feat_ecc_ready,   diag_feat_ecc_exec,    diag_feat_ecc_reset },
};

#define FEAT_COUNT (sizeof(g_feats) / sizeof(g_feats[ 0 ]))

const diag_feat_t *diag_feat_list(uint32_t *count)
{
    if (count != NULL)
    {
        *count = FEAT_COUNT;
    }
    return g_feats;
}
