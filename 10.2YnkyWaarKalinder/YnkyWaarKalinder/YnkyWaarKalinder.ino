/*=============================================================================
 *  日历 + 天气 + 时钟 墨水屏 UI
 *  屏幕: 10.2 寸四色墨水屏 (960 x 640, 黑/白/红/黄)
 *  主控: ESP32-WROOM-32D (无 PSRAM)
 *  外设: DS3231 RTC, SHT30 温湿度, 蜂鸣器, K1~K3, LED_R/G, SD
 *  供电: 锂电池 + 深度睡眠 (默认 10h 定时 / 按键唤醒)
 *
 *  当前版本: M3 - WiFi + NTP + 心知天气 + 串口配置
 *============================================================================*/
#include "src/EPD_10in2g.h"
#include "src/GUI_Paint.h"
#include "src/fonts.h"
#include <math.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <time.h>
#include <esp_sleep.h>         /* esp_light_sleep_start / esp_sleep_enable_* */
#include <driver/uart.h>       /* uart_set_wakeup_threshold / esp_sleep_enable_uart_wakeup */
#include "src/weather_icons.h" /* 天气图标 PROGMEM 数据 */

/* 别名 (兼容 Waveshare 命名) */
#define BLACK   EPD_10IN2G_BLACK
#define WHITE   EPD_10IN2G_WHITE
#define YELLOW  EPD_10IN2G_YELLOW
#define RED     EPD_10IN2G_RED

/*============ 布局坐标 (960 x 640) ============*/
#define SCREEN_W   960
#define SCREEN_H   640

/* 顶栏 960 x 80 */
#define TOPBAR_Y0  0
#define TOPBAR_Y1  79
#define TOPBAR_H   (TOPBAR_Y1 - TOPBAR_Y0 + 1)

/* 月历 640 x 560 (左侧) */
#define CAL_X0     0
#define CAL_X1     639
#define CAL_Y0     TOPBAR_Y1 + 1
#define CAL_Y1     SCREEN_H - 1
#define CAL_W      (CAL_X1 - CAL_X0 + 1)
#define CAL_H      (CAL_Y1 - CAL_Y0 + 1)

/* 月历标题 640 x 56 (标题/星期栏) */
#define CAL_TITLE_H  56
#define CAL_HEAD_Y0  (CAL_Y0 + CAL_TITLE_H)
#define CAL_HEAD_H   36

/* 月历网格 6 行 x 7 列 单元格 80x74 */
#define CAL_CELL_W   91   // 640/7 ≈ 91.4 -> 91, 最后一列稍宽 94
#define CAL_CELL_H   74   // (560 - 56 - 36)/6 ≈ 78 -> 74, 留边
#define CAL_GRID_Y0  (CAL_HEAD_Y0 + CAL_HEAD_H)   // = 171

/* 天气面板 320 x 560 (右侧) */
#define WX_X0      CAL_X1 + 1
#define WX_X1      SCREEN_W - 1
#define WX_Y0      CAL_Y0
#define WX_Y1      SCREEN_H - 1
#define WX_W       (WX_X1 - WX_X0 + 1)
#define WX_H       (WX_Y1 - WX_Y0 + 1)

/* 天气面板分区 */
#define WX_NOW_H   230   /* 实况区 */
#define WX_DAY_H   110   /* 预报 1 天高 */

/*============ 虚拟数据 (后续改为真实数据) ============*/
typedef struct {
    uint16_t year;
    uint8_t  month;
    uint8_t  day;
    uint8_t  weekday;  // 1=周日...7=周六  (按中国习惯, 周日=1)
    uint8_t  hour;
    uint8_t  minute;
} VirtTime;

typedef struct {
    char weather_cn[16];    // 如 "多云转晴"
    char weather_en[24];    // "Cloudy"
    char wx_code[8];        // 天气现象代码 (心知weather_code)
    int   temp_cur;            // 当温度(整数°C)
    int   temp_lo;             // 最低
    int   temp_hi;             // 最高
    int   humidity;            // %
    char wind[24];          // "东北风3级"
    char wind_direction[8];// 风向 (如 "东北")
    char wind_speed[8];    // 风速 (如 "3级" 或 m/s)
    char aqi_level[8];      // "良"
    int   aqi;                 // 62
} VirtWeather;

/* 农历/节气/节日 */
typedef struct {
    char ganzhi[8];         // 天干地支年 "丙午"
    char lunar_month[8];    // "六月"
    char lunar_day[8];      // "十八"
    char festival[8];       // 如有节日(红色字), 否则空串
    char solar_term[8];     // 如有节气(黄色字), 否则空串
} VirtLunar;

/* 3 天预报: 白天/晚间分别有天气现象文字+代码, 风向风速, 最高最低温 */
typedef struct {
    char weekday_cn[8];     // "今天"/"明天"/"周三"
    char day_text[16];      // 白天天气文字
    char day_code[8];       // 白天天气代码
    char night_text[16];    // 晚间天气文字
    char night_code[8];     // 晚间天气代码
    int   temp_hi;             // 最高温
    int   temp_lo;             // 最低温
    char wind_direction[8];// 风向
    char wind_speed[8];    // 风速/风力
} VirtForecast;

/* 6 项生活指数 (dressing / uv / car_wash / travel / flu / sport) */
typedef struct {
    char dressing[4];       // 穿衣指数等级 (1~6)
    char dressing_brief[16];// 穿衣简短提示 "薄款短袖"
    char uv[4];             // 紫外线 (1~5)
    char uv_brief[16];      // "最弱"
    char car_wash[4];       // 洗车 (1~4)
    char car_wash_brief[16];
    char travel[4];         // 旅游 (1~4)
    char travel_brief[16];
    char flu[4];            // 感冒 (1~4)
    char flu_brief[16];
    char sport[4];          // 运动 (1~4)
    char sport_brief[16];
} VirtLifeIndex;

/* 实时环境数据 (虚拟) */
typedef struct {
    float bat_v;               // 电池电压
    float temp_indoor;         // 室内温度 SHT30
    float humi_indoor;         // 室内湿度
} VirtEnv;

/* 月历单元格信息 */
typedef struct {
    uint8_t day;        // 1-31, 0=不属于本月
    uint8_t month_cur;  // 1=本月显示, 0=上月/下月
    uint8_t is_today;   // 1=今天 (红圈+红字)
    uint8_t is_weekend; // 1=周末(红字数字)
    char    lunar[12];  // 农历日/节气/节日/月名 (UTF-8, 最多 3 汉字 9B + \0)
    uint8_t lunar_color;// BLACK / RED / YELLOW
} CalCell;

/*========================== 全局帧缓冲 (不等分双半屏, ESP32 无PSRAM 两块SRAM不连续) ==========================*/
/* 上段 304 行 = 72960 字节 < 73716 (较小 SRAM 块), 下段 336 行 = 80640 < 110580 (较大块) */
static UBYTE *g_image_1 = NULL;       /* 上段 y=0..303    72960 字节 */
static UBYTE *g_image_2 = NULL;       /* 下段 y=304..639  80640 字节 */
static UDOUBLE g_seg1_size = 0, g_seg2_size = 0;
#define SEG1_H  304   /* 上段高度 (72960 字节 < 73716) */
#define SEG2_H  336   /* 下段高度 (80640 字节 < 110580), 304+336=640 */

/*========================== 虚拟数据填充 ==========================*/
static VirtTime      g_virt_time;
static VirtWeather   g_virt_wx;
static VirtLunar     g_virt_lunar;
static VirtForecast  g_virt_fc[3];
static VirtLifeIndex g_virt_idx;
static VirtEnv       g_virt_env;

/* 计算某天是星期几 (Zeller 简化版, 仅 Gregorian 公历)
 * 返回: 1=周日 2=周一 ... 7=周六
 * 注意: 本项目 UI 星期栏排列 日一二三四五六 */
static uint8_t calc_weekday(uint16_t year, uint8_t month, uint8_t day)
{
    uint16_t y = year;
    uint8_t  m = month;
    if (m < 3) { m += 12; y--; }
    int c = y / 100;
    int yy = y % 100;
    int w = (yy + yy/4 + c/4 - 2*c + (13*(m+1))/5 + day - 1) % 7;
    if (w < 0) w += 7;
    return (uint8_t)(w + 1);  // 0=周日 -> 1=周日
}

/* 计算当月 1 号的 weekday (1=周日) */
static uint8_t first_weekday_of_month(uint16_t year, uint8_t month)
{
    return calc_weekday(year, month, 1);
}

/* 计算当月天数 */
static uint8_t days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (month != 2) return d[month - 1];
    /* 闰年 */
    if ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0)) return 29;
    return 28;
}

/*======================================================================
 * 农历转换 (公历 -> 农历), 数据 1900-2049
 *  数据格式 (uint32_t):
 *    bit0-3   : 闰月月份 (0=无)
 *    bit4-15  : 12 个月大小 (1=大30天, 0=小29天)
 *    bit16    : 闰月大小 (1=大30, 0=小29), 仅当有闰月
 *======================================================================*/
static const uint32_t lunar_info[] PROGMEM = {
    0x04bd8,0x04ae0,0x0a570,0x054d5,0x0d260,0x0d950,0x16554,0x056a0,0x09ad0,0x055d2, //1900
    0x04ae0,0x0a5b6,0x0a4d0,0x0d250,0x1d255,0x0b540,0x0d6a0,0x0ada2,0x095b0,0x14977, //1910
    0x04970,0x0a4b0,0x0b4b5,0x06a50,0x06d40,0x1ab54,0x02b60,0x09570,0x052f2,0x04970, //1920
    0x06566,0x0d4a0,0x0ea50,0x06e95,0x05ad0,0x02b60,0x186e3,0x092e0,0x1c8d7,0x0c950, //1930
    0x0d4a0,0x1d8a6,0x0b550,0x056a0,0x1a5b4,0x025d0,0x092d0,0x0d2b2,0x0a950,0x0b557, //1940
    0x06ca0,0x0b550,0x15355,0x04da0,0x0a5b0,0x14573,0x052b0,0x0a9a8,0x0e950,0x06aa0, //1950
    0x0aea6,0x0ab50,0x04b60,0x0aae4,0x0a570,0x05260,0x0f263,0x0d950,0x05b57,0x056a0, //1960
    0x096d0,0x04dd5,0x04ad0,0x0a4d0,0x0d4d4,0x0d250,0x0d558,0x0b540,0x0b5a0,0x195a6, //1970
    0x095b0,0x049b0,0x0a974,0x0a4b0,0x0b27a,0x06a50,0x06d40,0x0af46,0x0ab60,0x09570, //1980
    0x04af5,0x04970,0x064b0,0x074a3,0x0ea50,0x06b58,0x055c0,0x0ab60,0x096d5,0x092e0, //1990
    0x0c960,0x0d954,0x0d4a0,0x0da50,0x07552,0x056a0,0x0abb7,0x025d0,0x092d0,0x0cab5, //2000
    0x0a950,0x0b4a0,0x0baa4,0x0ad50,0x055d9,0x04ba0,0x0a5b0,0x15176,0x052b0,0x0a930, //2010
    0x07954,0x06aa0,0x0ad50,0x05b52,0x04b60,0x0a6e6,0x0a4e0,0x0d260,0x0ea65,0x0d530, //2020
    0x05aa0,0x076a3,0x096d0,0x04afb,0x04ad0,0x0a4d0,0x1d0b6,0x0d250,0x0d520,0x0dd45, //2030
    0x0b5a0,0x056d0,0x055b2,0x049b0,0x0a577,0x0a4b0,0x0aa50,0x1b255,0x06d20,0x0ada0  //2040
};
#define LUNAR_INFO(y) pgm_read_dword(&lunar_info[(y) - 1900])

static uint8_t  lunar_leapMonth(uint16_t y) { return (uint8_t)(LUNAR_INFO(y) & 0x0f); }
static uint16_t lunar_leapDays(uint16_t y) {
    uint8_t lm = lunar_leapMonth(y);
    return lm ? ((LUNAR_INFO(y) & 0x10000UL) ? 30 : 29) : 0;
}
static uint16_t lunar_monthDays(uint16_t y, uint8_t m) {
    return (LUNAR_INFO(y) & (0x10000UL >> m)) ? 30 : 29;
}
static uint16_t lunar_yearDays(uint16_t y) {
    uint32_t info = LUNAR_INFO(y);
    uint16_t sum = 348;  // 12 * 29
    for (uint32_t i = 0x8000; i > 0x8; i >>= 1)
        sum += (info & i) ? 1 : 0;
    return sum + lunar_leapDays(y);
}

/* 公历 Julian Day Number (整数) */
static int32_t solar_jdn(uint16_t y, uint8_t m, uint8_t d) {
    int32_t a = (14 - m) / 12;
    int32_t yy = y + 6800 - a;
    int32_t mm = m + 12 * a - 3;
    return d + (153 * mm + 2) / 5 + 365 * yy + yy/4 - yy/100 + yy/400 - 32045;
}

/* 公历 -> 农历
 * 输出: ly 农历年, lm 农历月(1-12), ld 农历日(1-30), is_leap(0/1 闰月)
 * 基准: 1900-01-31 = 农历 1900 正月初一 */
static void solar_to_lunar(uint16_t sy, uint8_t sm, uint8_t sd,
                           uint16_t *ly, uint8_t *lm, uint8_t *ld, uint8_t *is_leap)
{
    int32_t offset = solar_jdn(sy, sm, sd) - solar_jdn(1900, 1, 31);
    uint16_t y = 1900;
    while (offset >= (int32_t)lunar_yearDays(y)) {
        offset -= lunar_yearDays(y);
        y++;
    }
    *ly = y;
    uint8_t leapM = lunar_leapMonth(y);
    uint8_t m = 1;
    while (m <= 12) {
        uint16_t md = lunar_monthDays(y, m);
        if (offset < md) { *lm = m; *ld = (uint8_t)(offset + 1); *is_leap = 0; return; }
        offset -= md;
        if (leapM && m == leapM) {          /* 闰月插在该月之后 */
            uint16_t lpd = lunar_leapDays(y);
            if (offset < lpd) { *lm = m; *ld = (uint8_t)(offset + 1); *is_leap = 1; return; }
            offset -= lpd;
        }
        m++;
    }
    *lm = 12; *ld = 30; *is_leap = 0;       /* 兜底 */
}

