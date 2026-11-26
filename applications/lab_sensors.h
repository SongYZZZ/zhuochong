#ifndef LAB_SENSORS_H
#define LAB_SENSORS_H

#include <rtthread.h>
#include <rtdevice.h>
#include "lab_logic.h"

typedef struct {
    rt_int16_t ax, ay, az;
    rt_int16_t gx, gy, gz;
} lab_motion_raw;

int lab_aht_init(struct rt_i2c_bus_device *bus);
int lab_aht_read(struct rt_i2c_bus_device *bus, lab_aht_value *value);
int lab_ap_init(struct rt_i2c_bus_device *bus);
int lab_ap_read(struct rt_i2c_bus_device *bus, lab_light_value *value);
int lab_imu_init(struct rt_i2c_bus_device *bus, rt_uint8_t *address, rt_uint8_t *id);
int lab_imu_read(struct rt_i2c_bus_device *bus, rt_uint8_t address, lab_motion_raw *value);

#endif
