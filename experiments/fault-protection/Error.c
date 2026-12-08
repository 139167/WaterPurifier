#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>

//======================== 状态与故障码定义 ========================
#define SYSTEM_NORMAL          0
#define SYSTEM_LOCKED          1

#define ERR_OK                 0x00
#define ERR_FLOW_ABNORMAL      0x01
#define ERR_TDS_TURBID_HIGH    0x02
#define ERR_TEMP_OVER          0x04
#define ERR_HUMID_LEAK         0x08
#define ERR_VALVE_STUCK        0x20
#define ERR_FILTER_BROKEN      0x40

// 判断是否为严重故障（锁机）
#define IS_CRITICAL_ERR(err) \
    (((err) & ERR_FILTER_BROKEN) || ((err) & ERR_VALVE_STUCK))

//======================== 可调阈值参数 ========================
#define FLOW_NORM_MIN          0.7f
#define FLOW_BROKEN_TH         1.5f    // 流量超1.5倍 → 滤芯爆嫌疑
#define TDS_BROKEN_MULTIPLE    1.8f    // TDS 飙升1.8倍以上
#define TEMP_MAX               50.0f
#define HUMID_LEAK_TH          75.0f

//======================== 全局安全状态 ========================
static uint8_t  g_fault_code    = ERR_OK;
static bool     g_system_locked = false;

//=====================================================================
// 故障检测（合并 TDS/浊度 为同一个输入）
//=====================================================================
static uint8_t check_device_fault(
    float flow_ratio,     // 当前流量 / 基准流量
    float tds_turbid,     // TDS = 浊度，同一传感器
    float tds_base,       // 正常基准值
    float temp,
    float humidity,
    bool  is_valve_should_on // 电磁阀应处于开启状态
)
{
    uint8_t err = ERR_OK;

    //------------------- 滤芯爆裂判断 -------------------
    bool flow_too_high  = (flow_ratio > FLOW_BROKEN_TH);
    bool tds_too_high   = (tds_turbid > tds_base * TDS_BROKEN_MULTIPLE);

    if (flow_too_high && tds_too_high)
    {
        err |= ERR_FILTER_BROKEN;
    }

    //------------------- 电磁阀失效判断 -------------------
    // 阀应开但无流量 → 卡死关
    bool valve_stuck_closed = is_valve_should_on && (flow_ratio < 0.05f);
    // 阀应关但有流量 → 卡死开
    bool valve_stuck_open   = !is_valve_should_on && (flow_ratio > 0.1f);

    if (valve_stuck_closed || valve_stuck_open)
    {
        err |= ERR_VALVE_STUCK;
    }

    //------------------- 其他常规异常 -------------------
    if (flow_ratio < 0.1f && !valve_stuck_closed)
    {
        err |= ERR_FLOW_ABNORMAL;
    }
    if (tds_turbid > tds_base * 1.3f)
    {
        err |= ERR_TDS_TURBID_HIGH;
    }
    if (temp > TEMP_MAX)
    {
        err |= ERR_TEMP_OVER;
    }
    if (humidity > HUMID_LEAK_TH)
    {
        err |= ERR_HUMID_LEAK;
    }

    return err;
}

//=====================================================================
// 系统安全总控：严重故障 → 锁机，上电也无法运行
//=====================================================================
int system_safety_control(
    float flow_ratio,
    float tds_turbid,
    float tds_base,
    float temp,
    float humidity,
    bool  is_valve_should_on
)
{
    // 一旦锁机，保持锁机
    if (g_system_locked)
    {
        return SYSTEM_LOCKED;
    }

    g_fault_code = check_device_fault(
        flow_ratio,
        tds_turbid,
        tds_base,
        temp,
        humidity,
        is_valve_should_on
    );

    // 严重故障：永久锁机（需维修后手动清零复位）
    if (IS_CRITICAL_ERR(g_fault_code))
    {
        g_system_locked = true;
        return SYSTEM_LOCKED;
    }

    return SYSTEM_NORMAL;
}

//=====================================================================
// 外部获取接口（可选）
//=====================================================================
uint8_t get_current_fault_code(void)
{
    return g_fault_code;
}

bool is_system_locked(void)
{
    return g_system_locked;
}

// 手动复位锁机（维修后调用）
void system_reset_lock(void)
{
    g_system_locked = false;
    g_fault_code    = ERR_OK;
}

//=====================================================================
// 示例 main
//=====================================================================
int main(void)
{
    // 正常基准
    const float tds_base  = 100.0f;

    // 模拟传感器数据
    float flow_ratio      = 1.8f;  // 流量暴增
    float tds_turbid      = 200.0f;// TDS/浊度翻倍
    float temp            = 25.0f;
    float humidity        = 60.0f;
    bool  is_valve_on     = true;

    // 安全检测
    int sys_state = system_safety_control(
        flow_ratio,
        tds_turbid,
        tds_base,
        temp,
        humidity,
        is_valve_on
    );

    if (sys_state == SYSTEM_LOCKED)
    {
        printf("系统已锁机保护！故障码：0x%02X\n", get_current_fault_code());
    }
    else
    {
        printf("系统正常运行\n");
    }

    return 0;
}