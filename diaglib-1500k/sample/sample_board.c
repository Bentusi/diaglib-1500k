/**************************************************************************************************
 * Filename:   sample_board.c
 * Purpose:    板端接入示例：在 MCI3R_AMC01 上怎么把 diaglib-1500k 用起来。
 *             不参与主机模拟构建（主机侧看 sample_host.c）。
 *
 *             接入点只有三处：
 *               1) main.c  bspInit() 之后、envInit() 之前 —— 调 diag_board_boot()；
 *               2) task.c  tmIdleTaskHook() 里 —— 用 diag_board_cycle() 换掉 diagHardwareCycle()；
 *               3) CMakeLists.txt —— add_subdirectory(diaglib-1500k) 并把 diag1500k 加进
 *                  add_executable/target_link_libraries。
 *
 *             原 diag_class.c 里剩下的 diagFlash()/volDiganostic() 属于"业务外设自检"，
 *             涉及 flash 擦写与电压采集，不在本库范围内，留在应用层。
 *             提醒：diagHardwareCyclePlus(1) 由 env.c 在上电时调用，其中的 flash 擦写
 *             只允许放在上电阶段，不要挪到周期钩子。
 **************************************************************************************************/

#include <stdint.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_port.h"
#include "diaglib/errno_diag.h"

/* 由 port/diag_port_template.c 提供：填入 ram/rom 工作区与四个回调 */
extern const diag_port_t *diag_board_port(void);

/* 工程既有配置：主控周期（us），用于给窗口时间窗定标 */
extern uint16_t cfgMpuPeriod(void); /* cfg_class.h，单位 ms */

/* 故障上报：沿用工程既有接口，避免诊断库直接依赖 error_class.h */
extern void errStopHandleInit(uint32_t err);
extern void infoSetDiagError(int err);

/*
 * 依据调试记录的周期耗时实测：15ms 周期里接收任务约 0.67ms、
 * 用户算法约 0.95ms、热备约 1.3ms、发送约 9ms，合计已接近 12ms。
 * 因此单窗口取"周期的 5%"这个量级，而不是像旧实现那样把整串诊断塞进一步。
 * 上板后用 diag_run_status().max_span_us 与各片 max_us 复核，宁可偏小。
 */
#define DIAG_RUN_WINDOW_PCT (5u)
#define DIAG_SLICE_RAM_BYTES (512u)
#define DIAG_SLICE_ROM_BYTES (4096u)

static diag_config_t s_cfg;

/* 上电初始化，运行全部诊断 */
int diag_board_boot(void)
{
    diag_run_stat_t st;
    uint32_t        period_us;
    int             err;

    period_us = (uint32_t)cfgMpuPeriod() * 1000u; /* 15ms -> 15000us */

    s_cfg.window_us           = (period_us * DIAG_RUN_WINDOW_PCT) / 100u; /* 15000 -> 750us */
    s_cfg.ram_bytes_per_slice = DIAG_SLICE_RAM_BYTES;
    s_cfg.rom_bytes_per_slice = DIAG_SLICE_ROM_BYTES;
    s_cfg.group_mask          = DIAG_GRP_ALL;
    s_cfg.stop_on_error       = 0u; /* 上电跑完全部项，一次拿到完整故障清单 */

    err = diag_init(diag_board_port(), &s_cfg);
    if (err != 0)
    {
        /* 端口/配置错误属于集成问题，必须停机排查，不能带着未定义的诊断范围运行 */
        errStopHandleInit((uint32_t)err);
        return err;
    }

    err = diag_boot_diag();
    if (err != 0)
    {
        errStopHandleInit((uint32_t)err);
        return err;
    }

    diag_run_status(&st);
    (void)st; /* 可在维护模式打印 st.boot_span_us，作为上电耗时基线留档 */
    return 0;
}

/*
 * 运行期分步诊断：在每个主控周期的空闲钩子里调用一次。
 */
void diag_board_cycle(void)
{
    static uint32_t s_rounds_last = 0;
    diag_run_stat_t st;
    int             err;

    err = diag_run_step();
    if (err != 0)
    {
        /* 运行阶段检出故障：置信息位由平台错误处理分级，不直接停机 */
        infoSetDiagError(err);
    }

    diag_run_status(&st);
    if (st.overrun != 0)
    {
        /* 时间窗被突破说明某片的实测耗时超过窗口，需要把该片再拆细或降频 */
        infoSetDiagError(ERR_DIAG_BUDGET);
    }
    if (diag_write_blocked_count() != 0)
    {
        /* 有诊断项试图在运行阶段写外设：这是表配置错误，需要修表而不是放行 */
        infoSetDiagError(ERR_DIAG_WRITE_BLOCKED);
    }
    if (st.rounds != s_rounds_last)
    {
        s_rounds_last = st.rounds;
        /* 每轮结束可把"故障覆盖周期"上报给维护数据：rounds * 单轮时间 */
    }
}


/* 维护任务导出：逐项输出时间片规划与累计结果 */
void diag_board_dump(void)
{
    const diag_item_info_t *tbl;
    diag_item_stat_t        item;
    diag_run_stat_t         st;
    uint32_t                n = 0, i;

    tbl = diag_item_table(&n);
    diag_run_status(&st);

    extern void printk(const char *fmt, ...);
    printk("diag: window=%uus rounds=%u slices=%u max_span=%uL overrun=%uL blocked=%uL\r\n", s_cfg.window_us,
           st.rounds, st.slice_total, (unsigned int)st.max_span_us, (unsigned int)st.overrun,
           (unsigned int)diag_write_blocked_count());

    for (i = 0; i < n; i++)
    {
        if (!tbl[ i ].in_run)
        {
            continue; /* 只列运行期真正参与的片，避免被无效项刷屏 */
        }
        if (diag_item_stat_at(i, &item) == 0)
        {
            printk("  %-18s runs=%u err=%u last=%d max=%uL us est=%uus\r\n", item.name, item.runs, item.errors,
                   item.last_err, (unsigned int)item.max_us, tbl[ i ].est_us);
        }
    }
}
