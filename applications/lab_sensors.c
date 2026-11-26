#include "lab_sensors.h"

#define AHT_ADDR 0x38
#define AP_ADDR  0x1e

/* RT-Thread 的 I2C 核心按总线加锁；两个 i2c2 线程可安全共用总线。 */
static int send_bytes(struct rt_i2c_bus_device *bus, rt_uint8_t addr,
                      const rt_uint8_t *buf, rt_size_t n)
{
    return rt_i2c_master_send(bus, addr, 0, buf, n) == n ? 0 : -1;
}

static int receive_bytes(struct rt_i2c_bus_device *bus, rt_uint8_t addr,
                         rt_uint8_t *buf, rt_size_t n)
{
    return rt_i2c_master_recv(bus, addr, 0, buf, n) == n ? 0 : -1;
}

static int write_reg(struct rt_i2c_bus_device *bus, rt_uint8_t addr,
                     rt_uint8_t reg, rt_uint8_t value)
{
    rt_uint8_t data[2] = {reg, value};
    return send_bytes(bus, addr, data, sizeof(data));
}

static int read_reg(struct rt_i2c_bus_device *bus, rt_uint8_t addr,
                    rt_uint8_t reg, rt_uint8_t *data, rt_uint16_t n)
{
    struct rt_i2c_msg msg[2];
    msg[0].addr = addr; msg[0].flags = RT_I2C_WR; msg[0].buf = &reg; msg[0].len = 1;
    msg[1].addr = addr; msg[1].flags = RT_I2C_RD; msg[1].buf = data; msg[1].len = n;
    return rt_i2c_transfer(bus, msg, 2) == 2 ? 0 : -1;
}

int lab_aht_init(struct rt_i2c_bus_device *bus)
{
    const rt_uint8_t status_cmd = 0x71;
    const rt_uint8_t init_cmd[3] = {0xbe, 0x08, 0x00};
    rt_uint8_t status;
    if (!bus) return -1;
    rt_thread_mdelay(150); /* 上电后的准备时间。 */
    if (send_bytes(bus, AHT_ADDR, &status_cmd, 1) ||
        receive_bytes(bus, AHT_ADDR, &status, 1)) return -1;
    if (!(status & 0x08)) {
        if (send_bytes(bus, AHT_ADDR, init_cmd, sizeof(init_cmd))) return -1;
        rt_thread_mdelay(20);
        if (send_bytes(bus, AHT_ADDR, &status_cmd, 1) ||
            receive_bytes(bus, AHT_ADDR, &status, 1) || !(status & 0x08)) return -1;
    }
    return 0;
}

int lab_aht_read(struct rt_i2c_bus_device *bus, lab_aht_value *value)
{
    const rt_uint8_t command[3] = {0xac, 0x33, 0x00};
    rt_uint8_t bytes[7];
    int attempt;
    if (send_bytes(bus, AHT_ADDR, command, sizeof(command))) return -1;
    rt_thread_mdelay(85);
    for (attempt = 0; attempt < 5; ++attempt) {
        if (receive_bytes(bus, AHT_ADDR, bytes, sizeof(bytes))) return -1;
        if (!(bytes[0] & 0x80)) return lab_decode_aht21(bytes, value);
        rt_thread_mdelay(10);
    }
    return -1;
}

int lab_ap_init(struct rt_i2c_bus_device *bus)
{
    rt_uint8_t mode;
    if (!bus || write_reg(bus, AP_ADDR, 0x00, 0x04)) return -1;
    rt_thread_mdelay(20);
    /* ALS 默认量程和接近感应同时开启；读回配置以检查通信。 */
    if (write_reg(bus, AP_ADDR, 0x10, 0x00) || write_reg(bus, AP_ADDR, 0x00, 0x03) ||
        read_reg(bus, AP_ADDR, 0x00, &mode, 1) || (mode & 0x07) != 0x03) return -1;
    rt_thread_mdelay(200);
    return 0;
}

int lab_ap_read(struct rt_i2c_bus_device *bus, lab_light_value *value)
{
    rt_uint8_t b[4];
    int i;
    /* 按低字节、再高字节的顺序读取，匹配器件的数据锁存行为。 */
    for (i = 0; i < 4; ++i)
        if (read_reg(bus, AP_ADDR, (rt_uint8_t)(0x0c + i), &b[i], 1)) return -1;
    *value = lab_decode_light(b[0], b[1], b[2], b[3]);
    return 0;
}

int lab_imu_init(struct rt_i2c_bus_device *bus, rt_uint8_t *address, rt_uint8_t *id)
{
    rt_uint8_t addr, who = 0;
    if (!bus) return -1;
    for (addr = 0x68; addr <= 0x69; ++addr) {
        if (!read_reg(bus, addr, 0x75, &who, 1) && (who == 0xaf || who == 0xae)) break;
    }
    if (addr > 0x69) return -1;
    *address = addr;
    *id = who;
    if (write_reg(bus, addr, 0x6b, 0x80)) return -1; /* 复位 */
    rt_thread_mdelay(120);
    if (write_reg(bus, addr, 0x6b, 0x01) || /* 唤醒并选择时钟 */
        write_reg(bus, addr, 0x6c, 0x00) || /* 启用六轴 */
        write_reg(bus, addr, 0x1a, 0x03) || /* 陀螺低通 */
        write_reg(bus, addr, 0x19, 0x09) || /* 100 Hz */
        write_reg(bus, addr, 0x1b, 0x00) || /* ±250 °/s，131 LSB/(°/s) */
        write_reg(bus, addr, 0x1c, 0x00) || /* ±2 g，16384 LSB/g */
        write_reg(bus, addr, 0x1d, 0x03)) return -1;
    rt_thread_mdelay(100);
    return 0;
}

static rt_int16_t be16(const rt_uint8_t *p)
{
    return (rt_int16_t)(((rt_uint16_t)p[0] << 8) | p[1]);
}

int lab_imu_read(struct rt_i2c_bus_device *bus, rt_uint8_t addr, lab_motion_raw *value)
{
    rt_uint8_t b[14];
    if (read_reg(bus, addr, 0x3b, b, sizeof(b))) return -1;
    value->ax = be16(b); value->ay = be16(b + 2); value->az = be16(b + 4);
    /* b[6..7] 是芯片温度，此实验不使用。 */
    value->gx = be16(b + 8); value->gy = be16(b + 10); value->gz = be16(b + 12);
    return 0;
}