/* 农历日 -> 中文 (初一..三十) */
static const char *lunar_day_cn_str(uint8_t d) {
    static const char* const tab[] = {
        "初一","初二","初三","初四","初五","初六","初七","初八","初九","初十",
        "十一","十二","十三","十四","十五","十六","十七","十八","十九","二十",
        "廿一","廿二","廿三","廿四","廿五","廿六","廿七","廿八","廿九","三十"
    };
    if (d < 1 || d > 30) return "";
    return tab[d - 1];
}

/* 农历月 -> 中文 (正/二..十一/腊; 闰月前缀由调用方拼接) */
static const char *lunar_month_cn_str(uint8_t m, uint8_t is_leap) {
    static const char* const tab[] = {
        "正月","二月","三月","四月","五月","六月",
        "七月","八月","九月","十月","十一月","腊月"
    };
    (void)is_leap;   /* 闰月前缀暂未拼接, 预留 */
    if (m < 1 || m > 12) return "";
    return tab[m - 1];
}

/* 农历年 -> 天干地支 (如 2026 -> "丙午") */
static const char *lunar_ganzhi_str(uint16_t y) {
    static const char *const gan[] = {
        "甲","乙","丙","丁","戊","己","庚","辛","壬","癸"
    };
    static const char *const zhi[] = {
        "子","丑","寅","卯","辰","巳","午","未","申","酉","戌","亥"
    };
    static char buf[8];   /* 2 汉字(UTF-8 各 3B = 6B) + \0 = 7B, 取 8 安全 */
    /* 公历 4 年 = 甲子年 (公元 4 年) */
    uint8_t gi = (y - 4) % 10;
    uint8_t zi = (y - 4) % 12;
    snprintf(buf, sizeof(buf), "%s%s", gan[gi], zhi[zi]);
    return buf;
}

/* 给定阳历日期, 将农历标签写入 buf:
 * - 初一: 写月名 (如 "八月", 闰月加"闰"前缀如 "闰六月")
 * - 其他: 写日名 (如 "初二", "廿九") */
static void lunar_label_for_day(uint16_t sy, uint8_t sm, uint8_t sd,
                                char *buf, uint8_t bufsize)
{
    uint16_t ly; uint8_t lm, ldd, lep;
    solar_to_lunar(sy, sm, sd, &ly, &lm, &ldd, &lep);
    if (ldd == 1) {
        const char *mname = lunar_month_cn_str(lm, lep);
        if (lep)
            snprintf(buf, bufsize, "闰%s", mname);   /* "闰六月" 3字9B+\0 */
        else
            snprintf(buf, bufsize, "%s", mname);     /* "八月" 2字6B+\0 */
    } else {
        snprintf(buf, bufsize, "%s", lunar_day_cn_str(ldd));
    }
}

/* 填充虚拟时间 */
static void fill_virt_time(void)
{
    /* 虚拟为 2026-08-11 (周二) 10:28 */
    g_virt_time.year   = 2026;
    g_virt_time.month  = 8;
    g_virt_time.day    = 11;
    g_virt_time.weekday= calc_weekday(2026, 8, 11);  // = 3 (周二)
    g_virt_time.hour   = 10;
    g_virt_time.minute = 28;
}

/* 填充虚拟农历 (由阳历自动换算) */
static void fill_virt_lunar(void)
{
    uint16_t ly; uint8_t lm, ld, lep;
    solar_to_lunar(g_virt_time.year, g_virt_time.month, g_virt_time.day,
                   &ly, &lm, &ld, &lep);
    strlcpy(g_virt_lunar.ganzhi,      lunar_ganzhi_str(ly),      sizeof(g_virt_lunar.ganzhi));
    strlcpy(g_virt_lunar.lunar_month, lunar_month_cn_str(lm, lep), sizeof(g_virt_lunar.lunar_month));
    strlcpy(g_virt_lunar.lunar_day,   lunar_day_cn_str(ld),       sizeof(g_virt_lunar.lunar_day));
    g_virt_lunar.festival[0]   = '\0';
    g_virt_lunar.solar_term[0] = '\0';
}

/* 填充虚拟天气 (默认值, WiFi连接后由API数据覆盖) */
static void fill_virt_weather(void)
{
    /* 默认全部 "--", API 成功时覆盖为真实数据, 失败时屏幕显示 "--" */
    strlcpy(g_virt_wx.weather_cn, "--", sizeof(g_virt_wx.weather_cn));
    strlcpy(g_virt_wx.weather_en, "--", sizeof(g_virt_wx.weather_en));
    strlcpy(g_virt_wx.wx_code,    "--", sizeof(g_virt_wx.wx_code));
    g_virt_wx.temp_cur   = -100;  /* 哨兵值, draw 时显示 "--" */
    g_virt_wx.temp_lo    = -100;
    g_virt_wx.temp_hi    = -100;
    g_virt_wx.humidity   = 0;
    strlcpy(g_virt_wx.wind,          "--", sizeof(g_virt_wx.wind));
    strlcpy(g_virt_wx.wind_direction, "--", sizeof(g_virt_wx.wind_direction));
    strlcpy(g_virt_wx.wind_speed,     "--", sizeof(g_virt_wx.wind_speed));
    strlcpy(g_virt_wx.aqi_level,     "--", sizeof(g_virt_wx.aqi_level));
    g_virt_wx.aqi        = 0;

    /* 预报 0=今天 1=明天 2=后天 */
    for (int d = 0; d < 3; d++) {
        g_virt_fc[d].temp_hi = -100;
        g_virt_fc[d].temp_lo = -100;
        strlcpy(g_virt_fc[d].wind_direction, "--", sizeof(g_virt_fc[d].wind_direction));
        strlcpy(g_virt_fc[d].wind_speed,     "--", sizeof(g_virt_fc[d].wind_speed));
        strlcpy(g_virt_fc[d].day_text,    "--", sizeof(g_virt_fc[d].day_text));
        strlcpy(g_virt_fc[d].day_code,    "--", sizeof(g_virt_fc[d].day_code));
        strlcpy(g_virt_fc[d].night_text,  "--", sizeof(g_virt_fc[d].night_text));
        strlcpy(g_virt_fc[d].night_code,  "--", sizeof(g_virt_fc[d].night_code));
    }
    strlcpy(g_virt_fc[0].weekday_cn, "今天", sizeof(g_virt_fc[0].weekday_cn));
    strlcpy(g_virt_fc[1].weekday_cn, "明天", sizeof(g_virt_fc[1].weekday_cn));
    strlcpy(g_virt_fc[2].weekday_cn, "后天", sizeof(g_virt_fc[2].weekday_cn));

    /* 6 项生活指数默认 "--" */
    strlcpy(g_virt_idx.dressing,       "0",  sizeof(g_virt_idx.dressing));
    strlcpy(g_virt_idx.dressing_brief, "--", sizeof(g_virt_idx.dressing_brief));
    strlcpy(g_virt_idx.uv,              "0",  sizeof(g_virt_idx.uv));
    strlcpy(g_virt_idx.uv_brief,        "--", sizeof(g_virt_idx.uv_brief));
    strlcpy(g_virt_idx.car_wash,        "0",  sizeof(g_virt_idx.car_wash));
    strlcpy(g_virt_idx.car_wash_brief,  "--", sizeof(g_virt_idx.car_wash_brief));
    strlcpy(g_virt_idx.travel,          "0",  sizeof(g_virt_idx.travel));
    strlcpy(g_virt_idx.travel_brief,    "--", sizeof(g_virt_idx.travel_brief));
    strlcpy(g_virt_idx.flu,             "0",  sizeof(g_virt_idx.flu));
    strlcpy(g_virt_idx.flu_brief,       "--", sizeof(g_virt_idx.flu_brief));
    strlcpy(g_virt_idx.sport,           "0",  sizeof(g_virt_idx.sport));
    strlcpy(g_virt_idx.sport_brief,     "--", sizeof(g_virt_idx.sport_brief));

    g_virt_env.bat_v       = 0.0f;
    g_virt_env.temp_indoor = 0.0f;
    g_virt_env.humi_indoor = 0.0f;
}

/* (月历的换算+绘制已合并到 draw_calendar) */

/*======================================================================
 *                     WiFi / NTP / 心知天气 / 串口配置
 *======================================================================*/

/*---------- 城市国标编码表 (9位城市编码 → 中文名 + 心知天气location拼音) ----------*/
typedef struct {
    uint32_t    code;      /* 国标9位城市编码(数字), 作为配置输入 */
    const char *cn;        /* 中文显示名 */
    const char *py;        /* 心知天气 location 参数(拼音) */
} CityEntry;

static const CityEntry g_city_table[] = {
    {101010100, "北京",     "beijing"},
    {101020100, "上海",     "shanghai"},
    {101280101, "广州",     "guangzhou"},
    {101280601, "深圳",     "shenzhen"},
    {101210101, "杭州",     "hangzhou"},
    {101190101, "南京",     "nanjing"},
    {101270101, "成都",     "chengdu"},
    {101200101, "武汉",     "wuhan"},
    {101110101, "西安",     "xian"},
    {101040100, "重庆",     "chongqing"},
    {101030100, "天津",     "tianjin"},
    {101190401, "苏州",     "suzhou"},
    {101180101, "郑州",     "zhengzhou"},
    {101250101, "长沙",     "changsha"},
    {101120201, "青岛",     "qingdao"},
    {101070101, "沈阳",     "shenyang"},
    {101070201, "大连",     "dalian"},
    {101230201, "厦门",     "xiamen"},
    {101230101, "福州",     "fuzhou"},
    {101220101, "合肥",     "hefei"},
    {101120101, "济南",     "jinan"},
    {101050101, "哈尔滨",   "harbin"},
    {101060101, "长春",     "changchun"},
    {101100101, "太原",     "taiyuan"},
    {101090101, "石家庄",   "shijiazhuang"},
    {101240101, "南昌",     "nanchang"},
    {101290101, "昆明",     "kunming"},
    {101260101, "贵阳",     "guiyang"},
    {101300101, "南宁",     "nanning"},
    {101310101, "海口",     "haikou"},
    {101310201, "三亚",     "sanya"},
    {101160101, "兰州",     "lanzhou"},
    {101150101, "西宁",     "xining"},
    {101170101, "银川",     "yinchuan"},
    {101080101, "呼和浩特", "huhehaote"},
    {101130101, "乌鲁木齐", "wulumuqi"},
    {101140101, "拉萨",     "lasa"},
    {101180701, "南阳",     "nanyang"},
    {101180901, "洛阳",     "luoyang"},
    {101210401, "宁波",     "ningbo"},
    {101190801, "无锡",     "wuxi"},
    {101281601, "东莞",     "dongguan"},
    {101280701, "佛山",     "foshan"},
    {101210501, "温州",     "wenzhou"},
    {101120501, "烟台",     "yantai"},
    {101090501, "保定",     "baoding"},
    {101120601, "潍坊",     "weifang"},
    {101180301, "开封",     "kaifeng"},
};
#define CITY_TABLE_NUM  (sizeof(g_city_table) / sizeof(g_city_table[0]))

static char g_city_cn[16] = "南阳";   /* 顶栏显示的中文城市名, Font12CN需要UTF-8 (默认南阳) */

/* 根据编码查城市表, 成功返回 1, 并输出 cn/py(可选) */
static int city_lookup_code(uint32_t code, const char **out_cn, const char **out_py)
{
    for (int i = 0; i < (int)CITY_TABLE_NUM; i++) {
        if (g_city_table[i].code == code) {
            if (out_cn) *out_cn = g_city_table[i].cn;
            if (out_py) *out_py = g_city_table[i].py;
            return 1;
        }
    }
    return 0;
}

/* 根据拼音反查中文显示名 (NVS只存py, 开机重建cn) */
static const char *city_py_to_cn(const char *py)
{
    for (int i = 0; i < (int)CITY_TABLE_NUM; i++) {
        if (strcmp(g_city_table[i].py, py) == 0) return g_city_table[i].cn;
    }
    return "未知";
}

/*---------- 系统配置 (NVS 持久化) ----------*/
typedef struct {
    char     wifi_ssid[32];
    char     wifi_pass[32];
    char     api_key[32];         /* 心知天气私钥 */
    char     city[32];            /* 心知天气location拼音, 如 "hangzhou" */
    uint16_t refresh_interval;    /* 统一刷新间隔(分钟) 30-1440 */
    uint8_t  rtc_auto_sync;       /* NTP自动校RTC (0/1) */
} SysConfig;

static SysConfig    g_cfg;
static Preferences  g_prefs;
static bool         g_wifi_ok = false;


/*---------- 配置加载 ----------*/
static void config_load(void)
{
    g_prefs.begin("cfg", false);
    strlcpy(g_cfg.wifi_ssid, g_prefs.getString("ssid", "ESP").c_str(),         sizeof(g_cfg.wifi_ssid));
    strlcpy(g_cfg.wifi_pass, g_prefs.getString("pass", "12345678").c_str(),    sizeof(g_cfg.wifi_pass));
    strlcpy(g_cfg.api_key,   g_prefs.getString("key",  "").c_str(),            sizeof(g_cfg.api_key));
    /* city 默认存心知天气location拼音 "nanyang" (南阳); NVS可能存有旧格式中文名,
       若py不在表中→无法反查cn→显示"未知",下次用户用CITY=数字指令重置 */
    strlcpy(g_cfg.city,      g_prefs.getString("city", "nanyang").c_str(),    sizeof(g_cfg.city));
    g_cfg.refresh_interval = g_prefs.getUShort("intv", 30);
    g_cfg.rtc_auto_sync    = g_prefs.getUChar ("rtc_sync", 1);
    g_prefs.end();
    /* 根据拼音反查中文显示名 */
    strlcpy(g_city_cn, city_py_to_cn(g_cfg.city), sizeof(g_city_cn));
}

static void config_save(void)
{
    g_prefs.begin("cfg", false);
    g_prefs.putString("ssid",     g_cfg.wifi_ssid);
    g_prefs.putString("pass",     g_cfg.wifi_pass);
    g_prefs.putString("key",      g_cfg.api_key);
    g_prefs.putString("city",     g_cfg.city);
    g_prefs.putUShort("intv", g_cfg.refresh_interval);
    g_prefs.putUChar ("rtc_sync", g_cfg.rtc_auto_sync);
    g_prefs.end();
}

