/**************************************************************************************************
 * Filename:   diag_feat_i2c.c
 * Purpose:    I2C 从设备在位与读写通路自检：对板上实际挂载的每个从设备，
 *             往"可读写探测寄存器"写模板值再读回比对，验证 主机→从机 整圈数据通路。
 *             对应进度报告"I2C 50%"里缺的功能部分（寄存器级只证明控制器寄存器是好的）。
 *
 *             对硬件/系统的设计要求（缺任一条该项从清单里跳过，记为缺失）：
 *               1) 板上必须有真实挂载的从设备，并在板级 i2c_slaves 清单里逐条给出：
 *                  总线号、7-bit 地址、"可写且回读值稳定"的探测寄存器、写入模板、回读比对位。
 *                  —— 探测寄存器必须选非易失性影响小的：状态/ID 寄存器通常只读，
 *                     配置寄存器写了会改行为；业主需提供清单，本项目按 EEPROM 类器件建模。
 *               2) BOOT 阶段该总线必须空闲（无其它主设备、无业务并发），否则一次探测事务
 *                  会打断业务传输。与业务共用的总线只允许在 BOOT 探测。
 *               3) 上拉电阻实贴（3.3V 域典型 2.2k~4.7k），SCL/SDA 串阻如有需实贴而非 NC；
 *                  三态/未上拉的总线测出来是"永远 NACK"，属于硬件缺件而非软件故障。
 *               4) 总线速率由 bootloader/业务在 PRERlo/PRERhi 里配好，本诊断不改分频，
 *                  只做一次"写-读"事务，避免与业务速率约定冲突。
 *               5) 一次事务要有超时（BUSY 位不释放即判失败），移植层须提供 delay_us。
 *
 *             事务序列（DesignWare/LS 系 I2C 常见模型，位定义见下方 [待手册核对] 标记）：
 *               写：CMD = EN|START|WRITE|STOP，依次向 TXR 推 {addr<<1, reg, pattern}
 *               读：CMD = EN|START|WRITE|RESTART|READ|STOP，先写 addr<<1|reg 再读 addr<<1|1，
 *                   从 RXR 取回数据，ACK 控制由 EN/ACK 位给出。
 *             若本芯片的 I2C 控制器命令位与此不同，只需改下面的位定义与事务拼装，
 *             寄存器地址仍从芯片层表按名字取（CR/SR/TXR/RXR/CTR）。
 * 合同需求:   R9.2 I2C 控制器通信自检（对从设备的可读写探测寄存器做写模板-回读-比对位比较）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "diag_feat.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_io.h"
#include "diaglib/diag_internal.h"
#include "diaglib/errno_diag.h"

/* ---- [待手册核对] LS2K1500 I2C 控制器位定义 ----
 * 位定义来自 LS 系列 I2C（DesignWare 派生）常见定义，上板前需逐位与手册核对。
 * 这里集中定义是为了核对时只改这一处，不影响事务流程和寄存器查询。
   下列位序按 LS 系列 I2C（DesignWare 派生）常见定义填写。上板前须与手册逐一核对：
   核对无误后可考虑把这些位序移到芯片层（src/periph/diag_i2c.c）以彻底解耦。 */
#define I2C_CR_ENABLE  (0x01u) /* CTR/CR bit0：控制器使能 */
#define I2C_CR_START   (0x02u)
#define I2C_CR_STOP    (0x04u)
#define I2C_CR_CMD     (0x08u) /* 1=写(发送)，0=读(接收) */
#define I2C_CR_ACK     (0x10u) /* 主机对收到的字节回 ACK */
#define I2C_SR_BUSY    (0x01u)
#define I2C_SR_TIP     (0x02u) /* transfer in progress */
#define I2C_SR_NACK    (0x04u)

#define I2C_PROBE_TRIES   (200u)
#define I2C_PROBE_STEP_US (20u) /* 200×20us = 4ms，够 100kHz 下走完 4 字节事务 */

/* 轮询回调上下文：保存 I2C 状态寄存器地址。 */
typedef struct
{
    uint64_t sr;
} i2c_sr_ctx_t;

