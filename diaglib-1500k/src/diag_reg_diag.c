/**************************************************************************************************
 * Filename:   diag_reg_diag.c
 * Purpose:    寄存器级诊断引擎：按描述表对一组寄存器执行初值比对 / 写模板回读 / 只读位校验 /
 *             周期基线比对，并把判定结果归一成该外设的错误码。
 *             引擎不认得任何具体外设——外设的表、基址、入口都在 src/periph/ 下各自的文件里。
 * Phase:      DIAG_PHASE_BOOT 允许模板写（写后必恢复）；DIAG_PHASE_RUN 只做 CYCLE_READ 比对。
 * 合同需求:   R2.1 寄存器复位值自检、R2.2 寄存器读写配置自检、R2.3 运行期周期基线比对（所有 periph 表共用本引擎）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表（含差异说明与主机自检用例）
 **************************************************************************************************/

#include "peripheral_reg.h"
#include "diag_groups.h"
#include "errno_diag.h"
#include "diag_io.h"
#include "diag_internal.h"
#include <stddef.h>

/* ---- 宽度化读写：让 peripheral_diag 不再按位宽展开四份近似代码 ---- */

static uint64_t reg_read_at(uint64_t addr, uint32_t width)
{
    if (width == 8)
        return readq(addr);
    if (width == 4)
        return readl(addr);
    if (width == 2)
        return readw(addr);
    return readb(addr);
}

static void reg_write_at(uint64_t addr, uint32_t width, uint64_t val)
{
    if (width == 8)
        writeq(val, addr);
    else if (width == 4)
        writel(val, addr);
    else if (width == 2)
        writew(val, addr);
    else
        writeb(val, addr);
}

static int width_of_bits(uint32_t bitwidth, uint32_t *width)
{
    switch (bitwidth)
    {
        case 64: *width = 8; return 0;
        case 32: *width = 4; return 0;
        case 16: *width = 2; return 0;
        case 8:  *width = 1; return 0;
        default: return -1;
    }
}

/* ---- 寄存器级诊断 ---- */

/**
 * 按表诊断一组寄存器。
 *
 * 与旧实现的三处行为差异（均为收紧，不改判定口径）：
 *   1) 阶段由入参决定。RUN 阶段仅比对 CYCLE_READ，表里误标的写类位一律忽略；
 *   2) 进入写分支前无条件先保存原值，修掉"表项标了 READ_WRITE 却没标 INIT_VALUE 时，
 *      恢复写入的是未初始化的 value（实为上一个寄存器读到的值）"这一隐患；
 *   3) 读写诊断的两个模板由"都不符才算错"（&&）改为"任一不符即算错"（||），
 *      原写法下只要有一个方向写通就漏判 stuck 故障。
 */
