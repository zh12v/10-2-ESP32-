/*****************************************************************************
* | File      	:   DEV_Config.h
* | Author      :   Waveshare team
* | Function    :   Hardware underlying interface
* | Info        :
*----------------
* |	This version:   V1.0
* | Date        :   2020-02-19
* | Info        :
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documnetation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to  whom the Software is
# furished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS OR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.
#
******************************************************************************/
#ifndef _DEV_CONFIG_H_
#define _DEV_CONFIG_H_

#include <Arduino.h>
#include <stdint.h>
#include <stdio.h>



/**
 * data
**/
#define UBYTE   uint8_t
#define UWORD   uint16_t
#define UDOUBLE uint32_t

/**
 * time structure
**/
typedef struct {
    uint16_t year;     // 完整年份, 如 2026
    uint8_t  month;    // 1-12
    uint8_t  day;      // 1-31
    uint8_t  hour;     // 0-23
    uint8_t  min;      // 0-59
    uint8_t  sec;      // 0-59
    uint8_t  weekday;  // 1=周一 ... 7=周日 (DS3231 约定)
} DEV_TIME;

/**
 * GPIO config  —— 主板 IO 定义总览
 * 屏幕分辨率 960*640 四色(黑/白/红/黄)
 *---------------------------------------------------------------------------*/

/* ---- 墨水屏 (SPI, 软件位摇) ----
 * 主板丝印 EDP_SDA/EDP_SCL 与驱动库实际功能对应关系：
 *   EDP_SDA(22) -> EPD_SCK  (SPI 时钟)
 *   EDP_SCL(32) -> EPD_MOSI (SPI 数据)
 * 注: GPIO22 与 SHT_SDA 复用, 时分复用(刷屏时不读 SHT30), 非冲突 */
#define EDP_SDA   22   // 主板丝印 -> 驱动作 EPD_SCK
#define EDP_SCL   32   // 主板丝印 -> 驱动作 EPD_MOSI
#define EDP_DC    33
#define EDP_RST   14
#define EDP_BUSY  27
#define EDP_CS1   4    // 片选
#define EDP_CS2   26   // 片选2 (双屏/预留)

/* 驱动库使用的别名 (保持与 EPD_10in2g.cpp / DEV_Config.cpp 兼容) */
#define EPD_SCK_PIN   EDP_SDA
#define EPD_MOSI_PIN  EDP_SCL
#define EPD_CS_PIN    EDP_CS1
#define EPD_BUSY_PIN  EDP_BUSY
#define EPD_RST_PIN   EDP_RST
#define EPD_DC_PIN    EDP_DC

/* ---- 按键 ---- */
#define K1   0   // 低电平按下
#define K2   35  // 高电平按下
#define K3   34  // 高电平按下

/* ---- SD 卡 (4 线 SPI, 需先开 PWR_ON) ---- */
#define SD_CS   5
#define SD_SDA  23  // MOSI
#define SD_CLK  18  // SCK
#define SD_D0   19  // MISO

/* ---- 电池电压检测 (分压系数 1/2, 需先开 PWR_ON) ---- */
#define ADC_BAT 13

/* ---- 外设供电使能 (电池检测/温湿度/SD卡/蜂鸣器供电) ---- */
#define PWR_ON  12

/* ---- 蜂鸣器 (无源, 高电平打开, 需先开 PWR_ON) ---- */
#define BUZZ    25

/* ---- LED 指示灯 (低电平熄灭) ---- */
#define LED_R   15
#define LED_G   2

/* ---- 温湿度 SHT30 (I2C, 需先开 PWR_ON) ----
 * SHT_SDA(22) 与 EDP_SDA 复用, 时分复用, 非冲突 */
#define SHT_SDA 22
#define SHT_SCL 21

/* ---- RTC DS3231MZ (I2C, 设备地址 0x68) ---- */
#define RTC_SDA 16
#define RTC_SCL 17

/**
 * 9PIN 驱动板: DC 与 PWR 复用 GPIO33
 * Enable it or not according to the actual hardware used, and the corresponding pin
 */
#define D_9PIN  1
#if D_9PIN
    #define EPD_PWR_PIN 33
#endif


#define GPIO_PIN_SET   1
#define GPIO_PIN_RESET 0

/**
 * GPIO read and write
**/
#define DEV_Digital_Write(_pin, _value) digitalWrite(_pin, _value == 0? LOW:HIGH)
#define DEV_Digital_Read(_pin) digitalRead(_pin)

/**
 * delay x ms
**/
#define DEV_Delay_ms(__xms) delay(__xms)

/*------------------------------------------------------------------------------------------------------*/
UBYTE DEV_Module_Init(void);
void GPIO_Mode(UWORD GPIO_Pin, UWORD Mode);
void DEV_SPI_WriteByte(UBYTE data);
UBYTE DEV_SPI_ReadByte();
void DEV_SPI_Write_nByte(UBYTE *pData, UDOUBLE len);
void DEV_Module_Exit(void);

/*==================== 外设功能接口 ====================*/

/* 外设引脚初始化 (按键/LED/蜂鸣器/ADC/PWR_ON) */
void DEV_Peripherals_Init(void);

/* 电源 (PWR_ON, 外设供电: 电池检测/温湿度/SD/蜂鸣器) */
void DEV_Power_On(void);
void DEV_Power_Off(void);

/* 按键 (返回 1=按下, 0=松开, 已归一化电平; 传入 K1/K2/K3) */
uint8_t Key_Read(uint8_t key);

/* LED (低电平熄灭; on=1 亮, on=0 灭) */
void LED_Set(uint8_t led, uint8_t on);
void LED_R_On(void);
void LED_R_Off(void);
void LED_G_On(void);
void LED_G_Off(void);

/* 蜂鸣器 (无源, 需先 DEV_Power_On()) */
void Buzzer_On(void);
void Buzzer_Off(void);
void Buzzer_Beep(uint16_t freq_hz, uint32_t duration_ms);  // 阻塞响指定时长

/* 电池电压 (V, 分压1/2还原, 内部自动开 PWR_ON) */
float Battery_Read(void);

/* SHT30 温湿度 (°C / %RH), I2C 0x44, 内部自动开 PWR_ON */
bool SHT30_Read(float *temperature, float *humidity);

/* DS3231 RTC (I2C 0x68): 读取/写入时间 */
bool RTC_Read(DEV_TIME *t);
bool RTC_Write(const DEV_TIME *t);

#endif
