/*
 * Copyright (c) 2024 Winner Lince Co., Ltd.
 *
 * Change Logs:
 * Date           Author       	Version		Notes
 * 2025-03-25     moluxuanji   	1.0.0		first version
 */

#include <rtdevice.h>
#include "dev_uart.h"

#define DBG_TAG         "drv_uart"
#define DBG_LEVEL       DBG_WARNING
#include <rtdbg.h>

static struct soft_uart_config uart_config[] = {
    SOFT_UART1_CONFIG,
};

static struct soft_uart uart_obj[sizeof(uart_config) / sizeof(uart_config[0])] = {0};

/* GPIO中断回调(检测起始位) */
static void gpio_irq_handler(void *args) {
    struct soft_uart *uart = (struct soft_uart *)args;
    
    /* 检查是否真的检测到起始位 */
    if (PIN_LOW == (rt_pin_read(uart->config->rx_pin))) {
        rt_hw_serial_isr(&uart->serial, RT_SERIAL_EVENT_RX_IND);
    }
}

/* 配置软件串口 */
static rt_err_t soft_configure(struct rt_serial_device *serial,
                                  struct serial_configure *cfg)
{
    struct soft_uart *uart;
    RT_ASSERT(serial != RT_NULL);
    
    uart = rt_container_of(serial, struct soft_uart, serial);
    
    rt_memcpy(&uart->serial.config, cfg, sizeof(struct serial_configure));
    uart->timeout = 1000000/cfg->baud_rate;
    
    return RT_EOK;
}

/* 控制软件串口 */
static rt_err_t soft_control(struct rt_serial_device *serial, 
                                int cmd, void *arg)
{
    struct soft_uart *uart;
    struct serial_configure cfg = {0};
    RT_ASSERT(serial != RT_NULL);
    
    uart = rt_container_of(serial, struct soft_uart, serial);
    
    switch(cmd){
        case RT_DEVICE_CTRL_CLR_INT:
            /* 关闭接收中断 */
            rt_pin_irq_enable(uart->config->rx_pin, PIN_IRQ_DISABLE);
            break;
        case RT_DEVICE_CTRL_SET_INT:
            /* 开启接收中断 */
            rt_pin_irq_enable(uart->config->rx_pin, PIN_IRQ_ENABLE);
            break;
        case RT_DEVICE_CTRL_CONFIG:
            /* 修改配置 */
            if(arg) rt_memcpy(&cfg, arg, sizeof(struct serial_configure));
            soft_configure(&uart->serial, &cfg);
            break;
    }
    return RT_EOK;
}

/*
 * 使用查表法减少计算开销
 */