/*---------- WiFi 连接 ----------*/
static bool wifi_connect(uint16_t timeout_ms = 10000)
{
    /*********************************************************************
     * 每次都走完整连接流程: persistent(false) → mode(WIFI_STA) → begin
     * 不做"已连接就直接返回"的快速路径——之前加的那个跳过了 delay(350)
     * lwIP 稳定期, 导致从 sleep 唤醒后 HTTP 请求时 mbox 未就绪 → SW_RESET.
     * 也不做 esp_wifi_deinit (会破坏 Arduino _init 静态标志 → 下次 mode
     * (STA) abort). do_refresh 结尾只 disconnect + mode(OFF), 不 deinit.
     *********************************************************************/
    printf("[WiFi] heap=%u\r\n", (unsigned)ESP.getFreeHeap());
    Serial.flush();

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    delay(80);

    Serial.printf("[WiFi] Connecting to \"%s\"", g_cfg.wifi_ssid); Serial.flush();
    WiFi.begin(g_cfg.wifi_ssid, g_cfg.wifi_pass);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeout_ms) {
        delay(500);
        Serial.print(".");
    }
    if (WiFi.status() == WL_CONNECTED) {
        Serial.printf(" OK  IP:%s\r\n", WiFi.localIP().toString().c_str());
        delay(350);   /* 等 lwIP/GOT_IP 事件派发完毕, 防止 Invalid mbox */
        g_wifi_ok = true;
        return true;
    }
    Serial.println(" FAIL");
    g_wifi_ok = false;
    return false;
}

/*---------- NTP 校时 + RTC 同步 ----------*/
static bool ntp_sync_rtc(void)
{
    if (!g_wifi_ok) { Serial.println("[NTP] WiFi not connected"); return false; }
    Serial.println("[NTP] Syncing...");
    /* 中国时区 UTC+8 */
    configTime(8 * 3600, 0, "pool.ntp.org", "cn.ntp.org.cn", "ntp.aliyun.com");
    struct tm ti;
    uint32_t t0 = millis();
    while (!getLocalTime(&ti, 1000) && millis() - t0 < 10000) delay(500);
    if (ti.tm_year < 100) { Serial.println("[NTP] FAIL"); return false; }
    Serial.printf("[NTP] OK: %04d-%02d-%02d %02d:%02d:%02d\r\n",
                  ti.tm_year + 1900, ti.tm_mon + 1, ti.tm_mday,
                  ti.tm_hour, ti.tm_min, ti.tm_sec);

    /* 写入 RTC (DS3231) */
    DEV_TIME t;
    t.sec     = ti.tm_sec;
    t.min     = ti.tm_min;
    t.hour    = ti.tm_hour;
    t.weekday = (ti.tm_wday == 0) ? 1 : (ti.tm_wday + 1);  /* RTC: 1=周日 */
    t.day     = ti.tm_mday;
    t.month   = ti.tm_mon + 1;
    t.year    = ti.tm_year + 1900;
    DEV_Power_On(); delay(10);
    bool ok = RTC_Write(&t);
    DEV_Power_Off();
    Serial.println(ok ? "[RTC] Synced" : "[RTC] Write FAIL");
    return ok;
}

/*---------- 从 RTC 读取时间填入 g_virt_time ----------*/
static bool fill_time_from_rtc(void)
{
    DEV_Power_On(); delay(10);
    DEV_TIME t;
    bool ok = RTC_Read(&t);
    DEV_Power_Off();
    if (!ok) return false;
    g_virt_time.year    = t.year;
    g_virt_time.month   = t.month;
    g_virt_time.day     = t.day;
    g_virt_time.weekday = t.weekday;
    g_virt_time.hour    = t.hour;
    g_virt_time.minute  = t.min;
    return true;
}

/*---------- JSON 简易提取 ----------*/
static bool json_str(const String &s, const char *key, char *out, uint8_t outlen)
{
    String pat = String("\"") + key + "\":\"";
    int i = s.indexOf(pat);
    if (i < 0) return false;
    i += pat.length();
    int j = s.indexOf('"', i);
    if (j < 0) return false;
    strncpy(out, s.substring(i, j).c_str(), outlen - 1);
    out[outlen - 1] = '\0';
    return true;
}

static int json_int(const String &s, const char *key)
{
    String pat = String("\"") + key + "\":";
    int i = s.indexOf(pat);
    if (i < 0) return -999;
    i += pat.length();
    while (i < (int)s.length() && s[i] == ' ') i++;
    /* 处理 "key": "32" (带引号) 或 "key": 32 (不带引号) */
    if (i < (int)s.length() && s[i] == '"') {
        int j = s.indexOf('"', i + 1);
        if (j > i) return s.substring(i + 1, j).toInt();
        return 0;
    }
    return s.substring(i).toInt();
}

/* 从 s 中提取第 n 次出现的 "key":"..." 字符串值; n从0开始 */
static bool json_str_nth(const String &s, const char *key, int n, char *out, uint8_t outlen)
{
    String pat = String("\"") + key + "\":\"";
    int i = -1;
    for (int k = 0; k <= n; k++) {
        i = s.indexOf(pat, i + 1);
        if (i < 0) return false;
    }
    i += pat.length();
    int j = s.indexOf('"', i);
    if (j < 0) return false;
    strncpy(out, s.substring(i, j).c_str(), outlen - 1);
    out[outlen - 1] = '\0';
    return true;
}

