/*****************************************************************************
 * weather_icons.h - 天气图标数据 (4色墨水屏, 2bit/pixel, PROGMEM)
 *
 * 图标来源: ./图标/ 文件夹 内的 PNG/BMP, convert_icons.py / rebuild_weather_icons.py
 *           自动转换为 50x50@2bit C 数组
 * 图标排列 (共 20 个, 0..19):
 *   idx  0  晴
 *   idx  1  多云
 *   idx  2  少云 / 晴间多云
 *   idx  3  阴 / 浮尘/扬沙/沙尘暴 (代替)
 *   idx  4  阵雨
 *   idx  5  雷阵雨
 *   idx  6  雷暴
 *   idx  7  冰雹 (雷阵雨伴有冰雹)
 *   idx  8  阵性雨夹雪 (小雨转雨夹雪)
 *   idx  9  雨夹雪
 *   idx 10  毛毛雨
 *   idx 11  小雨
 *   idx 12  中雨
 *   idx 13  大雨
 *   idx 14  暴雨 / 大暴雨 / 特大暴雨
 *   idx 15  冻雨
 *   idx 16  小雪
 *   idx 17  中雪 / 阵雪 / 大雪
 *   idx 18  暴雪
 *   idx 19  雾 / 霾
 *
 * 数据格式: 每像素 2bit (00=黑 01=白 10=黄 11=红)
 *           每行 50像素 = 13字节 (52像素容量, 末尾2bit填充)
 *           每图标 13×50 = 650字节
 *           20图标 = 13000字节 (存于 flash, 不占 RAM)
 *****************************************************************************/
#ifndef __WEATHER_ICONS_H_
#define __WEATHER_ICONS_H_

#include <Arduino.h>

#define WX_ICON_SIZE      50    /* 图标宽高 (像素) */
#define WX_ICON_ROW_BYTES 13    /* 每行字节数: ceil(50/4)=13 */
#define WX_ICON_BYTES     650   /* 单图标字节数: 13×50 */
#define WX_ICON_COUNT     20    /* 图标总数 (来自 ./图标/ 文件夹) */

/* 20 个天气图标数据 (PROGMEM, 存于 flash)
 * 使用 指针数组 形式: weather_icons[i] 返回指向第 i 个 650B 图标的 const uint8_t*
 * 颜色编码: 00=BLACK 01=WHITE 10=YELLOW 11=RED */
extern const uint8_t * const weather_icons[WX_ICON_COUNT] PROGMEM;

/* 从 flash PROGMEM 数据绘制天气图标 (原始 50x50, 若 size!=50 则整数缩放)
 * dx, dy: 目标左上角坐标, size: 目标边长 (像素)
 * icon_idx: 0..19, 越界返回 false
 * returns: true=已绘制, false=参数错误 */
bool draw_wx_icon_flash(uint16_t dx, uint16_t dy, uint8_t icon_idx, uint16_t size);

#endif /* __WEATHER_ICONS_H_ */
