#ifndef __TMP117_H
#define __TMP117_H
#include "stm32f4xx_hal.h"
#define TMP117_ADDR     0x90
#define TMP117_REG_TEMP     0x00    
#define TMP117_REG_CONFIG   0x01    
#define TMP117_REG_ID       0x0D   


HAL_StatusTypeDef TMP117_ReadRawData(int16_t *raw);
HAL_StatusTypeDef TMP117_ReadTemperature(float *temperature);


#endif