/*---------- 心知天气 API ----------*/
/* 把 HTTPClient 负数错误码翻译为可读字符串, 便于 debug */
static const char *http_err_str(int code)
{
    switch (code) {
        case HTTPC_ERROR_CONNECTION_REFUSED:  return "CONNECTION_REFUSED";
        case HTTPC_ERROR_SEND_HEADER_FAILED:  return "SEND_HEADER_FAILED";
        case HTTPC_ERROR_SEND_PAYLOAD_FAILED: return "SEND_PAYLOAD_FAILED";
        case HTTPC_ERROR_NOT_CONNECTED:       return "NOT_CONNECTED";
        case HTTPC_ERROR_CONNECTION_LOST:     return "CONNECTION_LOST";
        case HTTPC_ERROR_NO_STREAM:           return "NO_STREAM";
        case HTTPC_ERROR_NO_HTTP_SERVER:      return "NO_HTTP_SERVER";
        case HTTPC_ERROR_TOO_LESS_RAM:        return "TOO_LESS_RAM";
        case HTTPC_ERROR_ENCODING:            return "ENCODING";
        case HTTPC_ERROR_STREAM_WRITE:        return "STREAM_WRITE";
        case HTTPC_ERROR_READ_TIMEOUT:        return "READ_TIMEOUT";
        default: return "UNKNOWN";
    }
}
static bool weather_fetch(void)
{
    if (!g_wifi_ok) { Serial.println("[WX] WiFi not connected"); return false; }

    /* 用 HTTP (非 HTTPS) 避免 WiFiClientSecure 的 TLS 上下文占用 ~40KB DRAM
     * 心知天气 API 同时支持 http:// 和 https://, 墨水屏项目安全要求不高
     *
     * ==============================================================
     *  关键: **每个请求独立声明自己的局部 HTTPClient 对象**!!!
     *  之前 3 个请求共用同一个 http 实例, 一旦某次 GET 异常结束
     *  (如 READ_TIMEOUT=-11), 即使 http.end() 了, 其内部 WiFiClient
     *  / lwIP tcp_pcb 仍有状态残留. 下一个请求 http.GET() 会在
     *  tcpip_send_msg_wait_sem 上触发 Invalid mbox assert → abort → SW_RESET.
     *  改为每个请求都在自己的 {} 块中声明 HTTPClient, 用完析构
     *  + 块结尾 delay(150) 等 lwIP 内部 TIME_WAIT/回收 完成,
     *  彻底隔离状态, 不再崩溃.
     * ==============================================================
     *
     * URL 使用栈上定长 char[] + snprintf 拼接, 避免多次 String("a")+b+c
     * 在堆内产生大量临时碎片, 触发 lwIP 内存不足 → Invalid mbox assert */
    char url_buf[256];
    char buf[32], buf2[32];
    bool wx_ok = false;

    /* 1. 实况天气 (text, code, temperature) */
    {
        HTTPClient http;
        snprintf(url_buf, sizeof(url_buf),
                 "http://api.seniverse.com/v3/weather/now.json"
                 "?key=%s&location=%s&language=zh-Hans&unit=c",
                 g_cfg.api_key, g_cfg.city);
        Serial.printf("[WX] GET now... loc=%s key=%.6s\r\n", g_cfg.city, g_cfg.api_key);
        printf("[WX] n1: http.begin()\r\n"); Serial.flush();
        bool bok = http.begin(url_buf);
        http.setTimeout(10000);   /* 10s 超时, 默认 5s 有时不够 */
        printf("[WX] n2: begin ret=%d\r\n", (int)bok); Serial.flush();
        if (!bok) {
            printf("[WX] now FAIL begin\r\n");
        } else {
            printf("[WX] n3: http.GET()\r\n"); Serial.flush();
            int code = http.GET();
            printf("[WX] n4: GET code=%d (%s)\r\n", code,
                   code < 0 ? http_err_str(code) : "HTTP");
            Serial.flush();
            if (code == 200) {
                printf("[WX] n5: getString()\r\n"); Serial.flush();
                String body = http.getString();
                printf("[WX] n6: body len=%u\r\n", (unsigned)body.length()); Serial.flush();
                if (json_str(body, "text", buf, sizeof(buf)))
                    strlcpy(g_virt_wx.weather_cn, buf, sizeof(g_virt_wx.weather_cn));
                if (json_str(body, "code", buf, sizeof(buf)))
                    strlcpy(g_virt_wx.wx_code, buf, sizeof(g_virt_wx.wx_code));
                g_virt_wx.temp_cur = json_int(body, "temperature");
                /* 实况风向风速 (JSON有wind_direction/wind_scale) */
                if (json_str(body, "wind_direction", buf, sizeof(buf))) {
                    strlcpy(g_virt_wx.wind_direction, buf, sizeof(g_virt_wx.wind_direction));
                    snprintf(g_virt_wx.wind, sizeof(g_virt_wx.wind), "%s风", buf);
                }
                if (json_str(body, "wind_scale", buf, sizeof(buf))) {
                    strlcpy(g_virt_wx.wind_speed, buf, sizeof(g_virt_wx.wind_speed));
                    /* 拼接"X级" */
                    if (strcmp(g_virt_wx.wind, "未知") != 0) {
                        char dir[16]; strlcpy(dir, g_virt_wx.wind, sizeof(dir));
                        snprintf(g_virt_wx.wind, sizeof(g_virt_wx.wind), "%s%s级", dir, buf);
                    }
                }
                Serial.printf("[WX] now: %s(code=%s) %dC %s\r\n",
                    g_virt_wx.weather_cn, g_virt_wx.wx_code,
                    g_virt_wx.temp_cur, g_virt_wx.wind);
                body = String();   /* 立即释放 body 内存 */
            } else {
                Serial.printf("[WX] now FAIL: %d\r\n", code);
                if (code > 0) { String eb = http.getString(); Serial.printf("[WX] body: %.120s\r\n", eb.c_str()); }
            }
            http.end();
            printf("[WX] n7: end done\r\n"); Serial.flush();
        }
    }
    /* 等上一个 TCP 连接的 TIME_WAIT/lwIP 回收完全, 避免状态污染 */
    delay(300);

    /* 2. 3 天预报 (text_day, code_day, text_night, code_night, high, low,
     *    wind_direction, wind_scale)
     * 每条 daily 含上述字段 1 组. 用 nth 提取 第 0/1/2 组的各个字段. */
    {
        HTTPClient http;
        snprintf(url_buf, sizeof(url_buf),
                 "http://api.seniverse.com/v3/weather/daily.json"
                 "?key=%s&location=%s&language=zh-Hans&unit=c&start=0&days=3",
                 g_cfg.api_key, g_cfg.city);
        Serial.println("[WX] GET daily...");
        printf("[WX] d1: http.begin()\r\n"); Serial.flush();
        bool bok = http.begin(url_buf);
        http.setTimeout(10000);
        printf("[WX] d2: begin ret=%d\r\n", (int)bok); Serial.flush();
        if (!bok) {
            printf("[WX] daily FAIL begin\r\n");
        } else {
            printf("[WX] d3: http.GET()\r\n"); Serial.flush();
            int code = http.GET();
            printf("[WX] d4: GET code=%d (%s)\r\n", code,
                   code < 0 ? http_err_str(code) : "HTTP");
            Serial.flush();
            if (code == 200) {
                printf("[WX] d5: getString()\r\n"); Serial.flush();
                String body = http.getString();
                printf("[WX] d6: body len=%u\r\n", (unsigned)body.length()); Serial.flush();
                static const char *fc_labels[3] = {"今天", "明天", NULL};
                static const char *weeknames[] = {"", "周日", "周一", "周二", "周三", "周四", "周五", "周六"};
                for (int d = 0; d < 3; d++) {
                    if (!json_str_nth(body, "text_day", d, buf, sizeof(buf))) break;
                    strlcpy(g_virt_fc[d].day_text, buf, sizeof(g_virt_fc[d].day_text));
                    json_str_nth(body, "code_day", d, buf, sizeof(buf));
                    strlcpy(g_virt_fc[d].day_code, buf, sizeof(g_virt_fc[d].day_code));
                    json_str_nth(body, "text_night", d, buf, sizeof(buf));
                    strlcpy(g_virt_fc[d].night_text, buf, sizeof(g_virt_fc[d].night_text));
                    json_str_nth(body, "code_night", d, buf, sizeof(buf));
                    strlcpy(g_virt_fc[d].night_code, buf, sizeof(g_virt_fc[d].night_code));

                    /* 高/低温: 用indexOf顺序查找 */
                    int search_from = 0;
                    for (int k = 0; k < d; k++) {
                        int p = body.indexOf("\"high\":", search_from);
                        if (p < 0) break;
                        search_from = p + 7;
                    }
                    int idx_high = body.indexOf("\"high\":", search_from);
                    int idx_low  = body.indexOf("\"low\":",  idx_high + 7);
                    if (idx_high >= 0) {
                        int h0 = idx_high + 7;
                        while (h0 < (int)body.length() && body[h0] == ' ') h0++;
                        if (body[h0] == '"') {
                            int h1 = body.indexOf('"', h0 + 1);
                            g_virt_fc[d].temp_hi = body.substring(h0 + 1, h1).toInt();
                        } else g_virt_fc[d].temp_hi = body.substring(h0, h0+10).toInt();
                    }
                    if (idx_low >= 0) {
                        int l0 = idx_low + 6;
                        while (l0 < (int)body.length() && body[l0] == ' ') l0++;
                        if (body[l0] == '"') {
                            int l1 = body.indexOf('"', l0 + 1);
                            g_virt_fc[d].temp_lo = body.substring(l0 + 1, l1).toInt();
                        } else g_virt_fc[d].temp_lo = body.substring(l0, l0+10).toInt();
                    }

                    /* 风向风力 */
                    if (json_str_nth(body, "wind_direction", d, buf, sizeof(buf)))
                        strlcpy(g_virt_fc[d].wind_direction, buf, sizeof(g_virt_fc[d].wind_direction));
                    if (json_str_nth(body, "wind_scale", d, buf, sizeof(buf)))
                        strlcpy(g_virt_fc[d].wind_speed, buf, sizeof(g_virt_fc[d].wind_speed));

                    /* weekday_cn */
                    if (d < 2) {
                        strlcpy(g_virt_fc[d].weekday_cn, fc_labels[d], sizeof(g_virt_fc[d].weekday_cn));
                    } else {
                        uint8_t wd = calc_weekday(g_virt_time.year, g_virt_time.month, g_virt_time.day);
                        wd = (wd + d) % 7; if (wd == 0) wd = 7;
                        strlcpy(g_virt_fc[d].weekday_cn, weeknames[wd], sizeof(g_virt_fc[d].weekday_cn));
                    }
                    Serial.printf("[WX] day%d: day=%s(%s) night=%s(%s) %d~%dC %s%s级\r\n", d,
                        g_virt_fc[d].day_text, g_virt_fc[d].day_code,
                        g_virt_fc[d].night_text, g_virt_fc[d].night_code,
                        g_virt_fc[d].temp_hi, g_virt_fc[d].temp_lo,
                        g_virt_fc[d].wind_direction, g_virt_fc[d].wind_speed);
                }
                /* 当前天的高低温柔入实况; 实况天气用day_text */
                g_virt_wx.temp_hi = g_virt_fc[0].temp_hi;
                g_virt_wx.temp_lo = g_virt_fc[0].temp_lo;
                body = String();   /* 立即释放 body 内存 */
            } else {
                Serial.printf("[WX] daily FAIL: %d\r\n", code);
                if (code > 0) { String eb = http.getString(); Serial.printf("[WX] body: %.120s\r\n", eb.c_str()); }
            }
            http.end();
            printf("[WX] d7: end done\r\n"); Serial.flush();
        }
    }
    delay(300);

    /* 3. 生活指数 (dressing, uv, travel, flu, sport) — 已移除 car_wash (心知无免费洗车权限)
     *    life/suggestion.json 返回: {"results":[{"suggestion":{
     *      "dressing":{"brief":"xxx"}, "uv":{...}, ...}}]} */
    {
        HTTPClient http;
        snprintf(url_buf, sizeof(url_buf),
                 "http://api.seniverse.com/v3/life/suggestion.json"
                 "?key=%s&location=%s&language=zh-Hans",
                 g_cfg.api_key, g_cfg.city);
        Serial.println("[WX] GET life...");
        printf("[WX] l1: http.begin()\r\n"); Serial.flush();
        bool bok = http.begin(url_buf);
        http.setTimeout(10000);
        printf("[WX] l2: begin ret=%d\r\n", (int)bok); Serial.flush();
        if (!bok) {
            printf("[WX] life FAIL begin\r\n");
        } else {
            printf("[WX] l3: http.GET()\r\n"); Serial.flush();
            int code = http.GET();
            printf("[WX] l4: GET code=%d (%s)\r\n", code,
                   code < 0 ? http_err_str(code) : "HTTP");
            Serial.flush();
            if (code == 200) {
                printf("[WX] l5: getString()\r\n"); Serial.flush();
                String body = http.getString();
                printf("[WX] l6: body len=%u\r\n", (unsigned)body.length()); Serial.flush();
                /* 每项 suggestion 的 JSON 结构:
                 * "dressing":{"brief":"薄款短袖","details":"..."}  — 没有等级数字字段
                 *  简化策略: 每项提取 "brief" 显示; 等级字段置空或用首字分类.
                 *  为保证等级字符, 用 1 字符从 brief 首字推断: 适宜=1/优=1/较弱=2/较不宜=3/不宜=4/热=5/冷=6. */
                struct { const char *key; char *lvl; char *brf; uint8_t lvl_sz; uint8_t brf_sz; } items[] = {
                    {"dressing",  g_virt_idx.dressing,  g_virt_idx.dressing_brief,  sizeof(g_virt_idx.dressing),  sizeof(g_virt_idx.dressing_brief)},
                    {"uv",        g_virt_idx.uv,        g_virt_idx.uv_brief,        sizeof(g_virt_idx.uv),        sizeof(g_virt_idx.uv_brief)},
                    {"travel",    g_virt_idx.travel,    g_virt_idx.travel_brief,    sizeof(g_virt_idx.travel),    sizeof(g_virt_idx.travel_brief)},
                    {"flu",       g_virt_idx.flu,       g_virt_idx.flu_brief,       sizeof(g_virt_idx.flu),       sizeof(g_virt_idx.flu_brief)},
                    {"sport",     g_virt_idx.sport,     g_virt_idx.sport_brief,     sizeof(g_virt_idx.sport),     sizeof(g_virt_idx.sport_brief)},
                };
                for (int i = 0; i < (int)(sizeof(items)/sizeof(items[0])); i++) {
                    /* brief = 每项 "brief" 值 */
                    String pat = String("\"") + items[i].key + "\":{\"brief\":\"";
                    int bi = body.indexOf(pat);
                    if (bi >= 0) {
                        bi += pat.length();
                        int bj = body.indexOf('"', bi);
                        if (bj > bi) {
                            String bs = body.substring(bi, bj);
                            strncpy(items[i].brf, bs.c_str(), items[i].brf_sz - 1);
                            items[i].brf[items[i].brf_sz - 1] = '\0';
                            /* 简要等级: 查关键词 */
                            char lvl = '3';   /* 默认 "中等/较适宜" */
                            if      (bs.indexOf("适宜") >= 0 || bs.indexOf("优") >= 0 || bs.indexOf("最弱") >= 0 || bs.indexOf("少发") >= 0) lvl = '1';
                            else if (bs.indexOf("较适宜") >= 0 || bs.indexOf("较弱") >= 0 || bs.indexOf("较易") >= 0) lvl = '2';
                            else if (bs.indexOf("较不宜") >= 0 || bs.indexOf("中等") >= 0 || bs.indexOf("一般") >= 0 || bs.indexOf("较强") >= 0) lvl = '3';
                            else if (bs.indexOf("不宜") >= 0 || bs.indexOf("差") >= 0 || bs.indexOf("很强") >= 0 || bs.indexOf("极易") >= 0) lvl = '4';
                            else if (bs.indexOf("炎热") >= 0 || bs.indexOf("很热") >= 0) lvl = '5';
                            else if (bs.indexOf("寒冷") >= 0 || bs.indexOf("很冷") >= 0) lvl = '6';
                            items[i].lvl[0] = lvl;
                            items[i].lvl[1] = '\0';
                        }
                    }
                }
                Serial.printf("[WX] life: 穿衣%s(%s) UV%s(%s) 旅游%s(%s) 感冒%s(%s) 运动%s(%s)\r\n",
                    g_virt_idx.dressing, g_virt_idx.dressing_brief,
                    g_virt_idx.uv, g_virt_idx.uv_brief,
                    g_virt_idx.travel, g_virt_idx.travel_brief,
                    g_virt_idx.flu, g_virt_idx.flu_brief,
                    g_virt_idx.sport, g_virt_idx.sport_brief);
                body = String();
            } else {
                Serial.printf("[WX] life FAIL: %d\r\n", code);
                if (code > 0) { String eb = http.getString(); Serial.printf("[WX] body: %.120s\r\n", eb.c_str()); }
            }
            http.end();
            printf("[WX] l7: end done\r\n"); Serial.flush();
        }
    }
    delay(300);

    wx_ok = true;
    printf("[WX] HTTP freed, heap=%u (largest=%u)\r\n",
           (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    return wx_ok;
}

/*---------- 安全读取电池电压 (WiFi 关→读 ADC→WiFi 恢复) ----------*/
/* ESP32 的 ADC2 (GPIO13 = ADC2_CH4) 与 WiFi 驱动共用硬件;
 * WiFi 未关闭时 analogRead 返回 0. 本函数在读取前强制关 WiFi,
 * 读取后按原状态自动恢复. 适用于任何时刻调用. */
static float Battery_Read_Safe(void)
{
    wifi_mode_t saved_mode = WiFi.getMode();
    bool was_connected = (WiFi.status() == WL_CONNECTED);
    bool restore_needed = false;
    String saved_ssid, saved_pass;
    if (saved_mode != WIFI_OFF) {
        saved_ssid = WiFi.SSID();
        saved_pass = WiFi.psk();
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        delay(5);                 /* 等待 WiFi 完全释放 ADC2 */
        restore_needed = true;
    }
    float v = Battery_Read();
    if (restore_needed) {
        WiFi.mode(saved_mode);
        if (was_connected && saved_ssid.length() > 0) {
            WiFi.begin(saved_ssid.c_str(), saved_pass.c_str());
            /* 连接异步, 不等待; 状态交由 WiFi.status() 自然刷新 */
        }
    }
    return v;
}

/*---------- 读取 SHT30 + 电池 填入 g_virt_env ----------*/
/* 调用前提: WiFi 已断开 (ADC2 与 WiFi 冲突, 必须先 WiFi.mode(WIFI_OFF)) */
static void env_read_sensors(void)
{
    float t, h;
    /* SHT30_Read / Battery_Read 内部各自管理 PWR_ON 开关电 */
    if (SHT30_Read(&t, &h)) {
        g_virt_env.temp_indoor = t;
        g_virt_env.humi_indoor = h;
    }
    g_virt_env.bat_v = Battery_Read();   /* WiFi 已关, ADC2 可用 */
}

/*---------- 串口命令处理 ----------*/
static uint32_t g_last_activity = 0;  /* 最后活动时间 (串口/按键) */
static String g_serial_buf;           /* 串口行缓冲, '!' 或 '\n' 结束 */

/* 前向声明: do_refresh / enter_light_sleep 定义在 setup 之前, 但 serial_handle 先用到 */
static void do_refresh(void);
static void enter_light_sleep(void);

static void serial_handle(void)
{
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '!' || c == '\n' || c == '\r') {
            g_serial_buf.trim();
            if (g_serial_buf.length() == 0) { g_serial_buf = ""; return; }
            g_last_activity = millis();
            String line = g_serial_buf;
            g_serial_buf = "";

            if      (line.startsWith("SSID=")) { strlcpy(g_cfg.wifi_ssid, line.c_str()+5, sizeof(g_cfg.wifi_ssid)); Serial.printf("[OK] SSID=%s\r\n", g_cfg.wifi_ssid); }
            else if (line.startsWith("PASS=")) { strlcpy(g_cfg.wifi_pass, line.c_str()+5, sizeof(g_cfg.wifi_pass)); Serial.println("[OK] PASS=***"); }
            else if (line.startsWith("KEY="))  { strlcpy(g_cfg.api_key,   line.c_str()+4, sizeof(g_cfg.api_key));   Serial.printf("[OK] KEY=%s\r\n", g_cfg.api_key); }
            else if (line.startsWith("CITY=")) {
                /* CITY=国标9位数字编码! (如南阳=101180701) 不在表中则报错无参考 */
                uint32_t code = (uint32_t)line.substring(5).toInt();
                const char *cn, *py;
                if (code == 0 || !city_lookup_code(code, &cn, &py)) {
                    Serial.printf("[ERR] CITY=%s\r\n", line.substring(5).c_str());
                } else {
                    strlcpy(g_cfg.city, py, sizeof(g_cfg.city));
                    strlcpy(g_city_cn, cn, sizeof(g_city_cn));
                    config_save();   /* 自动保存到NVS, 防止重启丢失 */
                    Serial.printf("[CFG] CITY=%s (loc=%s, saved)\r\n", g_city_cn, g_cfg.city);
                }
            }
            else if (line.startsWith("INT="))  {
                int v = line.substring(4).toInt();
                if (v >= 30 && v <= 1440) { g_cfg.refresh_interval = (uint16_t)v; Serial.printf("[OK] INT=%u min\r\n", g_cfg.refresh_interval); }
                else Serial.println("[ERR] INT range: 30-1440");
            }
            else if (line == "SAVE")  { config_save();   Serial.println("[OK] Saved"); }
            else if (line == "CFG?" || line == "?") {
                Serial.printf("[CFG] SSID=%s\r\n",   g_cfg.wifi_ssid);
                Serial.printf("[CFG] PASS=%s\r\n",   g_cfg.wifi_pass);
                Serial.printf("[CFG] KEY=%s\r\n",    g_cfg.api_key);
                Serial.printf("[CFG] CITY=%s\r\n",   g_city_cn);
                Serial.printf("[CFG] INT=%u min\r\n", g_cfg.refresh_interval);
                Serial.printf("[CFG] SYNC=%u\r\n",    g_cfg.rtc_auto_sync);
            }
            else if (line == "WIFI") { wifi_connect(); }
            else if (line == "NTP")  { ntp_sync_rtc(); }
            else if (line == "WX")   {
                if (!g_wifi_ok) wifi_connect();
                if (g_wifi_ok) weather_fetch();
            }
            else if (line == "RFSH") { Serial.println("[OK] Refreshing..."); do_refresh(); }
            else if (line == "RTC?") {
                DEV_Power_On(); delay(10);
                DEV_TIME t;
                if (RTC_Read(&t))
                    Serial.printf("[RTC] %04d-%02d-%02d %02d:%02d:%02d wday=%d\r\n",
                                  t.year, t.month, t.day, t.hour, t.min, t.sec, t.weekday);
                else Serial.println("[ERR] RTC read fail");
                DEV_Power_Off();
            }
            else if (line == "BAT?") { Serial.printf("[BAT] %.2fV\r\n", Battery_Read_Safe()); }
            else if (line == "SHT?") {
                float t, h;
                if (SHT30_Read(&t, &h)) Serial.printf("[SHT] T=%.1fC H=%.1f%%\r\n", t, h);
                else Serial.println("[ERR] SHT30 fail");
            }
            else if (line == "SLEEP") { Serial.println("[OK] Sleep now"); Serial.flush(); delay(100); enter_light_sleep(); }
            else if (line == "HELP") {
                Serial.println("\r\n===== 串口指令帮助 (默认城市=南阳 101180701) =====");
                Serial.println("SSID=x!                     设置WiFi名称 (默认ESP)");
                Serial.println("PASS=x!                     设置WiFi密码 (默认12345678)");
                Serial.println("KEY=x!                      设置心知天气API私钥");
                Serial.println("CITY=<9位编码>!             设置城市(国标9位数字, 如101180701=南阳)");
                Serial.println("INT=<n>!                    设置刷新间隔(30-1440分钟, 默认30)");
                Serial.println("SAVE!                       保存当前配置到NVS");
                Serial.println("CFG?!                       查询当前所有配置 (CITY显示中文名)");
                Serial.println("WIFI!                       立即连接WiFi(使用配置)");
                Serial.println("NTP!                        立即执行NTP校时");
                Serial.println("WX!                         立即拉取实况/预报/生活指数");
                Serial.println("RFSH!                       完整刷新屏幕(RTC+WiFi+天气+渲染)");
                Serial.println("SLEEP!                      立即进入轻睡眠");
                Serial.println("RTC?!                       读取DS3231当前时间");
                Serial.println("BAT?!                       读取电池电压(ADC2, 已处理WiFi冲突)");
                Serial.println("SHT?!                       读取SHT30温湿度(开PWR_ON后读)");
                Serial.println("HELP!                       打印本帮助");
                Serial.println("注: 查询类指令自动临时开PWR_ON, 用毕断电; 结果以[OK]/[ERR]/[CFG]开头");
                Serial.println("================================================\r\n");
            }
            else Serial.printf("[ERR] Unknown: %s (HELP!)\r\n", line.c_str());
            return;  /* 每次只处理一条指令 */
        } else {
            g_serial_buf += c;
            if (g_serial_buf.length() > 128) g_serial_buf = "";  /* 防溢出 */
        }
    }
}

