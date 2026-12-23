/**************************************************************************************************
 * Filename:   diag_feat_common.c
 * Purpose:    功能级诊断的注册表。一行一项，字段顺序即 diag_feat_t。
 *             顺序 = 上电阶段的执行顺序，也是运行阶段一轮内的推进顺序；
 *             排在寄存器级各项之后（先证明控制器本身是好的，再跑一圈数据）。
 *
 *             est_us 说明：含门控等待的项（PWM 环回、介质擦写）预计值就是等待时间，
 *             上电阶段不受时间窗约束，但运行阶段绝不能排进去，故 run_ok=0。
 *
 * 字段说明（看表时对照）：
 *   name：时间片名字，日志与状态查询用；feat_bit：板级能力协商用的功能位；
 *   grp_bit：所属需求分组（通信/介质/定时/内存），受 group_mask 裁剪；
 *   kind：片类型（本表均为 DEV_WR 或只读，仅用于展示，实际是否写由回调阶段判断）；
 *   run_ok：是否允许在运行阶段周期执行（1=只读或可安全重复，0=会写外设/介质，仅上电执行）；
 *   est_us：预估耗时，供时间窗预算参考；ready/exec/reset：可用性检查、执行、跨次状态复位。
 *
 * 上电顺序的考虑：先跑通信与外设回环（PWM/UART/I2C/GMAC/GPIO），再跑会擦写介质的大项
 * （SPI NOR/SDIO/eMMC），最后做只读的定时精度与 DDR ECC 监测；任一前提不满足的项会
 * 在调度器建表阶段就被跳过（ready()=0），不会占用时间窗也不报错误码。
 * 合同需求:   功能级需求索引：R1.1/R1.2（PWM 环回）、R4.1/R4.2/R7.2/R7.3（SPI NOR）、R5.2（DDR ECC）、R6.2（GMAC）、R8.2/R8.3（UART）、R9.2（I2C）、R10.2（HPET）、R11.2（GPIO 直连）、R12.2（SDIO/eMMC）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"

/*
 * 功能项总表：每行对应一项真实硬件功能诊断。
 * 只读且可在运行期重复执行的项目（UART 流量监控、HPET 比对、DDR ECC 监测）标 run_ok=1；
 * 会改变引脚/总线/寄存器或擦写介质的项目标 run_ok=0，绝不出现在运行序列里。
 */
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

/*
 * 返回功能项注册表首地址，count 输出项数（允许 NULL）。
 * 调度器在建表时遍历本表，逐个调用 ready() 做前提检查后决定是否建片。
 */
const diag_feat_t *diag_feat_list(uint32_t *count)
{
    if (count != NULL)
    {
        *count = FEAT_COUNT;
    }
    return g_feats;
}