static int soft_putc_v2(struct rt_serial_device *serial, char c) {
    RT_ASSERT(serial != RT_NULL);

    struct soft_uart *uart = rt_container_of(serial, struct soft_uart, serial);
    rt_uint8_t idx;
    rt_uint8_t parity = 0;
    
    rt_uint32_t delay = uart->timeout;
    rt_uint8_t data = (rt_uint8_t)c;
    rt_base_t level;
    
    /* 预计算所有位的电平 */
    rt_uint8_t bit_levels[12];  /* 最多：1起始 + 9数据 + 1校验 + 1停止 */
    int bit_count = 0;
    
    /* 起始位 */
    bit_levels[bit_count++] = PIN_LOW;
    
    /* 数据位 */
    for (int i = 0; i < uart->serial.config.data_bits - 1; i++) {
        bit_levels[bit_count++] = (data & (1 << i)) ? PIN_HIGH : PIN_LOW;
    }
    
    /* 校验位 */
    if (uart->serial.config.parity != PARITY_NONE) {
        rt_uint8_t ones = 0;
        rt_uint8_t temp = data;
        while (temp) {
            ones += (temp & 1);
            temp >>= 1;
        }
        rt_uint8_t parity_bit;
        if (uart->serial.config.parity == PARITY_ODD) {
            parity_bit = (ones & 1) ? 0 : 1;
        } else {
            parity_bit = (ones & 1) ? 1 : 0;
        }
        bit_levels[bit_count++] = parity_bit ? PIN_HIGH : PIN_LOW;
    }
    
    /* 停止位 */
    bit_levels[bit_count++] = PIN_HIGH;
    if (uart->serial.config.stop_bits == STOP_BITS_2) {
        bit_levels[bit_count++] = PIN_HIGH;
    }
    
    level = rt_hw_interrupt_disable();
    for (int i = 0; i < bit_count; i++) {
        rt_pin_write(uart->config->tx_pin, bit_levels[i]);
        rt_hw_us_delay(delay);
    }
    rt_hw_interrupt_enable(level);
    
    return 1;
}
#if 0
/* 发送一个字符 */
static int soft_putc(struct rt_serial_device *serial, char c)
{
    struct soft_uart *uart;
    rt_uint8_t idx;
    rt_uint8_t parity = 0;
    RT_ASSERT(serial != RT_NULL);

    uart = rt_container_of(serial, struct soft_uart, serial);
    
    rt_enter_critical(); // 进入临界区，保护发送过程
    
    /* 发送起始位 */
    rt_pin_write(uart->config->tx_pin, PIN_LOW);
    rt_hw_us_delay(uart->timeout);
    /* 发送数据位 */
    for(idx = 0; idx < uart->serial.config.data_bits-1; idx++){
        // 从最低位开始发送
        if((c >> idx) & 0x01){
            rt_pin_write(uart->config->tx_pin, PIN_HIGH); //发送1
            parity ^= 1;
        }
        else{
            rt_pin_write(uart->config->tx_pin, PIN_LOW);  //发送0
        }
        rt_hw_us_delay(uart->timeout);
    }
    /* 发送校验位 */
    if(uart->serial.config.parity != PARITY_NONE){// 检查是否需要校验
        if(PARITY_ODD == uart->serial.config.parity){
            // 奇校验：保证包含奇数个1
            rt_pin_write(uart->config->tx_pin, parity ? PIN_LOW : PIN_HIGH); // 如果parity为0，则发送1，否则发送0
        }
        else if(PARITY_EVEN == uart->serial.config.parity){
            // 偶校验：保证包含偶数个1
            rt_pin_write(uart->config->tx_pin, parity ? PIN_HIGH : PIN_LOW); // 如果parity为0，则发送0，否则发送1
        }
        rt_hw_us_delay(uart->timeout);
    }
    /* 发送停止位 */
    for (idx = 0; idx <= uart->serial.config.stop_bits; idx++){
        rt_pin_write(uart->config->tx_pin, PIN_HIGH); //停止位为高电平
        rt_hw_us_delay(uart->timeout);
    }

    rt_exit_critical(); // 退出临界区
    
    return 1;
}
#endif
/* 获取一个字符 */
static int soft_getc(struct rt_serial_device *serial) {
    struct soft_uart *uart;
    rt_uint8_t idx;
    rt_uint8_t parity = 0;
    int ch = 0;
    RT_ASSERT(serial != RT_NULL);
    
    uart = rt_container_of(serial, struct soft_uart, serial);
    
    rt_enter_critical(); // 进入临界区，保护发送过程
    
    //接收起始位
    if (PIN_LOW == (rt_pin_read(uart->config->rx_pin))) {
        rt_hw_us_delay(uart->timeout/2);
    } else {
        rt_exit_critical(); // 退出临界区
        return -1;
    }
    
    //接收数据位
    for (idx = 0; idx < uart->serial.config.data_bits-1; idx++) {
        rt_hw_us_delay(uart->timeout);
        if (rt_pin_read(uart->config->rx_pin)) {
            ch |= (1 << idx);
            parity ^= 1;
        }
    }
    
    //接收校验位
    if (uart->serial.config.parity != PARITY_NONE) {
        rt_hw_us_delay(uart->timeout);
        rt_uint8_t rx_parity = rt_pin_read(uart->config->rx_pin);
        
        /* 校验计算 */
        switch (uart->serial.config.parity) {
            case PARITY_ODD:
                if ((parity & 0x01) == rx_parity) {
                    rt_exit_critical(); // 退出临界区
                    return -1;
                }
                break;
            case PARITY_EVEN:
                if ((parity & 0x01) != rx_parity) {
                    rt_exit_critical(); // 退出临界区
                    return -1;
                }
                break;
            default:
                rt_exit_critical(); // 退出临界区
                return -1;
        }
    }
    
    //接收停止位
    for (uint8_t i = 0; i <= uart->serial.config.stop_bits; i++) {
        rt_hw_us_delay(uart->timeout);
        if (PIN_LOW == rt_pin_read(uart->config->rx_pin)) {
            rt_exit_critical(); // 退出临界区
            return -1;
        }
    }
    
    rt_exit_critical(); // 退出临界区
    
    return ch;
}