/*========================== 绘图辅助 ==========================*/

/* 简化 "画一条 1px 水平线" */
static inline void hline(uint16_t x0, uint16_t x1, uint16_t y, UWORD color)
{
    Paint_DrawLine(x0, y, x1, y, color, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
}
static inline void vline(uint16_t x, uint16_t y0, uint16_t y1, UWORD color)
{
    Paint_DrawLine(x, y0, x, y1, color, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
}

/*====== 7段数码管模拟显示 ======*/
static void draw_7seg_digit(uint16_t x, uint16_t y, uint8_t d,
                            uint16_t w, uint16_t h, uint8_t t, UWORD color)
{
    /* 段映射: bit0=a(上横) bit1=b(右上竖) bit2=c(右下竖) bit3=d(下横)
              bit4=e(左下竖) bit5=f(左上竖) bit6=g(中横) */
    static const uint8_t seg[10] = {
        0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F
    };
    uint8_t s = seg[d % 10];
    uint16_t x1 = x + w - 1;
    uint16_t y1 = y + h - 1;
    uint16_t ym = y + h / 2;           /* 中线 */
    uint16_t ht = t / 2;               /* 半粗 */
    if (s & 0x01) Paint_DrawRectangle(x+t,  y,      x1-t,  y+t-1,     color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* a */
    if (s & 0x02) Paint_DrawRectangle(x1-t+1,y+t,   x1,    ym-ht,     color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* b */
    if (s & 0x04) Paint_DrawRectangle(x1-t+1,ym+ht, x1,    y1-t,      color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* c */
    if (s & 0x08) Paint_DrawRectangle(x+t,  y1-t+1, x1-t,  y1,        color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* d */
    if (s & 0x10) Paint_DrawRectangle(x,    ym+ht,  x+t-1, y1-t,      color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* e */
    if (s & 0x20) Paint_DrawRectangle(x,    y+t,    x+t-1, ym-ht,     color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* f */
    if (s & 0x40) Paint_DrawRectangle(x+t,  ym-ht,  x1-t,  ym+ht,     color, DOT_PIXEL_1X1, DRAW_FILL_FULL); /* g */
}

/* 数码管时间 HH:MM, 白底黑字 */
static void draw_7seg_time(uint16_t x, uint16_t y, uint8_t hh, uint8_t mm)
{
    const uint16_t dw = 26, dh = 46, dt = 6, gap = 4, cw = 12;
    uint16_t total_w = 4*dw + 3*gap + cw;
    UWORD col = BLACK;
    draw_7seg_digit(x,                    y, hh/10, dw, dh, dt, col);
    draw_7seg_digit(x+(dw+gap),           y, hh%10, dw, dh, dt, col);
    /* 冒号: 两个黑点 */
    uint16_t cx = x + 2*(dw+gap);
    Paint_DrawRectangle(cx+3, y+dh/4-3,   cx+dt+2, y+dh/4+2,  col, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    Paint_DrawRectangle(cx+3, y+3*dh/4-3, cx+dt+2, y+3*dh/4+2,col, DOT_PIXEL_1X1, DRAW_FILL_FULL);
    draw_7seg_digit(cx+cw,                y, mm/10, dw, dh, dt, col);
    draw_7seg_digit(cx+cw+(dw+gap),       y, mm%10, dw, dh, dt, col);
}

/*========================== 顶栏 960 x 80 ==========================*/
/*  布局:
 *    [左]  大日期 "8月11日" + 小字 "2026 丙午年 周二"
 *    [中]  城市 "杭州" + 天气 "多云转晴"
 *    [右]  电压 4.05V / 室温 27.8°C / 湿度 62% / 时间 10:28
 *  顶栏底部分隔线(黑)
 */
static void draw_topbar_v2(void)
{
    Paint_ClearWindows(0, TOPBAR_Y0, SCREEN_W - 1, TOPBAR_Y1, WHITE);

    /*----- 左: 大日期 "8月11日" -----*/
    uint16_t x = 16, y = 10;
    Paint_DrawNum(x, y, g_virt_time.month, &Font24, BLACK, WHITE);
    x += (g_virt_time.month >= 10 ? 2 : 1) * Font24.Width;
    Paint_DrawString_CN(x, y + 6, "月", &Font12CN, BLACK, WHITE);
    x += Font12CN.Width;
    Paint_DrawNum(x, y, g_virt_time.day, &Font24, BLACK, WHITE);
    x += (g_virt_time.day >= 10 ? 2 : 1) * Font24.Width;
    Paint_DrawString_CN(x, y + 6, "日", &Font12CN, BLACK, WHITE);

    /*----- 左下: 年份 2026 / 丙午年 / 周几 -----*/
    x = 16; y = 10 + Font24.Height + 8;
    Paint_DrawNum(x, y, g_virt_time.year, &Font16, BLACK, WHITE);
    x += 4 * Font16.Width;
    Paint_DrawString_CN(x, y, g_virt_lunar.ganzhi, &Font12CN, BLACK, WHITE);
    x += 2 * Font12CN.Width;  /* 2 汉字 */
    Paint_DrawString_CN(x, y, "年 ", &Font12CN, BLACK, WHITE);
    x += Font12CN.Width + Font12CN.Width;
    static const char *weeknames[] = {
        "", "周日", "周一", "周二", "周三", "周四", "周五", "周六"
    };
    UWORD wcolor = (g_virt_time.weekday == 1 || g_virt_time.weekday == 7) ? RED : BLACK;
    Paint_DrawString_CN(x, y, weeknames[g_virt_time.weekday], &Font12CN, wcolor, WHITE);

    /*----- 中: 城市 (g_city_cn) + 天气 -----*/
    x = 460; y = 10;
    Paint_DrawString_CN(x, y, g_city_cn, &Font12CN, BLACK, WHITE);
    {
        int cn_len_utf8 = strlen(g_city_cn);
        int cn_chars = cn_len_utf8 / 3;
        if (cn_chars < 2) cn_chars = 2;
        x += cn_chars * Font12CN.Width;
    }
    x += 16;
    Paint_DrawString_CN(x, y, g_virt_wx.weather_cn, &Font12CN, RED, WHITE);

    /*----- 右: 数码管时钟 + 电池图标 + 电压 -----*/
    /* 数码管时钟 (黑底黄字, 左移20px) */
    draw_7seg_time(720, 12, g_virt_time.hour, g_virt_time.minute);

    /* 电池图标 + 电压 (右上角, 图标与电压同宽) */
    {
        char vbuf[16];
        UWORD vc = (g_virt_env.bat_v < 3.5f) ? RED : BLACK;
        if (g_virt_env.bat_v <= 0.0f) {
            strlcpy(vbuf, "--", sizeof(vbuf));
        } else {
            snprintf(vbuf, sizeof(vbuf), "%d.%02dV", (int)g_virt_env.bat_v,
                     (int)((g_virt_env.bat_v - (int)g_virt_env.bat_v) * 100));
        }
        uint16_t vw = (uint16_t)strlen(vbuf) * Font12.Width;  /* 电压文字像素宽 */
        uint16_t icon_w = vw;                                 /* 图标宽度=电压宽度 */
        uint16_t bx2 = 955 - vw - 3;  /* 右对齐到955, 留3px给终端 */
        uint16_t by2 = 8;
        /* 电池图标框 */
        Paint_DrawRectangle(bx2, by2, bx2 + icon_w - 1, by2 + 16, BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
        Paint_DrawRectangle(bx2 + icon_w, by2 + 4, bx2 + icon_w + 2, by2 + 12, BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
        /* 电量填充 */
        float pct = (g_virt_env.bat_v - 3.3f) / (4.2f - 3.3f);
        if (pct < 0) pct = 0; if (pct > 1) pct = 1;
        uint16_t fw = (uint16_t)((icon_w - 4) * pct);
        if (fw > 0) {
            UWORD bc = (g_virt_env.bat_v < 3.5f) ? RED : BLACK;
            Paint_DrawRectangle(bx2 + 2, by2 + 2, bx2 + 2 + fw - 1, by2 + 14, bc, DOT_PIXEL_1X1, DRAW_FILL_FULL);
        }
        /* 电压文字 (图标下方, 右对齐) */
        Paint_DrawString_EN(bx2, by2 + 18, vbuf, &Font12, vc, WHITE);
    }

    /*----- 顶栏底部分隔线 (黑 1px) -----*/
    hline(0, SCREEN_W - 1, TOPBAR_Y1, BLACK);
    /* 左右分隔竖线 (天气面板 x=WX_X0 从上拉到下, 这里只拉顶栏) */
    vline(WX_X0, TOPBAR_Y0, TOPBAR_Y1, BLACK);
}

/*========================== 月历 (0,80..639,639) ==========================
 * 输入: 阳历年/月/日 + 星期(1=周日..7=周六) + 农历年/月/日(今天)
 * 函数自己换算本月每天农历并绘制 */
static void draw_calendar(uint16_t s_year, uint8_t s_month, uint8_t s_day,
                          uint8_t  weekday,
                          uint16_t l_year, uint8_t l_month, uint8_t l_day)
{
    CalCell cells[42];
    uint8_t fwd = first_weekday_of_month(s_year, s_month);  /* 1=周日 对应 idx0 */
    uint8_t dm  = days_in_month(s_year, s_month);
    uint8_t  m_prev  = (s_month == 1) ? 12 : (s_month - 1);
    uint16_t y_prev  = (s_month == 1) ? (s_year - 1) : s_year;
    uint8_t dm_prev  = days_in_month(y_prev, m_prev);
    uint8_t  m_next  = (s_month == 12) ? 1 : (s_month + 1);
    uint16_t y_next  = (s_month == 12) ? (s_year + 1) : s_year;

    /* 初始化 42 格 */
    for (int i = 0; i < 42; i++) {
        cells[i].day = 0;
        cells[i].month_cur = 0;
        cells[i].is_today = 0;
        cells[i].is_weekend = (i % 7 == 0) || (i % 7 == 6);   /* 列0(日)/6(六) */
        cells[i].lunar[0] = '\0';
        cells[i].lunar_color = BLACK;
    }
    /* 上月末尾: 填阳历日 + 农历 */
    for (int j = 0; j < fwd - 1; j++) {
        int idx = (fwd - 2) - j;
        uint8_t pd = dm_prev - j;
        cells[idx].day = pd;
        cells[idx].month_cur = 0;
        lunar_label_for_day(y_prev, m_prev, pd,
                            cells[idx].lunar, sizeof(cells[idx].lunar));
        cells[idx].lunar_color = BLACK;
    }
    /* 本月: 每天换算农历, 初一显示月名; 节气/节日优先覆盖 */
    for (uint8_t d = 1; d <= dm; d++) {
        int idx = (fwd - 1) + (d - 1);
        cells[idx].day = d;
        cells[idx].month_cur = 1;
        cells[idx].is_today = (d == s_day);

        lunar_label_for_day(s_year, s_month, d,
                            cells[idx].lunar, sizeof(cells[idx].lunar));
        cells[idx].lunar_color = BLACK;

        /* 节气(黄)/节日(红) 示意, 后续精确计算 */
        if      (d == 7)  { snprintf(cells[idx].lunar, sizeof(cells[idx].lunar), "立秋"); cells[idx].lunar_color = YELLOW; }
        else if (d == 23) { snprintf(cells[idx].lunar, sizeof(cells[idx].lunar), "处暑"); cells[idx].lunar_color = YELLOW; }
        else if (d == 1)  { snprintf(cells[idx].lunar, sizeof(cells[idx].lunar), "建军"); cells[idx].lunar_color = RED; }    /* 虚拟节日 */
        else if (d == 28) { snprintf(cells[idx].lunar, sizeof(cells[idx].lunar), "中秋"); cells[idx].lunar_color = RED; }    /* 虚拟节日 */
    }
    /* 下月开头: 填阳历日 + 农历 */
    uint8_t nd = 1;
    for (int i = (fwd - 1 + dm); i < 42; i++) {
        cells[i].day = nd;
        cells[i].month_cur = 0;
        lunar_label_for_day(y_next, m_next, nd,
                            cells[i].lunar, sizeof(cells[i].lunar));
        cells[i].lunar_color = BLACK;
        nd++;
    }
    (void)weekday; (void)l_day;  /* 星期/今日农历日由内部换算, 入参仅作校验用 */

    /* ---- 绘制 ---- */
    Paint_ClearWindows(CAL_X0, CAL_Y0, CAL_X1, CAL_Y1, WHITE);

    /* 月历标题: "2026 年 8 月" 居中 + 副标题 "丙午年 六月" */
    uint16_t y = CAL_Y0 + 6;
    uint8_t month_digits = (s_month >= 10) ? 2 : 1;
    uint16_t tw = 4 * Font24.Width + Font12CN.Width + 10
                + month_digits * Font24.Width + Font12CN.Width;
    uint16_t cx = (CAL_X0 + CAL_X1) / 2 - tw / 2;
    uint16_t x = cx;
    Paint_DrawNum(x, y, s_year, &Font24, BLACK, WHITE); x += 4 * Font24.Width;
    Paint_DrawString_CN(x, y + 6, "年", &Font12CN, BLACK, WHITE); x += Font12CN.Width; x += 10;
    Paint_DrawNum(x, y, s_month, &Font24, RED, WHITE);
    x += month_digits * Font24.Width;
    Paint_DrawString_CN(x, y + 6, "月", &Font12CN, RED, WHITE);

    /* 标题右侧副标题: 农历年月 "丙午年 六月" (用入参 l_year/l_month) */
    {
        const char *gz  = lunar_ganzhi_str(l_year);          /* "丙午" */
        const char *lmon = lunar_month_cn_str(l_month, 0);    /* "六月" */
        char sub[20];
        snprintf(sub, sizeof(sub), "%s年 %s", gz, lmon);
        uint16_t sw = (uint16_t)(strlen(sub) / 3) * Font12CN.Width;
        uint16_t sx = CAL_X1 - 16 - sw;
        uint16_t sy = CAL_Y0 + 8;
        Paint_DrawString_CN(sx, sy, sub, &Font12CN, BLACK, WHITE);
    }

    hline(CAL_X0 + 16, CAL_X1 - 16, CAL_Y0 + CAL_TITLE_H - 4, BLACK);

    /* 星期栏: 日 一 二 三 四 五 六 (日/六 红色) */
    y = CAL_HEAD_Y0 + 8;
    static const char *wd_cn[] = {"日","一","二","三","四","五","六"};
    for (int col = 0; col < 7; col++) {
        uint16_t cw = (col == 6) ? (CAL_W - 6 * CAL_CELL_W) : CAL_CELL_W;
        UWORD color = (col == 0 || col == 6) ? RED : BLACK;
        uint16_t cell_x0 = CAL_X0 + col * CAL_CELL_W;
        uint16_t tx = cell_x0 + (cw - Font12CN.Width) / 2;
        Paint_DrawString_CN(tx, y, wd_cn[col], &Font12CN, color, WHITE);
    }
    hline(CAL_X0 + 8, CAL_X1 - 8, CAL_HEAD_Y0 + CAL_HEAD_H - 2, BLACK);

    /* 网格线 */
    for (int row = 0; row <= 6; row++) {
        uint16_t yy = CAL_GRID_Y0 + row * CAL_CELL_H;
        uint16_t last_y = CAL_GRID_Y0 + 6 * CAL_CELL_H;
        if (yy <= last_y) hline(CAL_X0 + 8, CAL_X1 - 8, yy, BLACK);
    }
    for (int col = 0; col <= 7; col++) {
        uint16_t xx = (col <= 6) ? (CAL_X0 + 8 + col * CAL_CELL_W) : (CAL_X1 - 8);
        vline(xx, CAL_GRID_Y0, CAL_GRID_Y0 + 6 * CAL_CELL_H, BLACK);
    }

    /* 单元格: 日期数字 + 农历 + 今日高亮 */
    for (int idx = 0; idx < 42; idx++) {
        int row = idx / 7, col = idx % 7;
        uint16_t cell_x0 = CAL_X0 + 8 + col * CAL_CELL_W + 1;
        uint16_t cell_y0 = CAL_GRID_Y0     + row * CAL_CELL_H + 1;
        uint16_t cell_x1 = (col < 6) ? (CAL_X0 + 8 + (col + 1) * CAL_CELL_W - 1) : (CAL_X1 - 8 - 1);
        uint16_t cell_y1 = CAL_GRID_Y0 + (row + 1) * CAL_CELL_H - 1;

        CalCell *c = &cells[idx];
        if (c->day == 0) continue;

        UWORD num_color;
        if (!c->month_cur)              num_color = YELLOW;
        else if (c->is_today)           num_color = RED;
        else if (c->is_weekend)         num_color = RED;
        else                            num_color = BLACK;

        Paint_DrawNum(cell_x0 + 8, cell_y0 + 4, c->day, &Font24, num_color, WHITE);

        /* 今天: 红粗框 + 黄内框 */
        if (c->is_today) {
            Paint_DrawRectangle(cell_x0 + 2, cell_y0 + 2, cell_x1 - 2, cell_y1 - 2,
                                RED, DOT_PIXEL_2X2, DRAW_FILL_EMPTY);
            Paint_DrawRectangle(cell_x0 + 5, cell_y0 + 5, cell_x1 - 5, cell_y1 - 5,
                                YELLOW, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
        }

        /* 农历/节气/节日 (右下角小字) */
        if (c->lunar[0] != '\0') {
            uint16_t lw = (uint16_t)strlen(c->lunar) / 3 * Font12CN.Width;
            uint16_t lx = cell_x1 - lw - 6;
            uint16_t ly = cell_y1 - Font12CN.Height - 4;
            Paint_DrawString_CN(lx, ly, c->lunar, &Font12CN, c->lunar_color, WHITE);
        }
    }
}

/*========================== 天气面板 (640,80..959,639) ==========================*/
/* 230 实况 + 3 * 110 = 560 预报 + 分隔线 = 总 560 */

/*====== 天气图标系统 (来自 ./图标/ 文件夹内 20 个 PNG/BMP, 统一转换为 50×50) ======*/

/* 图标索引 0~19 (共 20 个, 全部来自 ./图标/ 文件夹):
 * idx  0  晴                 idx 10  毛毛雨
 * idx  1  多云               idx 11  小雨
 * idx  2  少云/晴间多云       idx 12  中雨
 * idx  3  阴/浮尘/扬沙/沙尘   idx 13  大雨
 * idx  4  阵雨               idx 14  暴雨/大暴雨/特大暴雨
 * idx  5  雷阵雨             idx 15  冻雨
 * idx  6  雷暴               idx 16  小雪
 * idx  7  冰雹/雷阵雨伴冰雹   idx 17  中雪/阵雪/大雪
 * idx  8  阵性雨夹雪/雨夹雪转  idx 18  暴雪
 * idx  9  雨夹雪             idx 19  雾/霾  (雾.bmp)
 * 数据格式: 50x50 @ 2bit/pixel, 00=黑 01=白 (4色墨水屏黄/红暂未使用)
 * 单图标 13 字节/行 × 50 行 = 650 字节, 共 20×650 = 13000 字节 PROGMEM.
 * 转换脚本: convert_icons.py (单个图标) / rebuild_weather_icons.cpp (整文件)
 */

/* 心知天气 code → 图标索引 (0xFF=无匹配, 显示斜杠框) */
static uint8_t wx_code_to_icon(const char *code_str)
{
    if (!code_str || strcmp(code_str, "--") == 0) return 0xFF;
    int code = atoi(code_str);
    switch (code) {
        /* ===== 心知天气标准 code (新版, 详见官网) ===== */
        case 0:  return 0;   /* 晴 */
        case 1:  return 1;   /* 多云 */
        case 2:  return 2;   /* 少云 */
        case 3:  return 2;   /* 晴间多云 → 少云(代替) */
        case 4:  return 3;   /* 阴 */
        case 5:  return 4;   /* 阵雨 */
        case 6:  return 5;   /* 雷阵雨 */
        case 7:  return 7;   /* 雷阵雨伴有冰雹 → 冰雹 */
        case 8:  return 9;   /* 雨夹雪 */
        case 9:  return 11;  /* 小雨 */
        case 10: return 12;  /* 中雨 */
        case 11: return 13;  /* 大雨 */
        case 12: return 14;  /* 暴雨 */
        case 13: return 14;  /* 大暴雨 → 暴雨(代替) */
        case 14: return 14;  /* 特大暴雨 → 暴雨(代替) */
        case 15: return 15;  /* 冻雨 */
        case 16: return 8;   /* 小雨转雨夹雪 → 阵性雨夹雪 */
        case 17: return 17;  /* 阵雪 → 中雪(代替) */
        case 18: return 16;  /* 小雪 */
        case 19: return 17;  /* 中雪 */
        case 20: return 17;  /* 大雪 → 中雪(代替) */
        case 21: return 18;  /* 暴雪 (标准新版) */
        case 22: return 3;   /* 浮尘 → 阴(代替) */
        case 23: return 3;   /* 扬沙 → 阴(代替) */
        case 24: return 3;   /* 沙尘暴 → 阴(代替) */
        case 25: return 3;   /* 强沙尘暴 → 阴(代替) */
        case 30: return 19;  /* 霾 → 雾.bmp */
        case 31: return 19;  /* 雾 → 雾.bmp */
        case 33: return 6;   /* 雷暴 */
        /* ===== 旧版心知过程天气 code (兼容旧返回) =====
         * 注: 以下 code 与 新版沙尘/暴雪 编号冲突, 仅当 API 仍返回
         * 旧版过程天气码时命中, 就近映射到相近图标. */
        case 38: return 17;  /* 阵雪(旧码) → 中雪(代替) */
        case 26: return 16;  /* 小到中雪(旧码) → 小雪 */
        case 27: return 17;  /* 中到大雪(旧码) → 中雪 */
        case 28: return 18;  /* 大到暴雪(旧码) → 暴雪 */
        /* ===== 默认: 未定义 → 晴保底; 0xFF = 无数据对角斜杠 ===== */
        default: return 0xFF;
    }
}

/* 绘制天气图标: 优先 flash PROGMEM, 无数据画斜杠框
 * dx, dy: 左上角; size: 图标尺寸 (默认 50)
 * icon_idx: 0-24 或 0xFF=无数据 */
static void draw_wx_icon(uint16_t dx, uint16_t dy, uint8_t icon_idx, uint16_t size)
{
    if (icon_idx < WX_ICON_COUNT) {
        if (draw_wx_icon_flash(dx, dy, icon_idx, size)) return;
    }
    /* 无数据: 画框 + 对角斜杠 */
    Paint_DrawRectangle(dx, dy, dx + size - 1, dy + size - 1,
                        BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
    Paint_DrawLine(dx, dy, dx + size - 1, dy + size - 1,
                   BLACK, DOT_PIXEL_1X1, LINE_STYLE_SOLID);
}

/* 绘制天气实况区 (左右分栏: 左白天 右夜间, 2个50x50图标, 2组温度) */
#define WX_NOW_V2_H   158   /* 实况: 左右分栏白天/夜间 + 室内外温湿度 + 风向, 已移除空气质量 */
#define WX_FC_V2_H    94    /* 预报每天: 白天/夜间分栏, 含图标+温度+风向 */
#define WX_IDX_ROW_H  33    /* 生活指数每行高, 5项: 2+2+1(横跨) 共3行, 标题20 + 3*33=119, 区高120 */

static void draw_wx_now(uint16_t y0, uint16_t y1)
{
    uint16_t x0 = WX_X0, x1 = WX_X1;
    Paint_ClearWindows(x0, y0, x1, y1, WHITE);
    Paint_DrawRectangle(x0 + 4, y0 + 4, x1 - 4, y1 - 4, BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
    Paint_DrawString_CN(x0 + 12, y0 + 8, "实况天气", &Font12CN, BLACK, WHITE);

    char buf[16];
    uint16_t tx, ty;

    /* ===== 左右分栏: 计算中间竖线 ===== */
    uint16_t inner_x0 = x0 + 10;
    uint16_t inner_x1 = x1 - 10;
    uint16_t inner_w  = inner_x1 - inner_x0 + 1;
    uint16_t mid_x    = inner_x0 + inner_w / 2;   /* 中间竖线 */
    uint16_t col_w    = inner_w / 2 - 2;          /* 每栏宽度 */

    /* 用今天预报 (g_virt_fc[0]) 的白天/夜间代码区分白天、夜间天气 */
    const VirtForecast *fc0 = &g_virt_fc[0];

    /* ===== 顶部行: 昼/夜 标签 + 天气文字 ===== */
    ty = y0 + 28;
    /* 白天: "昼" + 白天天气文字 */
    Paint_DrawString_CN(inner_x0 + 4, ty, "昼", &Font12CN, RED, WHITE);
    tx = inner_x0 + 4 + Font12CN.Width + 2;
    if (fc0->day_text[0] != '\0') {
        Paint_DrawString_CN(tx, ty, fc0->day_text, &Font12CN, BLACK, WHITE);
    } else {
        Paint_DrawString_CN(tx, ty, g_virt_wx.weather_cn, &Font12CN, BLACK, WHITE);
    }
    /* 夜间: "夜" + 夜间天气文字 */
    Paint_DrawString_CN(mid_x + 4, ty, "夜", &Font12CN, BLACK, WHITE);
    tx = mid_x + 4 + Font12CN.Width + 2;
    if (fc0->night_text[0] != '\0') {
        Paint_DrawString_CN(tx, ty, fc0->night_text, &Font12CN, BLACK, WHITE);
    } else {
        Paint_DrawString_CN(tx, ty, g_virt_wx.weather_cn, &Font12CN, BLACK, WHITE);
    }

    /* ===== 图标行: 2个 50x50 ===== */
    uint16_t iy = ty + Font12CN.Height + 4;
    uint16_t icon_size = 50;
    uint8_t icon_day = wx_code_to_icon(fc0->day_code[0] ? fc0->day_code : g_virt_wx.wx_code);
    uint8_t icon_ngt = wx_code_to_icon(fc0->night_code[0] ? fc0->night_code : g_virt_wx.wx_code);
    uint16_t ix_d = inner_x0 + (col_w - icon_size) / 2;
    uint16_t ix_n = mid_x    + (col_w - icon_size) / 2;
    draw_wx_icon(ix_d, iy, icon_day, icon_size);
    draw_wx_icon(ix_n, iy, icon_ngt, icon_size);

    /* ===== 温度行: 白天高温(红大字) / 夜间低温(黑小字) ===== */
    uint16_t temp_y = iy + icon_size + 2;
    /* 白天: 实况温度 或 最高温 Font24 */
    tx = inner_x0 + 4;
    int t_day = (g_virt_wx.temp_cur > -100) ? g_virt_wx.temp_cur : fc0->temp_hi;
    if (t_day <= -100) {
        Paint_DrawString_EN(tx, temp_y, "--", &Font24, RED, WHITE);
    } else {
        Paint_DrawNum(tx, temp_y, t_day, &Font24, RED, WHITE);
        uint16_t tx2 = tx + ((t_day >= 10 || t_day <= -10) ? 2 : 1) * Font24.Width;
        Paint_DrawChar(tx2, temp_y - 4, 'o', &Font12, RED, WHITE);
        Paint_DrawChar(tx2 + Font12.Width, temp_y, 'C', &Font20, RED, WHITE);
    }
    /* 夜间: 最低温 Font20 黑色 */
    tx = mid_x + 4;
    int t_ngt = (fc0->temp_lo > -100) ? fc0->temp_lo : g_virt_wx.temp_lo;
    if (t_ngt <= -100) {
        Paint_DrawString_EN(tx, temp_y, "--", &Font20, BLACK, WHITE);
    } else {
        Paint_DrawNum(tx, temp_y, t_ngt, &Font20, BLACK, WHITE);
        uint16_t tx2 = tx + ((t_ngt >= 10 || t_ngt <= -10) ? 2 : 1) * Font20.Width;
        Paint_DrawChar(tx2, temp_y - 3, 'o', &Font8, BLACK, WHITE);
        Paint_DrawChar(tx2 + Font8.Width, temp_y + 2, 'C', &Font16, BLACK, WHITE);
    }

    /* ===== 中间竖线 (从标签行下到温度行底) ===== */
    vline(mid_x, ty - 2, temp_y + Font24.Height + 1, BLACK);

    /* ===== 室外温湿度 + 风向风力 (横跨两栏) ===== */
    tx = x0 + 14; ty = temp_y + Font24.Height + 8;
    Paint_DrawString_CN(tx, ty, "室外", &Font12CN, BLACK, WHITE); tx += 2 * Font12CN.Width + 6;
    /* 温度 */
    if (g_virt_wx.temp_cur <= -100) {
        Paint_DrawString_EN(tx, ty, "--", &Font12, RED, WHITE);
        tx += 2 * Font12.Width + 8;
    } else {
        snprintf(buf, sizeof(buf), "%dC", g_virt_wx.temp_cur);
        Paint_DrawString_EN(tx, ty, buf, &Font12, RED, WHITE);
        Paint_DrawChar(tx + (uint16_t)strlen(buf)*Font12.Width - Font12.Width, ty - 3, 'o', &Font8, WHITE, RED);
        tx += (uint16_t)strlen(buf) * Font12.Width + 8;
    }
    /* 湿度 */
    Paint_DrawString_CN(tx, ty, "湿", &Font12CN, BLACK, WHITE); tx += Font12CN.Width;
    if (g_virt_wx.humidity == 0) {
        Paint_DrawString_EN(tx, ty, "--", &Font12, BLACK, WHITE);
        tx += 2 * Font12.Width + 8;
    } else {
        snprintf(buf, sizeof(buf), "%d%%", g_virt_wx.humidity);
        Paint_DrawString_EN(tx, ty, buf, &Font12, BLACK, WHITE);
        tx += (uint16_t)strlen(buf) * Font12.Width + 8;
    }
    /* 风向风力 */
    Paint_DrawString_CN(tx, ty, g_virt_wx.wind_direction, &Font12CN, BLACK, WHITE);
    tx += (uint16_t)strlen(g_virt_wx.wind_direction)/3 * Font12CN.Width;
    Paint_DrawString_EN(tx, ty, g_virt_wx.wind_speed, &Font12, BLACK, WHITE);
    if (strcmp(g_virt_wx.wind_speed, "--") != 0) {
        tx += (uint16_t)strlen(g_virt_wx.wind_speed) * Font12.Width;
        Paint_DrawString_CN(tx, ty, "级", &Font12CN, BLACK, WHITE);
    }

    /* 室内温湿度 (SHT30) */
    tx = x0 + 14; ty += Font12CN.Height + 6;
    Paint_DrawString_CN(tx, ty, "室内", &Font12CN, BLACK, WHITE); tx += 2 * Font12CN.Width + 6;
    if (g_virt_env.temp_indoor <= 0.0f) {
        Paint_DrawString_EN(tx, ty, "--", &Font12, RED, WHITE);
        tx += 2 * Font12.Width + 8;
    } else {
        int ti_i = (int)g_virt_env.temp_indoor;
        int ti_d = (int)((g_virt_env.temp_indoor - ti_i) * 10);
        snprintf(buf, sizeof(buf), "%d.%dC", ti_i, ti_d);
        Paint_DrawString_EN(tx, ty, buf, &Font12, RED, WHITE);
        Paint_DrawChar(tx + (uint16_t)strlen(buf)*Font12.Width - Font12.Width, ty - 3, 'o', &Font8, WHITE, RED);
        tx += (uint16_t)strlen(buf) * Font12.Width + 8;
    }
    Paint_DrawString_CN(tx, ty, "湿", &Font12CN, BLACK, WHITE); tx += Font12CN.Width;
    if (g_virt_env.humi_indoor <= 0.0f) {
        Paint_DrawString_EN(tx, ty, "--", &Font12, BLACK, WHITE);
    } else {
        snprintf(buf, sizeof(buf), "%d%%", (int)g_virt_env.humi_indoor);
        Paint_DrawString_EN(tx, ty, buf, &Font12, BLACK, WHITE);
    }
}

/* 等级颜色映射: 1(优/宜)→YELLOW, 2→BLACK, 3→BLACK, 4→RED, 5→RED, 6→RED */
static UWORD level_color(char lv)
{
    if (lv == '1') return YELLOW;
    if (lv >= '4') return RED;
    return BLACK;
}

/* 绘制 1 天预报 (左右两栏 + 中间竖线分隔: 左白天 右夜间, 每栏独立 文字/图标/温度)
 * 预报框 宽 WX_W≈320 高 WX_FC_V2_H=94
 * 上左/上右角显示"周几"
 * 两栏中间画竖线分隔白天/夜间
 */
static void draw_wx_forecast_day(uint16_t y0, uint16_t y1, const VirtForecast *fc)
{
    uint16_t x0 = WX_X0, x1 = WX_X1;
    Paint_ClearWindows(x0, y0, x1, y1, WHITE);
    Paint_DrawRectangle(x0 + 4, y0 + 2, x1 - 4, y1 - 2, BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);

    uint16_t inner_x0 = x0 + 6;
    uint16_t inner_x1 = x1 - 6;
    uint16_t inner_w  = inner_x1 - inner_x0 + 1;
    uint16_t mid_x    = inner_x0 + inner_w / 2;   /* 中间分隔竖线 */
    uint16_t col_w    = inner_w / 2 - 1;          /* 每栏宽 */

    /* 顶部: 标题 "今天/明天/后天" (左上角/右上角居中栏) */
    uint16_t ty0 = y0 + 2;
    uint16_t tlw = (uint16_t)strlen(fc->weekday_cn)/3 * Font12CN.Width;
    Paint_DrawString_CN(inner_x0 + (col_w - tlw)/2, ty0, fc->weekday_cn, &Font12CN, BLACK, WHITE);
    Paint_DrawString_CN(mid_x + 2 + (col_w - tlw)/2, ty0, fc->weekday_cn, &Font12CN, BLACK, WHITE);

    /* 白天标题 "昼" + 天气文字 */
    uint16_t row_y = ty0 + Font12CN.Height;
    Paint_DrawString_CN(inner_x0 + 4, row_y, "昼", &Font12CN, RED, WHITE);
    Paint_DrawString_CN(inner_x0 + 4 + Font12CN.Width + 2, row_y, fc->day_text, &Font12CN, BLACK, WHITE);

    /* 夜间标题 "夜" + 天气文字 */
    Paint_DrawString_CN(mid_x + 2 + 4, row_y, "夜", &Font12CN, BLACK, WHITE);
    Paint_DrawString_CN(mid_x + 2 + 4 + Font12CN.Width + 2, row_y, fc->night_text, &Font12CN, BLACK, WHITE);

    /* 图标 (32×32, 白天代码/夜间代码, 缩放自50×50) */
    uint16_t icon_size = 32;
    uint16_t icon_y = row_y + Font12CN.Height + 1;
    uint8_t icon_day = wx_code_to_icon(fc->day_code);
    uint8_t icon_ngt = wx_code_to_icon(fc->night_code);
    uint16_t ix_d = inner_x0 + (col_w - icon_size)/2;
    uint16_t ix_n = mid_x   + 2 + (col_w - icon_size)/2;
    draw_wx_icon(ix_d, icon_y, icon_day, icon_size);
    draw_wx_icon(ix_n, icon_y, icon_ngt, icon_size);

    /* 温度行 (图标下方) 高温 RED 低温 BLACK */
    char buf[8];
    uint16_t temp_y = icon_y + icon_size + 1;
    uint16_t tx_d = inner_x0 + 4;
    uint16_t tx_n = mid_x   + 2 + 4;
    if (fc->temp_hi <= -100) {
        Paint_DrawString_EN(tx_d, temp_y, "--", &Font16, RED, WHITE);
    } else {
        snprintf(buf, sizeof(buf), "%d", fc->temp_hi);
        Paint_DrawString_EN(tx_d, temp_y, buf, &Font16, RED, WHITE);
        tx_d += (uint16_t)strlen(buf) * Font16.Width;
        Paint_DrawChar(tx_d, temp_y - 2, 'o', &Font8, RED, WHITE);
        Paint_DrawChar(tx_d + Font8.Width, temp_y + 1, 'C', &Font12, RED, WHITE);
    }
    if (fc->temp_lo <= -100) {
        Paint_DrawString_EN(tx_n, temp_y, "--", &Font16, BLACK, WHITE);
    } else {
        snprintf(buf, sizeof(buf), "%d", fc->temp_lo);
        Paint_DrawString_EN(tx_n, temp_y, buf, &Font16, BLACK, WHITE);
        tx_n += (uint16_t)strlen(buf) * Font16.Width;
        Paint_DrawChar(tx_n, temp_y - 2, 'o', &Font8, BLACK, WHITE);
        Paint_DrawChar(tx_n + Font8.Width, temp_y + 1, 'C', &Font12, BLACK, WHITE);
    }

    /* 中间竖线 (分隔白天/夜间, 从标题下到框内底) */
    vline(mid_x, ty0 + Font12CN.Height - 1, y1 - 3, BLACK);

    /* 底部: 风向 + 风力(白底黑边红字标签) + 级 (横跨两栏, 居中) */
    uint16_t wy = y1 - Font12CN.Height - 2;
    uint16_t wx0 = inner_x0 + 2;
    Paint_DrawString_CN(wx0, wy, fc->wind_direction, &Font12CN, BLACK, WHITE);
    wx0 += (uint16_t)strlen(fc->wind_direction)/3 * Font12CN.Width + 2;
    if (strcmp(fc->wind_speed, "--") != 0) {
        uint8_t wn = (uint8_t)strlen(fc->wind_speed);
        uint16_t bw = wn * Font12.Width + 4;
        uint16_t bh = Font12.Height + 2;
        Paint_DrawRectangle(wx0, wy - 1, wx0 + bw - 1, wy + bh - 2,
                            BLACK, DOT_PIXEL_1X1, DRAW_FILL_FULL);
        Paint_DrawRectangle(wx0 + 1, wy, wx0 + bw - 2, wy + bh - 3,
                            WHITE, DOT_PIXEL_1X1, DRAW_FILL_FULL);
        Paint_DrawString_EN(wx0 + 2, wy, fc->wind_speed, &Font12, RED, WHITE);
        wx0 += bw + 1;
        Paint_DrawString_CN(wx0, wy, "级", &Font12CN, BLACK, WHITE);
    }
}

/* 5 项生活指数: 2列 × 2行 = 4项, 第5项横跨两列居中 (第3行)
 * 顺序: 行0 穿衣 / 紫外线; 行1 旅游 / 感冒; 行2 运动(横跨)
 * 每项: 名称 + 数字等级 + 5段长条(红点标当前位置) + brief提示
 * 区高: 标题20 + 3行×WX_IDX_ROW_H(33) = 119 ≤ 生活指数区高120, 外框不超 */
static void draw_wx_life_index(uint16_t y0, uint16_t y1)
{
    uint16_t x0 = WX_X0, x1 = WX_X1;
    Paint_ClearWindows(x0, y0, x1, y1, WHITE);
    Paint_DrawRectangle(x0 + 4, y0 + 2, x1 - 4, y1 - 2, BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
    Paint_DrawString_CN(x0 + 10, y0 + 6, "生活指数", &Font12CN, BLACK, WHITE);

    /* 5 项: 前 4 项 2×2, 第 5 项(运动) 横跨居中 */
    struct { const char *name; const char *lv; const char *brf; bool span; } items[5] = {
        {"穿衣",   g_virt_idx.dressing, g_virt_idx.dressing_brief, false},
        {"紫外线", g_virt_idx.uv,       g_virt_idx.uv_brief,       false},
        {"旅游",   g_virt_idx.travel,   g_virt_idx.travel_brief,   false},
        {"感冒",   g_virt_idx.flu,      g_virt_idx.flu_brief,      false},
        {"运动",   g_virt_idx.sport,    g_virt_idx.sport_brief,    true},  /* 横跨两列, 居中 */
    };
    uint16_t grid_y0 = y0 + 20;
    /* 长条参数: 5段, 每段宽8px, 间距1px, 高6px */
    const uint8_t seg_w = 8, seg_gap = 1, seg_h = 6, seg_n = 5;
    uint16_t col_w = 156;  /* 每列宽 (与原布局对齐, 右列不会挤压外框) */
    for (int i = 0; i < 5; i++) {
        uint16_t cx, cy;
        if (!items[i].span) {
            /* 2列布局: 前4项 i=0~3 → row = i/2, col = i%2 */
            int row = i / 2, col = i % 2;
            cx = x0 + 10 + col * col_w;
            cy = grid_y0 + row * WX_IDX_ROW_H;
        } else {
            /* 横跨: 第5项 i=4 → row=2, 水平居中于内框 */
            uint16_t inner_w = (x1 - 4) - (x0 + 10) + 1;
            uint16_t item_w = (uint16_t)strlen(items[i].name)/3 * Font12CN.Width  /* 名称 */
                            + Font12.Width + 4                                     /* 等级 */
                            + seg_n * (seg_w + seg_gap)                            /* 长条 */
                            + 4;                                                   /* 留空 */
            cx = x0 + 10 + (inner_w - item_w) / 2;
            cy = grid_y0 + 2 * WX_IDX_ROW_H;
        }

        /* 名称 */
        Paint_DrawString_CN(cx, cy, items[i].name, &Font12CN, BLACK, WHITE);
        uint16_t nx = cx + (uint16_t)strlen(items[i].name)/3 * Font12CN.Width + 4;

        /* 等级数字 (带颜色, 0=无数据显示"--") */
        int lv_int = items[i].lv[0] - '0';
        bool no_data = (lv_int < 1 || lv_int > 5);
        if (no_data) {
            Paint_DrawString_EN(nx, cy, "--", &Font12, BLACK, WHITE);
        } else {
            UWORD lc = level_color(items[i].lv[0]);
            Paint_DrawString_EN(nx, cy, items[i].lv, &Font12, lc, WHITE);
        }
        nx += Font12.Width + 4;

        /* 5段长条: 已达到的段填色, 未达到的画空框 (无数据时全空) */
        if (lv_int < 1) lv_int = 0;
        if (lv_int > 5) lv_int = 0;
        uint16_t bar_y = cy + 2;
        for (int s = 0; s < seg_n; s++) {
            uint16_t sx0 = nx + s * (seg_w + seg_gap);
            uint16_t sx1 = sx0 + seg_w - 1;
            uint16_t sy1 = bar_y + seg_h - 1;
            if (s < lv_int) {
                /* 已达到: 实心填充 (低等级黄, 高等级红) */
                UWORD fill_c = (s >= 3) ? RED : YELLOW;
                Paint_DrawRectangle(sx0, bar_y, sx1, sy1, fill_c, DOT_PIXEL_1X1, DRAW_FILL_FULL);
            } else {
                /* 未达到: 空框 */
                Paint_DrawRectangle(sx0, bar_y, sx1, sy1, BLACK, DOT_PIXEL_1X1, DRAW_FILL_EMPTY);
            }
        }

        /* 红点: 标在当前等级段的上方 (无数据时不画) */
        if (lv_int > 0) {
            uint16_t dot_x = nx + (lv_int - 1) * (seg_w + seg_gap) + seg_w / 2;
            uint16_t dot_y = bar_y - 4;
            Paint_DrawRectangle(dot_x - 1, dot_y - 1, dot_x + 1, dot_y + 1, RED, DOT_PIXEL_1X1, DRAW_FILL_FULL);
        }

        /* brief 下一行 */
        Paint_DrawString_CN(cx, cy + Font12CN.Height + 1, items[i].brf, &Font12CN, BLACK, WHITE);
    }
}

static void draw_wx_panel(void)
{
    /* 天气面板整体背景 */
    Paint_ClearWindows(WX_X0, WX_Y0, WX_X1, WX_Y1, WHITE);

    /* 实况 158 行 (左右分栏白天/夜间, 含室内外温湿度, 已移除空气质量) */
    draw_wx_now(WX_Y0, WX_Y0 + WX_NOW_V2_H - 1);
    /* 3 天预报 各 94 = 282 行, 每栏左右分栏白天/夜间 */
    uint16_t fc_y = WX_Y0 + WX_NOW_V2_H;
    draw_wx_forecast_day(fc_y + 0*WX_FC_V2_H, fc_y + 1*WX_FC_V2_H - 1, &g_virt_fc[0]);
    draw_wx_forecast_day(fc_y + 1*WX_FC_V2_H, fc_y + 2*WX_FC_V2_H - 1, &g_virt_fc[1]);
    draw_wx_forecast_day(fc_y + 2*WX_FC_V2_H, fc_y + 3*WX_FC_V2_H - 1, &g_virt_fc[2]);
    /* 生活指数: 158+282=440, 剩 560-440=120 行.
       标题 20 + 3行×33 = 119 ≤ 120, 完整显示 2×2+1横跨 = 5 项, 不超出外框 */
    uint16_t ly0 = fc_y + 3 * WX_FC_V2_H;
    uint16_t ly1 = WX_Y1;
    draw_wx_life_index(ly0, ly1);
}

/*========================== 主入口 ==========================*/
/* 组装整屏 UI: 顶栏 + 月历 + 天气 */
static void render_full_ui(void)
{
    /* 清屏为白 (Paint_NewImage 已设置 Paint.Image 指向当前半屏缓冲) */
    Paint_Clear(WHITE);

    /* 由今天的阳历换算出农历 (供 draw_calendar 作为今日锚点) */
    uint16_t l_year; uint8_t l_month, l_day, l_leap;
    solar_to_lunar(g_virt_time.year, g_virt_time.month, g_virt_time.day,
                   &l_year, &l_month, &l_day, &l_leap);

    draw_topbar_v2();
    draw_calendar(g_virt_time.year, g_virt_time.month, g_virt_time.day,
                  g_virt_time.weekday,
                  l_year, l_month, l_day);
    draw_wx_panel();
}

/*========================== 刷新流程 (RTC + WiFi + NTP + 天气 + 渲染 + EPD) ==========================*/
static void do_refresh(void)
{
    printf("[RFSH] city=%s cn=%s key=%.6s\r\n", g_cfg.city, g_city_cn, g_cfg.api_key);
    /* 1. RTC 读时间 + 农历 + 默认天气 */
    if (!fill_time_from_rtc()) {
        fill_virt_time();
    }
    fill_virt_lunar();
    fill_virt_weather();
    printf("Time: %04u-%02u-%02u %02u:%02u wday=%u\r\n",
           g_virt_time.year, g_virt_time.month, g_virt_time.day,
           g_virt_time.hour, g_virt_time.minute, g_virt_time.weekday);

    /* 2. WiFi 连接 + NTP + 天气 */
    if (wifi_connect()) {
        if (g_cfg.rtc_auto_sync) {
            ntp_sync_rtc();
            fill_time_from_rtc();
            fill_virt_lunar();
        }
        /* NTP (SNTP UDP) 结束后给 lwIP 一点时间关掉 UDP pcb / 回收 mbox,
         * 紧接着发 HTTP (TCP) 容易在半清理的队列上触发 Invalid mbox. */
        delay(300);
        weather_fetch();
    } else {
        printf("[WiFi] not connected, using default data\r\n");
    }

    /* 3. WiFi 断开释放 ADC2 (电池电压读取需要 ADC2, WiFi 占用时 bat=0).
     *    只 disconnect + mode(OFF), 不做 esp_wifi_deinit (会破坏 Arduino
     *    _init 静态标志 → 下次 mode(STA) abort → SW_RESET 连续重启).
     *    进入 light sleep 时 WiFi 已关, 由 RTC 定时/按键唤醒后重新连接. */
    WiFi.disconnect(true);
    delay(50);
    WiFi.mode(WIFI_OFF);
    delay(200);
    g_wifi_ok = false;

    /* 4. 传感器读取 */
    env_read_sensors();
    printf("Env: bat=%.2fV indoor=%.1fC %.1f%%\r\n",
           g_virt_env.bat_v, g_virt_env.temp_indoor, g_virt_env.humi_indoor);

    /* 4.5 开电供 EPD 刷新 (天气图标已存 flash, 无需 SD 卡) */
    printf("[EPD] DEV_Power_On...\r\n"); Serial.flush();
    DEV_Power_On();

    /* 5. 分配双半屏帧缓冲 */
    printf("[EPD] malloc...\r\n"); Serial.flush();
    UWORD width_byte = (EPD_10IN2G_WIDTH % 4 == 0)? (EPD_10IN2G_WIDTH / 4) : (EPD_10IN2G_WIDTH / 4 + 1);
    g_seg1_size = (UDOUBLE)width_byte * SEG1_H;
    g_seg2_size = (UDOUBLE)width_byte * SEG2_H;
    /* 如果之前分配过, 先释放 */
    if (g_image_1) { free(g_image_1); g_image_1 = NULL; }
    if (g_image_2) { free(g_image_2); g_image_2 = NULL; }
    g_image_1 = (UBYTE *)malloc(g_seg1_size);
    g_image_2 = (UBYTE *)malloc(g_seg2_size);
    if (g_image_1 == NULL || g_image_2 == NULL) {
        printf("FATAL: malloc fail\r\n");
        return;
    }
    printf("[EPD] malloc OK: s1=%u s2=%u\r\n", (unsigned)g_seg1_size, (unsigned)g_seg2_size); Serial.flush();

    /* 6. 渲染上段 */
    printf("[EPD] render top...\r\n"); Serial.flush();
    Paint_NewImage(g_image_1, EPD_10IN2G_WIDTH, SEG1_H, 0, WHITE);
    Paint_SetScale(4);
    Paint_SetYOffset(0);
    render_full_ui();
    printf("[EPD] render top done\r\n"); Serial.flush();
    yield();

    /* 7. 渲染下段 */
    printf("[EPD] render bottom...\r\n"); Serial.flush();
    Paint_NewImage(g_image_2, EPD_10IN2G_WIDTH, SEG2_H, 0, WHITE);
    Paint_SetScale(4);
    Paint_SetYOffset(SEG1_H);
    render_full_ui();
    printf("[EPD] render bottom done\r\n"); Serial.flush();
    yield();

    /* 8. EPD 刷新 (PWR_ON 已在 4.5 步开启) */
    printf("[EPD] display...\r\n"); Serial.flush();
    delay(200);
    LED_G_On();
    EPD_10IN2G_Init();
    EPD_10IN2G_Display_Dual(g_image_1, SEG1_H, g_image_2, SEG2_H);
    LED_G_Off();
    delay(200);
    EPD_10IN2G_Sleep();
    DEV_Delay_ms(2000);
    DEV_Power_Off();
    printf("EPD refresh done\r\n");

    /* 9. 提示音 */
    DEV_Power_On();
    LED_G_On(); Buzzer_Beep(3800, 80); LED_G_Off();
    DEV_Power_Off();
}

/*---------- 轻睡眠 (K3 + 定时 + UART 唤醒) ----------*/
static void enter_light_sleep(void)
{
    Serial.flush();
    delay(50);

    /* 设置唤醒源: K3=GPIO34 高电平唤醒 */
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_34, 1);   /* K3 高电平唤醒 */
    esp_sleep_enable_timer_wakeup((uint64_t)g_cfg.refresh_interval * 60 * 1000000ULL);
    uart_set_wakeup_threshold(UART_NUM_0, 3);       /* UART 收到3字节唤醒 */
    esp_sleep_enable_uart_wakeup(0);

    printf("Sleep %u min (K3/UART/timer wake)\r\n", g_cfg.refresh_interval);
    Serial.flush();
    delay(50);

    esp_light_sleep_start();

    /* 唤醒后 */
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER)       printf("Wakeup: timer\r\n");
    else if (cause == ESP_SLEEP_WAKEUP_EXT0)   printf("Wakeup: K3\r\n");
    else if (cause == ESP_SLEEP_WAKEUP_UART)   printf("Wakeup: UART\r\n");
    else                                       printf("Wakeup: other(%d)\r\n", cause);
}

void setup()
{
    Serial.begin(115200);
    delay(100);
    printf("\r\n==== Calendar Weather Clock ====\r\n");

    /* 检查唤醒原因 */
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    if (cause == ESP_SLEEP_WAKEUP_TIMER)  printf("Wakeup: TIMER\r\n");
    else if (cause == ESP_SLEEP_WAKEUP_EXT0) printf("Wakeup: K3\r\n");
    else if (cause == ESP_SLEEP_WAKEUP_UART) printf("Wakeup: UART\r\n");
    else printf("Power ON\r\n");

    /* 1. 外设 IO 初始化 */
    DEV_Peripherals_Init();
    DEV_Module_Init();

    /* 2. 加载 NVS 配置 */
    config_load();
    printf("Config: SSID=%s CITY=%s INT=%u min\r\n", g_cfg.wifi_ssid, g_cfg.city, g_cfg.refresh_interval);

    /* 3. 首次开机或 K3/定时唤醒 → 执行刷新 */
    if (cause != ESP_SLEEP_WAKEUP_UART) {
        do_refresh();
    }

    g_last_activity = millis();
    printf("Ready. Type HELP.\r\n");
}

void loop()
{
    /* 串口命令处理 */
    serial_handle();

    /* K3 按下 → 蜂鸣器提示 → 刷新 (防抖, 用last_edge防按住重复触发) */
    {
        static uint8_t last_k3 = 0;   /* 上次电平, 只在按下新边沿(0→1)时触发一次 */
        uint8_t cur = Key_Read(K3);
        if (cur == 1 && last_k3 == 0) {
            delay(50);
            if (Key_Read(K3) == 1) {
                printf("[K3] Refresh\r\n");
                /* 先开外设电源, 蜂鸣提示一下, 然后刷新 */
                DEV_Power_On();
                LED_G_On(); Buzzer_Beep(3200, 120); LED_G_Off();
                DEV_Power_Off();
                delay(50);
                do_refresh();
                g_last_activity = millis();
            }
        }
        last_k3 = cur;
    }

    /* 1分钟无操作 → 轻睡眠 */
    if (millis() - g_last_activity > 60000) {
        enter_light_sleep();
        /* 唤醒后: 定时/K3 → 刷新, UART → 回命令模式 */
        esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
        if (cause == ESP_SLEEP_WAKEUP_TIMER || cause == ESP_SLEEP_WAKEUP_EXT0) {
            do_refresh();
        }
        g_last_activity = millis();
    }

    delay(10);
}
