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
 *            事务阶段说明（初学者按这个顺序理解）：
 *              1) 诊断先向 TXR 写从机地址字节（高 7 位为地址、最低位是读写方向），
 *                 再写 CR 的 START 位发起起始条件；
 *              2) 模型收到 START 后期待地址，然后根据命令方向区分写事务或读事务；
 *              3) 写事务的第一个数据字节作为 EEPROM 内部寄存器指针，之后的数据写入
 *                 mem[指针] 并自动递增指针；读事务在寻址成功后立即取当前指针字节返回；
 *              4) 任何阶段寻址失败都会置 SR.NACK，诊断据此判断从机不存在或不应答；
 *              5) 模型把整个事务当作“同步完成”，所以 SR.BUSY/TIP 恒为 0，只保留 NACK 位。
 *
 *            为什么 TXR/RXR 和 CR/SR 要挂读写两个不同回调：
 *            芯片手册把发送/接收缓冲复用在同一个偏移，把命令/状态复用在另一个偏移，
 *            硬件靠“写操作 vs 读操作”区分方向。模拟器只能通过为一对地址分别设置
 *            读回调和写回调来复现这种“同名不同义”的寄存器，否则写命令会覆盖状态值。
 *
 *            诊断与模型的交互顺序（写操作）：
 *              写 CTR（预先由 attach 设好）-> 写 TXR 压入地址字节 -> 写 CR 启动 ->
 *              写 TXR 压入寄存器指针 -> 写 CR 继续 -> 读 SR 看是否 NACK -> 读 RXR。
 *            每次写 CR 都会把当前 TX 缓冲里累积的字节一次性处理掉，所以诊断可以
 *            把地址、指针和数据分多次写入，也可以在最后一次写入时一起处理。
 *
 *            模型限制：
 *              - 不模拟时钟拉伸、仲裁、上拉电平和多主机冲突；
 *              - 总线忙/传输中状态位恒为 0，适用于同步完成的简化模型；
 *              - 每个从设备只有 256 字节，寄存器指针按 8 位自动回绕。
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

/*
 * 模型规模常量：
 *   - 最多模拟 4 条总线，每条总线最多带 8 个从设备；
 *   - 每个从设备内部用 256 字节数组模拟 EEPROM 或寄存器文件；
 *   - FIFO 深度取 8，一次诊断事务最多携带 8 个字节（地址+寄存器指针+若干数据），
 *     超出部分被丢弃，模拟硬件发送缓冲容量有限时写满为止。
 */
#define SIM_I2C_MAX_BUS   (4u)
#define SIM_I2C_MAX_SLAVE (8u)
#define SIM_I2C_FIFO      (8u)

/*
 * 控制器位定义：已按《龙芯2K1500处理器用户手册 V1.0》§16.4.3/16.4.6/16.4.7 核对，
 * 与功能层（src/feat/diag_feat_i2c.c）保持一致。CR 的“写指令”位与 SR 的“读状态”位
 * 共用同一偏移（0x04），含义完全不同：
 *   CR：bit7=STA(START)、bit6=STO(STOP)、bit5=RD、bit4=WR、bit3=ACK(1=结束不回应答)、bit0=IACK；
 *   SR：bit7=RxACK(1=没收到应答)、bit6=Busy、bit5=AL、bit1=TIP；
 *   CTR：bit7=EN 模块工作使能。
 */
#define SIM_I2C_CTR_EN (0x80u) /* CTR bit7：模块工作使能 */
#define SIM_I2C_STA    (0x80u) /* CR bit7：产生 START */
#define SIM_I2C_STO    (0x40u) /* CR bit6：产生 STOP */
#define SIM_I2C_RD     (0x20u) /* CR bit5：读方向 */
#define SIM_I2C_WR     (0x10u) /* CR bit4：写方向 */
#define SIM_I2C_RXACK  (0x80u) /* SR bit7：1=没收到从机应答（NACK） */
#define SIM_I2C_BUSY   (0x40u) /* SR bit6：总线忙 */
#define SIM_I2C_TIP    (0x02u) /* SR bit1：传输进行中 */

/*
 * 解析器状态：收到起始条件后先期待从机地址，然后期待 EEPROM 寄存器指针，
 * 之后才是数据阶段。用显式状态机而不是靠字节计数，是为了支持“读事务只发地址
 * 不发寄存器指针”这种常见写法，也便于在 NACK 时立即停止后续处理。
 */
#define SIM_I2C_EXP_ADDR (0u)
#define SIM_I2C_EXP_REG  (1u)
#define SIM_I2C_EXP_DATA (2u)

/*
 * 模拟从设备：bus/addr 来自板级配置（7 位从机地址）；mem 模拟其内部存储；
 * reg 是读写共享的“当前寄存器指针”，每次访问后自动加 1，模拟 EEPROM 连续读。
 */
typedef struct
{
    uint8_t bus;
    uint8_t addr;
    uint8_t mem[ 256 ];
    uint8_t reg; /* 当前寄存器指针 */
    uint8_t used;
} sim_i2c_slave_t;

/*
 * 单条总线的运行状态：
 *   - tx 暂存诊断写入发送缓冲的字节，写 CR 时一次性处理；
 *   - rx/rx_i 保存读回来的字节，诊断逐次读 RXR 时依次取出；
 *   - sr 只保存需要反馈给软件的 NACK 位（BUSY/TIP 恒 0）；
 *   - expect 记录事务解析阶段，cur 指向本次寻址到的从设备（-1 表示无）。
 * 之所以用 8 字节小数组做 FIFO，是因为诊断事务很短，且能模拟发送缓冲满时丢弃。
 */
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

