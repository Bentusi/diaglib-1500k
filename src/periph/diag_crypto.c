/****************************************************************################################**
 * Filename:   diag_crypto.c
 * Purpose:    LS2K1500 加解密引擎寄存器诊断：DES 与 AES 两个功能块，只查寄存器一致性、不发起运算。
 *             本文件自带该外设的寄存器描述表、通道基址换算、寄存器级诊断入口与寄存器组描述符，
 *             换芯片/换外设只需增删本目录下的文件，总体配置与调度器不用动。
 * 合同需求:   R2.1 / R2.2 / R2.3 的芯片寄存器覆盖面扩展（DES/AES 加密单元）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 *
 * 需求对应与硬件约束：
 *   DES/AES 的密钥寄存器和数据寄存器会随业务加解密任务变化，无法建立稳定的运行期
 *   基准，因此两组表都不标 CYCLE_READ：上电阶段做初值/读写自检，运行阶段只做
 *   带 CYCLE_READ 的只读检查（当前表没有此类项，故运行阶段不会访问数据寄存器）。
 *   诊断只检查寄存器一致性和可读写性，不发起任何加解密运算、不重载密钥；
 *   数据寄存器（des_data/aes_data/ctr 等）本身不参与诊断，避免误改业务数据。
 *   DES 与 AES 位于不同 PCI 配置地址，通过各自基址函数区分，互不影响。
 ****************************************************************################################**/

#include "peripheral_reg.h"
#include "diag_io.h"
#include "errno_diag.h"
#include "diag_groups.h"

/* des寄存器描述
 * 不标 CYCLE_READ：密钥与数据寄存器按任务换填，基准无法固定（属 BOOT 阶段写回自检范围）。 */
static reg_t des_reg[] = {
    /* DES 寄存器 */
    {"des_key0_low", 0x01010101, 0x000, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_key0_high", 0x01010101, 0x004, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_key1_low", 0x01010101, 0x008, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_key1_high", 0x01010101, 0x00c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_key2_low", 0x01010101, 0x010, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_key2_high", 0x01010101, 0x014, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"des_data_low", 0x0, 0x018, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"des_data_high", 0x0, 0x01c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"des_command", 0x0, 0x020, 0x00000000ffffff07, 32, INIT_VALUE | KEEP_RO, 0}, /* 命令寄存器：写模板会真实触发 DES 操作，板测回读不符（自清位），改为只读比对 */
};
#define DES_REG_SIZE (sizeof(des_reg) / sizeof(des_reg[ 0 ]))

/* aes寄存器描述（不标 CYCLE_READ 的理由同 des） */
static reg_t aes_reg[] = {
    /* AES 寄存器 */
    {"aes_key0", 0x0, 0x000, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key1", 0x0, 0x004, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key2", 0x0, 0x008, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key3", 0x0, 0x00c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key4", 0x0, 0x010, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key5", 0x0, 0x014, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key6", 0x0, 0x018, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_key7", 0x0, 0x01c, 0x00000000ffffffff, 32, INIT_VALUE | READ_WRITE, 0},
    {"aes_data0", 0x0, 0x020, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"aes_data1", 0x0, 0x024, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"aes_data2", 0x0, 0x028, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"aes_data3", 0x0, 0x02c, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"aes_ctr_init", 0x0, 0x030, 0x00000000ffffffff, 32, NO_NEED_DIAG, 0},
    {"aes_command", 0x0, 0x034, 0x00000000ffffff07, 32, INIT_VALUE | KEEP_RO, 0}, /* 2026-12 板测：模板写触发位自清，回读 0x55555515≠期望——与 des_command 同理，命令寄存器不得写模板，改只读比对 */
};
#define AES_REG_SIZE (sizeof(aes_reg) / sizeof(aes_reg[ 0 ]))

/* DES 功能块基址：PCI 设备号 29、功能号 1，忽略通道号（单实例）。 */
static uint64_t des_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(29, 1);
}

/* AES 功能块基址：PCI 设备号 29、功能号 0。 */
static uint64_t aes_base(uint64_t ch)
{
    (void)ch;
    return PCI_ADDR(29, 0);
}

/**
 * 加解密模块寄存器诊断（DES + AES 两组）。
 * 只诊断寄存器一致性，不发起加解密运算、不重载密钥，因此不干扰业务使用加密引擎。
 */

/*
 * 加解密寄存器诊断入口：先诊断 DES 表，通过后再诊断 AES 表；
 * 任一失败立即返回对应错误码，避免把两个模块的错误混在一起。
 */
int diag_crypto_reg(uint64_t ch, diag_phase_t phase)
{
    int ret;

    ret = diag_map_reg_err(peripheral_diag(des_base(ch), des_reg, DES_REG_SIZE, phase), ERR_DES_REG_INIT_VAL, ERR_DES_REG_WR);
    if (ret != 0)
    {
        return ret;
    }

    return diag_map_reg_err(peripheral_diag(aes_base(ch), aes_reg, AES_REG_SIZE, phase), ERR_AES_REG_INIT_VAL, ERR_AES_REG_WR);
}

/* ---- 寄存器组描述 ---- */

const diag_reg_group_t diag_grp_des = GRP("des", 1, des_base, des_reg, DES_REG_SIZE);
const diag_reg_group_t diag_grp_aes = GRP("aes", 1, aes_base, aes_reg, AES_REG_SIZE);
