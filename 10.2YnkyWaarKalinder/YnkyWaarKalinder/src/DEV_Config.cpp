/*****************************************************************************
* | File      	:   DEV_Config.c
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
#include "DEV_Config.h"
#include <Wire.h>

void GPIO_Config(void)
{
#if D_9PIN
    pinMode(EPD_PWR_PIN,  OUTPUT);
    digitalWrite(EPD_PWR_PIN , HIGH);
#endif

    pinMode(EPD_BUSY_PIN,  INPUT);
    pinMode(EPD_RST_PIN , OUTPUT);
    pinMode(EPD_DC_PIN  , OUTPUT);
    
    pinMode(EPD_SCK_PIN, OUTPUT);
    pinMode(EPD_MOSI_PIN, OUTPUT);
    pinMode(EPD_CS_PIN , OUTPUT);

    digitalWrite(EPD_CS_PIN , HIGH);
    digitalWrite(EPD_SCK_PIN, LOW);
}

void GPIO_Mode(UWORD GPIO_Pin, UWORD Mode)
{
    if(Mode == 0) {
        pinMode(GPIO_Pin , INPUT);
	} else {
		pinMode(GPIO_Pin , OUTPUT);
	}
}
/******************************************************************************
function:	Module Initialize, the BCM2835 library and initialize the pins, SPI protocol
parameter:
Info:
******************************************************************************/
UBYTE DEV_Module_Init(void)
{
	//gpio
	GPIO_Config();

	//serial printf
	Serial.begin(115200);

	// spi
	// SPI.setDataMode(SPI_MODE0);
	// SPI.setBitOrder(MSBFIRST);
	// SPI.setClockDivider(SPI_CLOCK_DIV4);
	// SPI.begin();

	return 0;
}

/******************************************************************************
function:
			SPI read and write
******************************************************************************/
void DEV_SPI_WriteByte(UBYTE data)
{
    //SPI.beginTransaction(spi_settings);
    digitalWrite(EPD_CS_PIN, GPIO_PIN_RESET);

    for (int i = 0; i < 8; i++)
    {
        if ((data & 0x80) == 0) digitalWrite(EPD_MOSI_PIN, GPIO_PIN_RESET); 
        else                    digitalWrite(EPD_MOSI_PIN, GPIO_PIN_SET);

        data <<= 1;
        digitalWrite(EPD_SCK_PIN, GPIO_PIN_SET);     
        digitalWrite(EPD_SCK_PIN, GPIO_PIN_RESET);
    }

    //SPI.transfer(data);
    digitalWrite(EPD_CS_PIN, GPIO_PIN_SET);
    //SPI.endTransaction();	
}

UBYTE DEV_SPI_ReadByte()
{
    UBYTE j=0xff;
    GPIO_Mode(EPD_MOSI_PIN, 0);
    digitalWrite(EPD_CS_PIN, GPIO_PIN_RESET);
    for (int i = 0; i < 8; i++)
    {
        j = j << 1;
        if (digitalRead(EPD_MOSI_PIN))  j = j | 0x01;
        else                            j = j & 0xfe;
        
        digitalWrite(EPD_SCK_PIN, GPIO_PIN_SET);     
        digitalWrite(EPD_SCK_PIN, GPIO_PIN_RESET);
    }
    digitalWrite(EPD_CS_PIN, GPIO_PIN_SET);
    GPIO_Mode(EPD_MOSI_PIN, 1);
    return j;
}

void DEV_SPI_Write_nByte(UBYTE *pData, UDOUBLE len)
{
    for (int i = 0; i < len; i++)
        DEV_SPI_WriteByte(pData[i]);
}


void DEV_Module_Exit(void)
{
#if D_9PIN
    digitalWrite(EPD_PWR_PIN , LOW);
#endif
    digitalWrite(EPD_RST_PIN , LOW);
}

/*======================================================================
 *                       外设功能实现
 *======================================================================*/

/*---------- 外设引脚初始化 ----------*/
void DEV_Peripherals_Init(void)
{
    // 按键
    pinMode(K1, INPUT_PULLUP);  // K1 低电平按下, 内部上拉
    pinMode(K2, INPUT);         // K2 高电平按下, 外部下拉 (GPIO35 仅输入)
    pinMode(K3, INPUT);         // K3 高电平按下, 外部下拉 (GPIO34 仅输入)
    // LED (低电平熄灭 -> 初始 LOW 灭)
    pinMode(LED_R, OUTPUT); digitalWrite(LED_R, LOW);
    pinMode(LED_G, OUTPUT); digitalWrite(LED_G, LOW);
    // 蜂鸣器
    pinMode(BUZZ, OUTPUT);  digitalWrite(BUZZ, LOW);
    // 外设供电使能 (默认 LOW 断电节能; 需访问外设时由调用方 DEV_Power_On() 开电,
    //   墨水屏: 开电 200ms 后再通信, 刷新完 200ms 后断电;
    //   温湿度/电池: 开电 10ms 后再读取)
    pinMode(PWR_ON, OUTPUT); digitalWrite(PWR_ON, LOW);
    // ADC
    analogReadResolution(12);
    analogSetAttenuation(ADC_11db);  // 0~3.3V 量程
}

/*---------- 电源 ----------*/
void DEV_Power_On(void)  { digitalWrite(PWR_ON, HIGH); }
void DEV_Power_Off(void) { digitalWrite(PWR_ON, LOW);  }

