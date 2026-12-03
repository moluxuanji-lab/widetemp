/*
 * Copyright (c) 2025 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2025-04-17     moluxuanji   	1.0.0		first version
 */

#include "dev_led.h"

static struct{
    rt_uint32_t data;
    FlagStatus led[LED_MAX];
}context;

#define LED_PIN     GET_PIN(G,8)

static void devTM1652WriteByte(rt_uint8_t data);
static void devTM1652Write(void* pBuff,rt_uint8_t len);

void dev_led_init(void){
    rt_memset(&context,0,sizeof(context));
    
    rt_pin_mode(LED_PIN, PIN_MODE_OUTPUT);
    rt_pin_write(LED_PIN, PIN_HIGH);
    
}

void dev_led_open(rt_uint8_t chx){
    if(chx < LED_MAX){
        
        rt_uint32_t bitSet = 0x01<<((chx/4)*8 + chx%4);
        context.data |= bitSet;
        devTM1652Write(&context.data, 4);
    }
}

void dev_led_close(rt_uint8_t chx){
    if(chx < LED_MAX){
        rt_uint32_t bitSet = 0x01<<((chx/4)*8 + chx%4);
        context.data &= (~bitSet);
        devTM1652Write(&context.data, 4);
    }
}

static void devTM1652WriteByte(rt_uint8_t data){
    rt_uint8_t idx = 0;
    rt_uint8_t check = 0x00;
     
    rt_pin_write(LED_PIN, PIN_LOW);//bit start
    rt_hw_us_delay(50);
    for(idx=0; idx<8; idx++){
        rt_uint8_t sta = (0x01<<idx) & data;
        
        if(RESET != sta){
            rt_pin_write(LED_PIN, PIN_HIGH);
            check ^= 0x01;
        }else{
            rt_pin_write(LED_PIN, PIN_LOW);
            check ^= 0x00;
        }
        rt_hw_us_delay(50);
    }
    
    //bit check
    if(RESET == check){
        rt_pin_write(LED_PIN, PIN_HIGH);
    }else{
        rt_pin_write(LED_PIN, PIN_LOW);
    }
    rt_hw_us_delay(50);
    
    rt_pin_write(LED_PIN, PIN_HIGH);//bit stop
    rt_hw_us_delay(60);
}

static void devTM1652Write(void* pBuff,rt_uint8_t len){
    rt_uint8_t cmd = 0x00;
    rt_uint8_t idx = 0;
    rt_uint8_t* pData = (rt_uint8_t *)pBuff;
    
    len = len%7;
    
    cmd = 0x08;//addr = 0
    devTM1652WriteByte(cmd);
    
    for(idx=0; idx<len; idx++){
        devTM1652WriteByte(*(pData + idx));
    }
    rt_thread_mdelay(3);
    
    cmd = 0x18;//display commond
    devTM1652WriteByte(cmd);
    cmd = 0x00;
    cmd |= 0x10;//PWM 8/16
    cmd |= 0x08;//current 2/8
    cmd &= 0xFE;//display mode 
    devTM1652WriteByte(cmd);
}