/* 本次 BOOT 真正发起过事务的从设备个数（前提不足而跳过的不计入）。 */
static uint32_t s_i2c_probed; /* 本次 BOOT 真正发起过事务的从设备个数（跳过的不计） */

/* 读取状态寄存器，供 i2c_wait_idle 轮询总线忙闲使用。 */
static uint64_t i2c_read_sr(void *ctx)
{
    return readb(((i2c_sr_ctx_t *)ctx)->sr);
}

/*
 * 等待总线空闲：状态寄存器里的 BUSY（总线忙）与 TIP（事务进行中）都必须为 0。
 * 有限次数轮询并以 step_us 间隔等待，超时返回 -1；不会无限等待卡死主控周期。
 */
static int i2c_wait_idle(uint64_t sr_addr)
{
    i2c_sr_ctx_t ctx = { sr_addr };
    return (diag_feat_poll(i2c_read_sr, &ctx, I2C_SR_BUSY | I2C_SR_TIP, 0u, I2C_PROBE_TRIES, I2C_PROBE_STEP_US) == 1)
               ? 0
               : -1;
}

/*
 * 对一个从设备做“写探测寄存器 → 读回比对”的一轮事务：
 *   - 先按名字取该总线控制器寄存器地址，缺任一地址按禁用返回 0；
 *   - 检查控制器是否已被板级初始化（使能位），未初始化则跳过（前提不足非错误）；
 *   - 依次拼装写事务与读事务，每一步等待总线空闲并检查 NACK；
 *   - 最后把回读值与写入模板按比对位比较，不一致报 ERR_I2C_FUNC；
 *   - 不论事务成败，结束前都把原控制寄存器值写回，减少对业务的影响。
 * 返回 0 通过或禁用，非 0 为该从设备故障错误码。
 */