/* 串口操作结构体 */
static const struct rt_uart_ops soft_uart_ops = {
    .configure = soft_configure,
    .control = soft_control,
    .putc = soft_putc_v2,
    .getc = soft_getc,
    .dma_transmit = RT_NULL,
};

/* 注册软件串口设备 */
int rt_soft_uart_init(void) {
    struct serial_configure config = RT_SERIAL_CONFIG_DEFAULT;
    rt_err_t result = 0;
    for (rt_size_t i = 0; i < sizeof(uart_obj) / sizeof(struct soft_uart); i++) {
        
        /* init UART object */
        uart_obj[i].config  = &uart_config[i];
        uart_obj[i].serial.ops    = &soft_uart_ops;
        uart_obj[i].serial.config = config;
        
        /* 初始化GPIO */
        rt_pin_mode(uart_obj[i].config->tx_pin, PIN_MODE_OUTPUT);
        rt_pin_write(uart_obj[i].config->tx_pin, PIN_HIGH);
        rt_pin_mode(uart_obj[i].config->rx_pin, PIN_MODE_INPUT_PULLUP);
        rt_pin_attach_irq(uart_obj[i].config->rx_pin, PIN_IRQ_MODE_FALLING, gpio_irq_handler, &uart_obj[i]);
        
        /* register UART device */
        result = rt_hw_serial_register(&uart_obj[i].serial, uart_obj[i].config->name,
                                       RT_DEVICE_FLAG_RDWR
                                       | RT_DEVICE_FLAG_INT_RX
                                       , NULL);
        RT_ASSERT(result == RT_EOK);
    }
    
    return result;
}
INIT_BOARD_EXPORT(rt_soft_uart_init);

#if DEV_UART_TEST
rt_err_t rx_ind(rt_device_t dev, rt_size_t size){
    char buf[100] = {0};
    rt_device_read(dev, -1, &buf, size);
    rt_kprintf("%s\n",buf);
    return RT_EOK;
}

/* 发送线程入口函数 */
static void send_thread_entry(void *parameter)
{
    struct serial_configure config = {
        .baud_rate = BAUD_RATE_9600,
        .data_bits = DATA_BITS_9,
        .stop_bits = STOP_BITS_1,
        .parity = PARITY_NONE,
        .bufsz = 0x40,
    };
    
    char send_data[] = "Hello RT-Thread!\r\n";
    /* 查找设备 */
    rt_device_t dev = rt_device_find("suart1");
    if(!dev){
        rt_kprintf("soft uart device not found!\n");
        return;
    }
    
    /* 打开设备(中断接收模式) */
    rt_device_open(dev, RT_DEVICE_FLAG_INT_RX | RT_DEVICE_FLAG_RDWR);
    
    /* 配置通信格式 */
    rt_device_control(dev, RT_DEVICE_CTRL_CONFIG, &config);
    rt_device_set_rx_indicate(dev, rx_ind);
    rt_kprintf("Soft UART is ready!");
    while(1){
        /* 发送数据 */
        rt_device_write(dev, 0, send_data, sizeof(send_data)-1);
        
        /* 延时1秒 */
        rt_thread_mdelay(1000);
        
    }
}

static void suart_sample(int argc, char *argv[])
{
    /* 创建发送线程 */
    rt_thread_t send_thread = rt_thread_create("soft_uart_send",
                                 send_thread_entry,
                                 RT_NULL,
                                 512,
                                 25,
                                 5);
    
    if (send_thread != RT_NULL){
        rt_thread_startup(send_thread);
        rt_kprintf("Soft UART send thread started!\n");
    }
    else{
        rt_kprintf("create send thread failed!\n");
    }
}

/* 导出到MSH */
MSH_CMD_EXPORT(suart_sample, soft uart sample);
#endif