/* 按“总线号 + 7 位从机地址”查找板级登记过的模拟从设备，找不到返回 -1。 */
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

/*
 * 从设备应答一个字节：
 *   - 读方向：从 mem[reg] 取数，若打开 CORRUPT 故障则按位取反，放入 rx 缓冲区
 *     并递增寄存器指针（模拟连续地址读）；
 *   - 写方向：若当前处于“期待寄存器指针”阶段，则写入 reg 并切到数据阶段；
 *     否则把数据写入 mem[reg] 并递增指针。
 * 这就是 EEPROM 常见的“先写地址指针、再读写连续数据”协议，诊断正是按此流程测试。
 */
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

/*
 * 执行一次主机命令（写 CR 触发）：
 *   1) 清除上次 NACK 状态；若命令含 START，则重置解析状态和接收计数；
 *   2) 依次处理 tx 缓冲区中的字节：先解析地址字节（最低位表示读/写方向），
 *      查不到从设备或故障注入 NAK 时置 NACK 并中止；
 *   3) 找到从设备后按方向调用 touch 处理后续字节：写方向先设寄存器指针再写数据，
 *      读方向第一个字节立即产生；
 *   4) 处理完清空 tx_n，等待下一次事务。
 */
/* 读方向处理细节：寻址成功后立刻调用一次 touch 产生第一个字节，
   之后 tx 里每多一个字节（通常没有）都继续产生读字节；写方向则把地址后的
   第一个字节当作寄存器指针，后续字节才写入数据区。 */
static void sim_i2c_run(sim_i2c_bus_t *b, uint8_t cmd)
{
    uint8_t i;
    int     is_write = ((cmd & SIM_I2C_WR) != 0) ? 1 : 0;

    b->sr &= (uint8_t)~SIM_I2C_RXACK;
    if ((cmd & SIM_I2C_STA) != 0)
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
                b->sr |= SIM_I2C_RXACK; /* 没有这颗从设备，或注入不应答 */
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

/* 读 RXR：从接收缓冲区按序取一个字节；缓冲区空时返回 0，模拟总线无数据。 */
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

/* 写 TXR：把待发送字节压入发送缓冲；缓冲满后丢弃后续字节（与硬件发送 FIFO 满一致）。 */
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

/*
 * 读 SR：返回状态位 BUSY/TIP/NACK。模型事务是同步完成的，因此 BUSY/TIP 恒 0，
 * 诊断轮询“是否忙”会立刻通过；NACK 位保留到下一次写 CR 时清零，供诊断判断从机应答。
 */
static uint64_t sim_i2c_read_sr(uint64_t addr, uint32_t width, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    /* 模型把事务当作同步完成：BUSY/TIP 恒为 0，只反映 NACK */
    return b->sr & (uint64_t)(SIM_I2C_BUSY | SIM_I2C_TIP | SIM_I2C_RXACK);
}

/* 写 CR：把命令字交给事务状态机执行；命令中的 START/STOP/CMD 位决定事务方向与边界。 */
static void sim_i2c_write_cr(uint64_t addr, uint32_t width, uint64_t val, void *ctx)
{
    sim_i2c_bus_t *b = (sim_i2c_bus_t *)ctx;

    (void)addr;
    (void)width;
    sim_i2c_run(b, (uint8_t)val);
}

/*
 * 按板级配置挂载 I2C 模型：
 *   - 先登记所有 i2c_slaves（总线、地址），EEPROM 内容初始化为 0；
 *   - 再为每个实际用到的总线查找 TXR/CR/CTR 寄存器地址，建立总线状态；
 *   - 强制把 CTR 写成芯片表基准值（含使能位），表示“引导程序已初始化该总线”，
 *     这样功能诊断的“控制器是否使能”前提与寄存器诊断看到同一个值；
 *   - 最后给 TXR 和 CR 挂读写回调，分别模拟数据/命令复用和状态/控制复用。
 * 未配置的从设备或找不到寄存器的总线不挂模型，功能诊断会按缺失自动禁用。
 */
/* 挂载时先查 CTR 使能位是否在表内：
   若找不到 CTR 表项则回退到默认使能值；找到则直接采用表里的默认值，
   这样“控制器已初始化”这一板级前提与寄存器级诊断看到同一份数据。 */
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
        /* 板级前提：该总线已被引导/业务初始化。按芯片表 CTR 的基准值刷（该基准本身就把
           使能位算在内），这样寄存器级的复位值比对和功能级的"已初始化"判定看的是同一个值。 */
        {
            const reg_t *ctr_reg = diag_reg_lookup("i2c", "CTR");
            uint64_t     ctr_val = (ctr_reg != NULL) ? ctr_reg->defaultv : SIM_I2C_CTR_EN;

            diag_sim_force(ctr, ctr_val);
        }
        diag_sim_attach(data, sim_i2c_read_data, sim_i2c_write_data, &g_i2c[ i ]);
        diag_sim_attach(cmd, sim_i2c_read_sr, sim_i2c_write_cr, &g_i2c[ i ]);
    }
}

/* 复位所有总线状态和从设备存储：每个测试用例开始前调用，避免上一轮写入残留。 */
void sim_i2c_reset(void)
{
    memset(g_i2c, 0, sizeof(g_i2c));
    memset(g_slaves, 0, sizeof(g_slaves));
    g_slave_cnt = 0;
}