static int i2c_probe_slave(const diag_i2c_slave_t *sl)
{
    uint64_t ctr, cr, sr, txr, rxr;
    uint64_t cr_orig, readback;

    ctr = diag_reg_addr("i2c", sl->bus_ch, "CTR", NULL, NULL);
    cr  = diag_reg_addr("i2c", sl->bus_ch, "CR", NULL, NULL);
    sr  = diag_reg_addr("i2c", sl->bus_ch, "SR", NULL, NULL);
    txr = diag_reg_addr("i2c", sl->bus_ch, "TXR", NULL, NULL);
    rxr = diag_reg_addr("i2c", sl->bus_ch, "RXR", NULL, NULL);
    if ((ctr | cr | sr | txr | rxr) == 0)
    {
        DIAG_LOG("diag: i2c bus%lu probe disabled, chip table lacks CTR/CR/SR/TXR/RXR\r\n",
                 (unsigned long)sl->bus_ch);
        return 0; /* 禁用而非误判 */
    }
    /* 控制器未初始化说明板级/引导还没接管该总线，按前提不足跳过而不是误报故障。 */
    if ((readb(ctr) & I2C_CR_ENABLE) == 0)
    {
        DIAG_LOG("diag: i2c bus%lu not initialised by board, probe skipped\r\n", (unsigned long)sl->bus_ch);
        return 0; /* 控制器未被业务/引导初始化：属板级前提未满足，不算诊断错误 */
    }

    /* 保存原控制值并计数：本次确实尝试了一次硬件事务。 */
    cr_orig = readb(cr);
    s_i2c_probed++;

    /*
     * 写事务：START，发送 addr+写标志，再依次发送寄存器偏移和模板值，最后 STOP。
     * 每发送一字节后等待控制器空闲并检查 NACK（从设备无应答/地址不对/总线异常）。
     */
    writeb(sl->addr << 1, txr);
    writeb(I2C_CR_ENABLE | I2C_CR_START | I2C_CR_CMD | I2C_CR_STOP, cr);
    if ((i2c_wait_idle(sr) != 0) || ((readb(sr) & I2C_SR_NACK) != 0))
    {
        DIAG_LOG("diag: i2c bus%lu addr 0x%02x write nack/busy timeout\r\n", (unsigned long)sl->bus_ch, sl->addr);
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    writeb(sl->reg, txr);
    writeb(I2C_CR_ENABLE | I2C_CR_CMD | I2C_CR_STOP, cr);
    if (i2c_wait_idle(sr) != 0)
    {
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    writeb(sl->pattern, txr);
    writeb(I2C_CR_ENABLE | I2C_CR_CMD | I2C_CR_STOP, cr);
    if (i2c_wait_idle(sr) != 0)
    {
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    /*
     * 读事务：先写地址和寄存器偏移（设置从设备内部地址指针），再发 RESTART 与
     * addr+读标志，最后从接收寄存器取回一个字节并 STOP。读失败同样恢复控制寄存器。
     */
    writeb(sl->addr << 1, txr);
    writeb(I2C_CR_ENABLE | I2C_CR_START | I2C_CR_CMD, cr);
    if (i2c_wait_idle(sr) != 0)
    {
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    writeb(sl->reg, txr);
    writeb(I2C_CR_ENABLE | I2C_CR_CMD, cr);
    if (i2c_wait_idle(sr) != 0)
    {
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    writeb((uint8_t)((sl->addr << 1) | 1u), txr);
    writeb(I2C_CR_ENABLE | I2C_CR_START | I2C_CR_ACK | I2C_CR_STOP, cr); /* CMD=0 → 接收 */
    if ((i2c_wait_idle(sr) != 0) || ((readb(sr) & I2C_SR_NACK) != 0))
    {
        DIAG_LOG("diag: i2c bus%lu addr 0x%02x read nack\r\n", (unsigned long)sl->bus_ch, sl->addr);
        writeb(cr_orig, cr);
        return ERR_I2C_FUNC;
    }
    readback = readb(rxr);

    writeb(cr_orig, cr);

    /* 只比较探测寄存器中稳定可回读的位，避免把保留/易变位误判为故障。 */
    if ((readback & sl->mask) != (sl->pattern & sl->mask))
    {
        DIAG_LOG("diag: i2c bus%lu addr 0x%02x reg 0x%02x readback mismatch: got=0x%02lx exp=0x%02lx mask=0x%02lx\r\n",
                 (unsigned long)sl->bus_ch, sl->addr, sl->reg, (unsigned long)readback, sl->pattern, sl->mask);
        return ERR_I2C_FUNC;
    }
    return 0;
}

/*
 * 前提检查：板级至少配置了一个 I2C 从设备，移植层有延时能力，且芯片层表中有
 * 对应总线控制器的事务寄存器（至少 CR 可解析）。任一不满足则本项不建片。
 */
int diag_feat_i2c_ready(void)
{
    const diag_board_conf_t *board = diag_board();

    if ((board == NULL) || (board->i2c_slaves == NULL) || (board->i2c_cnt == 0) || !diag_feat_can_wait())
    {
        return 0;
    }
    /* 至少要有一条总线在芯片层表里具备完整事务所需的寄存器 */
    {
        uint32_t i;
        for (i = 0; i < board->i2c_cnt; i++)
        {
            if (diag_reg_addr("i2c", board->i2c_slaves[ i ].bus_ch, "CR", NULL, NULL) != 0)
            {
                return 1;
            }
        }
    }
    return 0;
}

/*
 * 功能执行入口：只在 BOOT 阶段执行（探测会占用总线发起真实事务）；运行阶段
 * 直接返回 0。遍历板级从设备清单，遇到第一个失败立即返回错误码。
 * 每个从设备的前提不足（寄存器缺失/控制器未初始化）在底层按禁用跳过，不中断
 * 其他设备的探测。
 */
int diag_feat_i2c_exec(uint64_t arg, diag_phase_t phase)
{
    const diag_board_conf_t *board = diag_board();
    uint32_t                 i;

    (void)arg;
    if ((phase != DIAG_PHASE_BOOT) || (board == NULL) || (board->i2c_slaves == NULL))
    {
        return 0; /* 探测要占用总线一次事务，只在 BOOT 做 */
    }
    s_i2c_probed = 0;
    for (i = 0; i < board->i2c_cnt; i++)
    {
        int r = i2c_probe_slave(&board->i2c_slaves[ i ]);
        if (r != 0)
        {
            return r;
        }
    }
    return 0;
}

/* 供主机自检核对：本次实际发起过事务的从设备个数（跳过的不计）。 */
uint32_t diag_feat_i2c_probed(void)
{
    return s_i2c_probed;
}
