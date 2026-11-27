#ifndef __MAX30102_H
#define __MAX30102_H

#include "stm32f4xx_hal.h"
#include "MAX30102_Algorithm.h"

#define MAX30102_I2C_ADDR       0xAE
#define MAX30102_PART_ID        0x15

HAL_StatusTypeDef MAX30102_Init(void);
HAL_StatusTypeDef MAX30102_ReadSample(uint32_t *red, uint32_t *ir);

#endif
