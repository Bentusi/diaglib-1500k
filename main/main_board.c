/**************************************************************************************************
 * Filename:   main_board.c
 * Purpose:    诊断库的板端应用主程序（LS2K1500 裸机/主控工程）：上电全范围诊断 + 运行期周期诊断。
 *             本文件给出把 diaglib-1500k 接入业务工程的推荐接法，不依赖主机模拟代码。
 *
 *             两个业务接口（实际工程可直接搬走，不必保留本文件的 main）：
 *               diag_board_boot()          业务启动前调用一次：装载端口/配置 + 上电全范围诊断；
 *               diag_board_periodic_step() 主控周期空闲钩子里每次调用一次（例如 tmIdleTaskHook）：
 *                                          在时间窗内推进若干只读时间片，一轮走完后自动从头开始。
 *             main() 只负责按“先上电、再周期”的顺序把两者串起来，并用移植层延时模拟主控节拍；
 *             真实工程应把周期调用交给系统节拍/空闲钩子，不要在 main 里忙等。
 *
 *             接入前必须准备好的三件事（缺一不可，详见 diag_config.h 第 1 段）：
 *               1) port/diag_port_template.c：提供 now_us / crit_enter / crit_exit / RAM 与 ROM
 *                  独占区 / delay_us / log，并暴露 diag_port_instance()。RAM/ROM 段由链接脚本
 *                  划出，不能与任务栈、堆或业务数据共享；ROM 段建议取代码段或运行期不变的常量区；
 *               2) port/board_template_conf.c：开发板已默认满配（全部通道不裁剪 + 十项功能诊断
 *                  前提齐备，含各路回环）；换板卡时按原理图改 g_diag_board_template（外设通道
 *                  裁剪、业务占用组的写许可、各功能诊断的硬件前提）。缺项 = 该项禁用，不算错误；
 *               3) 业务启动代码在调用 diag_board_boot() 前完成时钟/DDR/串口等基础初始化，
 *                  保证时基可读、工作区可访问。上电诊断会短暂写外设寄存器并恢复，必须在业务
 *                  驱动占用外设之前完成。
 *
 *             为什么必须严格分成两个阶段：
 *               - 上电阶段允许写型自检（写模板-回读-恢复），能发现“寄存器写不进/回读不对/
 *                 初值漂移”等硬件故障，所以要在业务启动前一次性全量跑完（耗时百 ms 量级）；
 *               - 运行阶段绝不能再写外设寄存器（库内写保护强制拦截并把越界写计数），只能做
 *                 只读比对以及读写诊断独占内存；同时又必须切得很碎，每次调用不超过 window_us，
 *                 避免挤占主控周期导致业务超时。
 *
 * build:      随板级工程一起编译：main/main_board.c + port/diag_port_template.c +
 *             port/board_template_conf.c + libdiag1500k.a，目标机工具链按工程既有选项。
 * 合同需求:   交付-1/交付-2 板端接入示例：R2.1~R2.3/R3.1/R5.1（上电全量与运行期只读分片）；
 *             R1.2/R4.1/R4.2/R5.2/R6.2/R7.2/R7.3/R8.2/R8.3/R9.2/R10.2/R11.2/R12.2（功能级诊断）
 *             对照与验收：docs/代码清单.xlsx「需求对照」表
 **************************************************************************************************/

#include <stdarg.h>
#include <stdint.h>

#include "diaglib/diag_api.h"
#include "diaglib/diag_config.h"
#include "diaglib/errno_diag.h"

/* ---- 日志输出 ----
   板级工程自带精简 stdio（与 port/diag_port_template.c 使用同一个 vprintk）；
   定义 DIAG_HOST_SIM 时改用标准 printf，便于在主机上做语法/告警检查（不参与主机程序链接）。 */