/*---------- 按键 ----------*/
uint8_t Key_Read(uint8_t key)
{
    uint8_t v = digitalRead(key);
    if (key == K1) return (v == LOW)  ? 1 : 0;  // K1 低电平按下
    else           return (v == HIGH) ? 1 : 0;  // K2/K3 高电平按下
}

/*---------- LED ----------*/
void LED_Set(uint8_t led, uint8_t on) { digitalWrite(led, on ? HIGH : LOW); }
void LED_R_On(void)  { digitalWrite(LED_R, HIGH); }
void LED_R_Off(void) { digitalWrite(LED_R, LOW);  }
void LED_G_On(void)  { digitalWrite(LED_G, HIGH); }
void LED_G_Off(void) { digitalWrite(LED_G, LOW);  }

/*---------- 蜂鸣器 ----------*/
void Buzzer_On(void)  { tone(BUZZ, 4000); }
void Buzzer_Off(void) { noTone(BUZZ); }
void Buzzer_Beep(uint16_t freq_hz, uint32_t duration_ms)
{
    // 注: 蜂鸣器需 PWR_ON 供电, 调用前确保已 DEV_Power_On()
    tone(BUZZ, freq_hz);
    delay(duration_ms);
    noTone(BUZZ);
}

/*---------- 电池电压 (分压 1/2) ----------*/
float Battery_Read(void)
{
    DEV_Power_On();           // ADC 采样需 PWR_ON 供电
    delay(10);                // 开电源 10ms 后才能读取
    uint16_t raw = analogRead(ADC_BAT);
    float v = (raw / 4095.0f) * 3.3f * 2.0f;  // 12bit, 3.3V, 分压1/2还原
    DEV_Power_Off();          // 读毕断电节能
    return v;
}

/*---------- SHT30 温湿度 (I2C 0x44) ----------*/
#define SHT30_ADDR 0x44
bool SHT30_Read(float *temperature, float *humidity)
{
    DEV_Power_On();           // SHT30 需 PWR_ON 供电
    delay(10);                // 开电源 10ms 后才能读取
    // SHT_SDA(22) 与 EPD_SCK 复用: 此处把 GPIO22 切为 I2C-SDA
    Wire.begin(SHT_SDA, SHT_SCL);
    Wire.beginTransmission(SHT30_ADDR);
    Wire.write(0x2C); Wire.write(0x06);   // 高精度, clock stretching
    uint8_t err = Wire.endTransmission();
    if (err != 0) { Wire.end(); DEV_Power_Off(); return false; }
    delay(20);
    Wire.requestFrom((int)SHT30_ADDR, 6);
    if (Wire.available() < 6) { Wire.end(); DEV_Power_Off(); return false; }
    uint16_t st = (Wire.read() << 8) | Wire.read();
    Wire.read();                            // CRC(temp)
    uint16_t sh = (Wire.read() << 8) | Wire.read();
    Wire.read();                            // CRC(humi)
    *temperature = -45.0f + 175.0f * st / 65535.0f;
    *humidity    = 100.0f * sh / 65535.0f;
    Wire.end();              // 释放 I2C, 归还 GPIO22 给 EPD-SCK
    pinMode(EPD_SCK_PIN, OUTPUT);
    digitalWrite(EPD_SCK_PIN, LOW);
    DEV_Power_Off();          // 读毕断电节能
    return true;
}

/*---------- DS3231 RTC (I2C 0x68) ----------*/
#define DS3231_ADDR 0x68
static uint8_t bcd2dec(uint8_t b) { return (b >> 4) * 10 + (b & 0x0F); }
static uint8_t dec2bcd(uint8_t d) { return ((d / 10) << 4) | (d % 10); }

bool RTC_Read(DEV_TIME *t)
{
    Wire1.begin(RTC_SDA, RTC_SCL);
    Wire1.beginTransmission(DS3231_ADDR);
    Wire1.write(0x00);
    if (Wire1.endTransmission() != 0) return false;
    Wire1.requestFrom((int)DS3231_ADDR, 7);
    if (Wire1.available() < 7) return false;
    uint8_t ss = Wire1.read();
    uint8_t mm = Wire1.read();
    uint8_t hh = Wire1.read();
    uint8_t wd = Wire1.read();
    uint8_t d  = Wire1.read();
    uint8_t mo = Wire1.read();
    uint8_t y  = Wire1.read();
    t->sec     = bcd2dec(ss);
    t->min     = bcd2dec(mm);
    t->hour    = bcd2dec(hh & 0x3F);   // 24h 制
    t->weekday = wd;                   // 1..7
    t->day     = bcd2dec(d);
    t->month   = bcd2dec(mo & 0x1F);
    t->year    = 2000 + bcd2dec(y);
    return true;
}

bool RTC_Write(const DEV_TIME *t)
{
    Wire1.begin(RTC_SDA, RTC_SCL);
    Wire1.beginTransmission(DS3231_ADDR);
    Wire1.write(0x00);
    Wire1.write(dec2bcd(t->sec));
    Wire1.write(dec2bcd(t->min));
    Wire1.write(dec2bcd(t->hour));
    Wire1.write(t->weekday);
    Wire1.write(dec2bcd(t->day));
    Wire1.write(dec2bcd(t->month));
    Wire1.write(dec2bcd(t->year - 2000));
    return (Wire1.endTransmission() == 0);
}