int peripheral_diag(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt, diag_phase_t phase)
{
    reg_t   *reg;
    int      diag = 0;
    uint32_t width;
    uint64_t orig, v1, v2, v3, v4;
    int      rw_en, ro_en;

    for (uint32_t i = 0; i < reg_cnt; i++)
    {
        reg = &reg_set[ i ];

        /* 未与手册核对的表项一律不碰：既不比初值也不写模板，避免拿猜的偏移去戳硬件 */
        if ((reg->need_diag == 0) || IS_UNCONFIRMED(reg))
        {
            continue;
        }

        if (width_of_bits(reg->bitwidth, &width) != 0)
        {
            DIAG_LOG("diag: %s bit width %u invalid\r\n", reg->name, reg->bitwidth);
            diag |= ERR_TYPE_BIT_WIDTH;
            continue;
        }

        if (phase == DIAG_PHASE_RUN)
        {
            /* 运行阶段：唯一允许的项是"与基线比对"，全程只读 */
            if (!NEED_CYCLE_READ_DIAG(reg))
            {
                continue;
            }
            v3 = reg_read_at(base_addr + reg->addr, width);
            if ((v3 & reg->mask) != (reg->value & reg->mask))
            {
                DIAG_LOG("diag: %s cycle read mismatch addr=0x%lx now=0x%lx base=0x%lx mask=0x%lx\r\n", reg->name,
                         base_addr + reg->addr, v3, reg->value, reg->mask);
                diag |= ERR_TYPE_CYCLE_READ;
            }
            continue;
        }

        /* ---- 以下为上电阶段 ---- */

        /* 先保存原值：任何写分支都要能用它恢复 */
        orig = reg_read_at(base_addr + reg->addr, width);

        if (NEED_INIT_VALUE_DIAG(reg) && ((orig & reg->mask) != (reg->defaultv & reg->mask)))
        {
            DIAG_LOG("diag: %s init value mismatch, now=0x%lx exp=0x%lx mask=0x%lx\r\n", reg->name, orig,
                     reg->defaultv, reg->mask);
            diag |= ERR_TYPE_INIT_VALUE;
        }

        /* KEEP_RO 的寄存器即便表里误标写类位也不写，避免把业务配置打歪 */
        rw_en = NEED_READ_WRITE_DIAG(reg) && !IS_KEEP_RO(reg);
        ro_en = NEED_READ_ONLY_DIAG(reg) && !IS_KEEP_RO(reg);

        if (rw_en)
        {
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE0 & reg->mask);
            v1 = reg_read_at(base_addr + reg->addr, width);
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE1 & reg->mask);
            v2 = reg_read_at(base_addr + reg->addr, width);
            if (((v1 & reg->mask) != (DIAG_TEMPLATE0 & reg->mask)) ||
                ((v2 & reg->mask) != (DIAG_TEMPLATE1 & reg->mask)))
            {
                DIAG_LOG("diag: %s read/write failed addr=0x%lx v1=0x%lx exp1=0x%lx v2=0x%lx exp2=0x%lx mask=0x%lx\r\n",
                         reg->name, base_addr + reg->addr, v1, DIAG_TEMPLATE0 & reg->mask, v2, DIAG_TEMPLATE1 & reg->mask,
                         reg->mask);
                diag |= ERR_TYPE_READ_WRITE;
            }
        }

        if (ro_en)
        {
            reg_write_at(base_addr + reg->addr, width, DIAG_TEMPLATE0 & reg->mask);
            v4 = reg_read_at(base_addr + reg->addr, width);
            if ((orig & reg->mask) != (v4 & reg->mask))
            {
                DIAG_LOG("diag: %s read-only violated addr=0x%lx orig=0x%lx after_wr=0x%lx mask=0x%lx\r\n", reg->name,
                         base_addr + reg->addr, orig, v4, reg->mask);
                diag |= ERR_TYPE_READ_WRITE;
            }
        }

        /* 无论上面判定结果如何，都把原值写回去 */
        if (rw_en || ro_en)
        {
            reg_write_at(base_addr + reg->addr, width, orig);
        }
    }

    return diag;
}

/* ---- 周期基线 ---- */

int diag_reg_baseline_capture(uint64_t base_addr, reg_t *reg_set, uint32_t reg_cnt)
{
    reg_t   *reg;
    int      diag = 0;
    uint32_t width;

    for (uint32_t i = 0; i < reg_cnt; i++)
    {
        reg = &reg_set[ i ];
        if (!NEED_CYCLE_READ_DIAG(reg) || IS_UNCONFIRMED(reg))
        {
            continue; /* 非周期比对项不存基线，避免把未初始化值写进表里 */
        }
        if (width_of_bits(reg->bitwidth, &width) != 0)
        {
            diag |= ERR_TYPE_BIT_WIDTH;
            continue;
        }
        reg->value = reg_read_at(base_addr + reg->addr, width);
    }

    return diag;
}

int diag_reg_baseline_capture_all(void)
{
    const diag_reg_group_t *const *grp;
    uint32_t                 n = 0, i;
    uint64_t                 ch, base;
    int                      err = 0;

    grp = diag_reg_groups(&n);
    for (i = 0; i < n; i++)
    {
        for (ch = 0; ch < grp[ i ]->channels; ch++)
        {
            base = grp[ i ]->base(ch);
            if (base == 0)
            {
                continue;
            }
            if (diag_reg_baseline_capture(base, grp[ i ]->regs, grp[ i ]->reg_cnt) != 0)
            {
                err = ERR_BIT_WIDTH;
            }
        }
    }

    return err;
}

/* ---- 错误码归一：各外设文件的 diag_xxx_reg() 入口共用 ---- */

int diag_map_reg_err(int ret, int err_init, int err_wr)
{
    if (ret & ERR_TYPE_INIT_VALUE)
    {
        return err_init;
    }
    if (ret & ERR_TYPE_READ_WRITE)
    {
        return err_wr;
    }
    /* 旧实现完全没有映射 CYCLE_READ 位，周期诊断即使检出基线漂移也上报 0；此处补上 */
    if (ret & ERR_TYPE_CYCLE_READ)
    {
        return err_wr;
    }
    if (ret & ERR_TYPE_BIT_WIDTH)
    {
        return ERR_BIT_WIDTH;
    }
    return 0;
}