#ifdef DIAG_HOST_SIM
#include <stdio.h>
#define BOARD_PRINT(...) printf(__VA_ARGS__)
#else
#include "stdio.h" /* 板级工程头文件：声明 vprintk(fmt, ap) */
static void board_print(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vprintk(fmt, ap); /* 仅用于应用日志；库内日志由 port.log 回调统一输出 */
    va_end(ap);
}
#define BOARD_PRINT(...) board_print(__VA_ARGS__)
#endif

/* 由 port/diag_port_template.c 提供：已绑定链接段工作区的诊断端口实例 */
extern const diag_port_t *diag_port_instance(void);

/* 由 port/board_template_conf.c 提供；换板卡时改为对应板级配置对象 */
extern const diag_board_conf_t g_diag_board_template;

/*
 * 运行层配置：window_us 取“主控周期 - 各任务实测占用”后的空闲余量。
 * 依据工程周期实测（15ms 周期内任务合计约 9ms，见 port/diag_port_template.c 注释），
 * 上电模板原给 1000us；2026-12 目标板实测单片最坏约 12ms（慢 APB 读 + HPET/I2C 重试
 * 路径，overrun 日志最近 1792/11321/11996us），1000us 必然刷超窗告警。这里放宽到
 * 15000us 作为起点，上板后用 diag_run_status().max_span_us 与单项 max_us 复核，
 * 随运行期只读项收敛再收紧。stop_on_error=0 让上电诊断一次拿到完整故障清单。
 */
static const diag_config_t s_diag_cfg = {
    .window_us           = 15000u,
    .ram_bytes_per_slice = 512u,
    .rom_bytes_per_slice = 4096u,
    .group_mask          = DIAG_GRP_ALL,
    .stop_on_error       = 0u,
    .board               = &g_diag_board_template,
};

/* 运行期日志去重状态：只在出现新错误/新超窗/首轮完成时打印，避免主循环日志刷屏 */
static uint32_t s_reported_errors;
static uint64_t s_reported_overrun;
static uint8_t  s_first_round_logged;

/*
 * 上电全范围诊断：业务启动前调用一次。
 * 返回值 0=全部通过，非 0=第一个错误码（实际工程可据此决定是否继续启动业务）。
 */
int diag_board_boot(void)
{
    const diag_port_t      *port;
    const diag_item_info_t *tbl;
    diag_run_stat_t         st;
    uint32_t                present = 0, absent = 0, n = 0, i;
    uint32_t                run_cnt = 0, boot_only_cnt = 0, boot_cnt = 0;
    int                     err;

    port = diag_port_instance();
    if (port == NULL)
    {
        BOARD_PRINT("[diag] 端口未初始化（diag_port_instance 返回 NULL）\r\n");
        return ERR_DIAG_PARAM;
    }

    /* 1) 装载：校验端口与配置、绑定板级配置、按通道裁剪展开时间片表 */
    err = diag_init(port, &s_diag_cfg);
    if (err != 0)
    {
        BOARD_PRINT("[diag] diag_init 失败: %d (%s)\r\n", err, diag_strerror(err));
        return err;
    }

    tbl = diag_item_table(&n);
    for (i = 0; i < n; i++)
    {
        if (tbl[ i ].in_boot)
        {
            boot_cnt++;
        }
        if (tbl[ i ].in_run)
        {
            run_cnt++;
        }
        if (tbl[ i ].in_boot && !tbl[ i ].in_run)
        {
            boot_only_cnt++;
        }
    }
    (void)diag_board_features(&present, &absent);
    BOARD_PRINT("[diag] 装载完成: 时间片 %u（上电 %u，其中仅上电 %u；运行期每轮 %u）\r\n", n, boot_cnt,
                boot_only_cnt, run_cnt);
    BOARD_PRINT("[diag] 能力协商: present=0x%03x absent=0x%03x（absent 为硬件前提缺失而自动禁用，不算诊断错误）\r\n",
                present, absent);

    /* 2) 上电全范围诊断：此时库处于 BOOT 阶段，允许写型自检并在结束时恢复寄存器 */
    err = diag_boot_diag();
    diag_run_status(&st);
    BOARD_PRINT("[diag] 上电全范围诊断完成: %s（首错 %d: %s），总耗时 %llu us\r\n",
                (err == 0) ? "全部通过" : "存在故障", err, diag_strerror(err), (unsigned long long)st.boot_span_us);

    /* 记录已报告基准：上电阶段的错误已由库日志/上面的首错输出，运行期不重复刷 */
    s_reported_errors    = st.errors;
    s_reported_overrun   = st.overrun;
    s_first_round_logged = 0;
    return err;
}

