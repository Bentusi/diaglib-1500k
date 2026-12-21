/**************************************************************************************************
 * Filename:  sim_i2c.c
 * Purpose:   I2C 主控制器 + 从设备 EEPROM 的行为模型（主机模拟）。
 *            把"主机推字节到 TXR、写 CR 发起事务、从 SR 看 ACK/NACK、从 RXR 取回数据"
 *            这条时序按板级从设备清单真实走一遍：写入的数据落到从设备的 256 字节数组里，
 *            回读时按寄存器指针取回，因此功能诊断的"写模板 → 回读比对"有意义。
 *
 *            该芯片的 TXR/RXR 复用同一偏移（0x03）、CR/SR 复用同一偏移（0x04）：
 *            写走 TX/命令、读走 RX/状态，正是本模型按地址挂一对读写回调的原因。
 *
 *            SIM_FAULT_I2C_NAK     → 任何寻址都应答失败（模拟从设备没贴/上拉没贴/地址填错）
 *            SIM_FAULT_I2C_CORRUPT → 应答正常但回读数据被改写（模拟 SDA 串扰/位错）
 *
 *            挂载时把 CTR 的使能位置上，代表"bootloader/业务已把该总线初始化"这一板级前提；
 *            未初始化时功能诊断会自己跳过探测（见 diag_feat_i2c.c 的判定）。
 **************************************************************************************************/

#include <stddef.h>
#include <string.h>

#include "sim_dev.h"
#include "../diag_sim.h"
#include "diaglib/peripheral_reg.h"
#include "diaglib/diag_config.h"

#define SIM_I2C_MAX_BUS   (4u)
#define SIM_I2C_MAX_SLAVE (8u)
#define SIM_I2C_FIFO      (8u)

/* 控制器位定义（与 src/feat/diag_feat_i2c.c 保持一致，[待手册核对]） */
#define SIM_I2C_ENABLE (0x01u)
#define SIM_I2C_START  (0x02u)
#define SIM_I2C_STOP   (0x04u)
#define SIM_I2C_CMD    (0x08u) /* 1=写(发送)，0=读(接收) */
#define SIM_I2C_ACK    (0x10u)
#define SIM_I2C_BUSY   (0x01u)
#define SIM_I2C_TIP    (0x02u)
#define SIM_I2C_NACK   (0x04u)

/* 一次事务里主机的期望阶段 */
#define SIM_I2C_EXP_ADDR (0u)
#define SIM_I2C_EXP_REG  (1u)
#define SIM_I2C_EXP_DATA (2u)

typedef struct
{
    uint8_t bus;
    uint8_t addr;
    uint8_t mem[ 256 ];
    uint8_t reg; /* 当前寄存器指针 */
    uint8_t used;
} sim_i2c_slave_t;

typedef struct
{
    uint64_t a_data; /* TXR 写 / RXR 读 */
    uint64_t a_cmd;  /* CR 写 / SR 读 */
    uint8_t  tx[ SIM_I2C_FIFO ];
    uint8_t  tx_n;
    uint8_t  rx[ SIM_I2C_FIFO ];
    uint8_t  rx_n;
    uint8_t  rx_i;
    uint8_t  sr;
    uint8_t  expect;
    int8_t   cur; /* 本次事务寻址到的从设备索引，-1 = 无 */
} sim_i2c_bus_t;

static sim_i2c_bus_t   g_i2c[ SIM_I2C_MAX_BUS ];
static sim_i2c_slave_t g_slaves[ SIM_I2C_MAX_SLAVE ];
static uint32_t        g_slave_cnt;

static int sim_i2c_find_slave(uint8_t bus, uint8_t addr)
{
    uint32_t i;

    for (i = 0; i < g_slave_cnt; i++)
    {
        if (g_slaves[ i ].used && (g_slaves[ i ].bus == bus) && (g_slaves[ i ].addr == addr))
        {
            return (int)i;
        }
    }
    return -1;
}

/* 从设备应答一个字节：写=落到 mem，读=回填到 rx fifo */
static void sim_i2c_touch(sim_i2c_bus_t *b, sim_i2c_slave_t *sl, uint8_t byte, int is_read)
{
    if (is_read)
    {
        b->rx[ b->rx_n % SIM_I2C_FIFO ] = ((diag_sim_faulted() & SIM_FAULT_I2C_CORRUPT) != 0)
                                              ? (uint8_t)(sl->mem[ sl->reg ] ^ 0xFFu)
                                              : sl->mem[ sl->reg ];
        b->rx_n = (uint8_t)(b->rx_n + 1u);
        b->rx_i = 0;
        sl->reg = (uint8_t)(sl->reg + 1u);
        return;
    }
    if (b->expect == SIM_I2C_EXP_REG)
    {
        sl->reg   = byte;
        b->expect = SIM_I2C_EXP_DATA;
        return;
    }
    sl->mem[ sl->reg ] = byte;
    sl->reg            = (uint8_t)(sl->reg + 1u);
}

