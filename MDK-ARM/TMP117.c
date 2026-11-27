#include "TMP117.h"

extern I2C_HandleTypeDef hi2c1;

HAL_StatusTypeDef TMP117_ReadRawData(int16_t *raw)
{
  uint8_t buf[2] = {0};
  HAL_StatusTypeDef status;

  if (raw == 0)
  {
    return HAL_ERROR;
  }

  status = HAL_I2C_Mem_Read(&hi2c1, TMP117_ADDR, TMP117_REG_TEMP,
                            I2C_MEMADD_SIZE_8BIT, buf, 2, 100);
  if (status == HAL_OK)
  {
    *raw = (int16_t)(((uint16_t)buf[0] << 8) | buf[1]);
  }

  return status;
}

HAL_StatusTypeDef TMP117_ReadTemperature(float *temperature)
{
  int16_t raw;
  HAL_StatusTypeDef status;

  if (temperature == 0)
  {
    return HAL_ERROR;
  }

  status = TMP117_ReadRawData(&raw);
  if (status == HAL_OK)
  {
    *temperature = (float)raw * 0.0078125f;
  }

  return status;
}