/*
 * 运行期周期诊断：在主控周期空闲钩子里每次调用一次。
 * 内部只做只读比对和诊断工作区访问，单次占用不超过 s_diag_cfg.window_us。
 */
void diag_board_periodic_step(void)
{
    diag_run_stat_t st;
    int             err;

    err = diag_run_step();
    diag_run_status(&st);

    /* 故障上报：库的 run_slice 已对每个失败时间片写日志；这里在累计错误数变化时再补一条汇总，
       便于业务侧统一感知（判定逻辑与错误码见 diag_strerror / errno_diag.h）。 */
    if ((err != 0) && (st.errors != s_reported_errors))
    {
        s_reported_errors = st.errors;
        BOARD_PRINT("[diag] 运行期 %s 故障: %d (%s)，累计错误 %u 次\r\n", st.last_item, err, diag_strerror(err),
                    st.errors);
    }

    /* 超窗告警：运行期超窗说明 window_us 偏小或某项实际耗时超出预计，需要调整配置或拆分诊断项；
       库会如实记账（st.overrun），这里只在计数增加时提示，不隐瞒也不刷屏。 */
    if (st.overrun != s_reported_overrun)
    {
        s_reported_overrun = st.overrun;
        BOARD_PRINT("[diag] 警告: 单次 diag_run_step 超出时间窗（累计 %llu 次，最近 %llu us > %u us）\r\n",
                    (unsigned long long)st.overrun, (unsigned long long)st.last_span_us, s_diag_cfg.window_us);
    }

    /* 首轮完成只提示一次：说明所有运行期时间片都被覆盖且当前位置回到起点开始下一轮 */
    if ((st.round_done != 0) && (s_first_round_logged == 0))
    {
        s_first_round_logged = 1;
        BOARD_PRINT("[diag] 运行期首轮完成: 覆盖 %u 个时间片，预计总耗时 %u us\r\n", st.slice_total,
                    st.est_total_us);
    }
}

int main(void)
{
    const diag_port_t *port;
    int                err;

    /* 平台初始化（时钟、DDR、串口等）应已在本函数之前或业务初始化中完成 */
    BOARD_PRINT("\r\n%s board application\r\n", diag_version());

    /* 第 1 步：上电全范围诊断。即使存在故障也继续进入运行期：运行期只读监测会持续跟踪状态，
       是否降级/告警/停机由业务层根据上电返回值与运行期错误决定。 */
    err = diag_board_boot();
    if (err != 0)
    {
        BOARD_PRINT("[diag] 上电诊断存在故障（%d: %s），继续进入运行期只读监测\r\n", err, diag_strerror(err));
    }

    /* 第 2 步：运行期周期诊断。真实工程把 diag_board_periodic_step() 挂到主控周期空闲钩子
       （例如 tmIdleTaskHook）或周期任务里，由系统节拍每周期调用一次即可；
       下面循环里的 delay_us 只是最小骨架用来模拟 15ms 主控周期，实际工程应删除并交给 OS 睡眠。 */
    port = diag_port_instance();
    for (;;)
    {
        diag_board_periodic_step();

        if ((port != NULL) && (port->delay_us != NULL))
        {
            port->delay_us(15000u);
        }
    }
    return 0;
}