static void sim_i2c_run(sim_i2c_bus_t *b, uint8_t cmd)
{
    uint8_t i;
    int     is_write = ((cmd & SIM_I2C_CMD) != 0) ? 1 : 0;

    b->sr &= (uint8_t)~SIM_I2C_NACK;
    if ((cmd & SIM_I2C_START) != 0)
    {
        b->expect = SIM_I2C_EXP_ADDR;
        b->cur    = -1;
        b->rx_n   = 0;
        b->rx_i   = 0;
    }
    for (i = 0; i < b->tx_n; i++)
    {
        uint8_t byte = b->tx[ i ];

        if (b->expect == SIM_I2C_EXP_ADDR)
        {
            uint8_t addr = (uint8_t)(byte >> 1);
            int     idx  = sim_i2c_find_slave((uint8_t)(b - g_i2c), addr);

            b->cur    = (int8_t)idx;
            b->expect = SIM_I2C_EXP_REG;
            if ((idx < 0) || ((diag_sim_faulted() & SIM_FAULT_I2C_NAK) != 0))
            {
                b->sr |= SIM_I2C_NACK; /* 没有这颗从设备，或注入不应答 */
                b->tx_n = 0;
                return;
            }
            if (!is_write)
            {
                sim_i2c_touch(b, &g_slaves[ idx ], 0, 1); /* 读事务：寻址后即取一字节 */
            }
            continue;
        }
        if (b->cur < 0)
        {
            break; /* 没寻到设备，后续字节无意义 */
        }
        if (is_write)
        {
            sim_i2c_touch(b, &g_slaves[ b->cur ], byte, 0);
        }
        else
        {
            sim_i2c_touch(b, &g_slaves[ b->cur ], byte, 1);
        }
    }
    b->tx_n = 0;
}

static uint64_t sim_i2c_read_data(uint64_t addr, uint32_t width, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    if (b->rx_i < b->rx_n)
    {
        uint8_t v = b->rx[ b->rx_i ];
        b->rx_i   = (uint8_t)(b->rx_i + 1u);
        return v;
    }
    return 0;
}

static void sim_i2c_write_data(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    if (b->tx_n < SIM_I2C_FIFO)
    {
        b->tx[ b->tx_n ] = (uint8_t)val;
        b->tx_n          = (uint8_t)(b->tx_n + 1u);
    }
}

static uint64_t sim_i2c_read_sr(uint64_t addr, uint32_t width, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    /* 模型把事务当作同步完成：BUSY/TIP 恒为 0，只反映 NACK */
    return b->sr & (uint64_t)(SIM_I2C_BUSY | SIM_I2C_TIP | SIM_I2C_NACK);
}

static void sim_i2c_write_cr(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    sim_i2c_run(b, (uint8_t)val);
}

void sim_i2c_attach(const diag_board_conf_t *board)
{
    uint32_t i;

    if ((board == NULL) || (board->i2c_slaves == NULL))
    {
        return;
    }
    /* 先按板级清单登记从设备（EEPROM 内容初值 0，等诊断写入模板） */
    g_slave_cnt = 0;
    for (i = 0; i < board->i2c_cnt; i++)
    {
        const diag_i2c_slave_t *sl = &board->i2c_slaves[ i ];
        sim_i2c_slave_t        *m;

        if (g_slave_cnt >= SIM_I2C_MAX_SLAVE)
        {
            break;
        }
        m       = &g_slaves[ g_slave_cnt ];
        m->bus  = sl->bus_ch;
        m->addr = sl->addr;
        m->reg  = 0;
        m->used = 1;
        memset(m->mem, 0, sizeof(m->mem));
        g_slave_cnt++;
    }

    for (i = 0; i < SIM_I2C_MAX_BUS; i++)
    {
        uint64_t ctr, data, cmd;
        uint32_t j;
        int      needed = 0;

        for (j = 0; j < board->i2c_cnt; j++)
        {
            if (board->i2c_slaves[ j ].bus_ch == (uint8_t)i)
            {
                needed = 1;
                break;
            }
        }
        if (!needed)
        {
            continue;
        }
        ctr  = diag_reg_addr("i2c", i, "CTR", NULL, NULL);
        data = diag_reg_addr("i2c", i, "TXR", NULL, NULL);
        cmd  = diag_reg_addr("i2c", i, "CR", NULL, NULL);
        if ((ctr == 0) || (data == 0) || (cmd == 0))
        {
            continue;
        }
        memset(&g_i2c[ i ], 0, sizeof(g_i2c[ i ]));
        g_i2c[ i ].a_data = data;
        g_i2c[ i ].a_cmd  = cmd;
        g_i2c[ i ].cur    = -1;
        /* 板级前提：该总线已被引导/业务初始化。按芯片表 CTR 的基线值刷（该基线本身就把
           使能位算在内），这样寄存器级的复位值比对和功能级的"已初始化"判定看的是同一个值。 */
        {
            const reg_t *ctr_reg = diag_reg_lookup("i2c", "CTR");
            uint64_t     ctr_val = (ctr_reg != NULL) ? ctr_reg->defaultv : SIM_I2C_ENABLE;

            diag_sim_force(ctr, ctr_val);
        }
        diag_sim_attach(data, sim_i2c_read_data, sim_i2c_write_data, &g_i2c[ i ]);
        diag_sim_attach(cmd, sim_i2c_read_sr, sim_i2c_write_cr, &g_i2c[ i ]);
    }
}

void sim_i2c_reset(void)
{
    memset(g_i2c, 0, sizeof(g_i2c));
    memset(g_slaves, 0, sizeof(g_slaves));
    g_slave_cnt = 0;
}
