#include "MAX30102.h"

extern I2C_HandleTypeDef hi2c3;


#define REG_FIFO_WR_PTR     0x04
#define REG_OVF_COUNTER     0x05
#define REG_FIFO_RD_PTR     0x06
#define REG_FIFO_DATA       0x07
#define REG_FIFO_CONFIG     0x08
#define REG_MODE_CONFIG     0x09
#define REG_SPO2_CONFIG     0x0A
#define REG_LED1_PA         0x0C
#define REG_LED2_PA         0x0D
#define REG_PART_ID         0xFF

static HAL_StatusTypeDef WriteReg(uint8_t reg, uint8_t value)
{
  return HAL_I2C_Mem_Write(&hi2c3, MAX30102_I2C_ADDR, reg,I2C_MEMADD_SIZE_8BIT, &value, 1, 100);
                           
}

static HAL_StatusTypeDef ReadRegs(uint8_t reg, uint8_t *data, uint16_t length)
{
  return HAL_I2C_Mem_Read(&hi2c3, MAX30102_I2C_ADDR, reg,I2C_MEMADD_SIZE_8BIT, data, length, 100);
                          
}

HAL_StatusTypeDef MAX30102_Init(void)
{
  uint8_t data[2];
  uint32_t start;
  HAL_StatusTypeDef status;

  status = ReadRegs(REG_PART_ID, data, 1);
  if ((status != HAL_OK) || (data[0] != MAX30102_PART_ID))
  {
    return HAL_ERROR;
  }

  status = WriteReg(REG_MODE_CONFIG, 0x40);
  if (status != HAL_OK) return status;

  start = HAL_GetTick();
  do
  {
    status = ReadRegs(REG_MODE_CONFIG, data, 1);
    if (status != HAL_OK) return status;
    if ((data[0] & 0x40) == 0) break;
  } while ((HAL_GetTick() - start) < 100);

  if ((data[0] & 0x40) != 0) return HAL_TIMEOUT;
  HAL_Delay(10);

  
  status = WriteReg(REG_FIFO_WR_PTR, 0x00);
  if (status != HAL_OK) return status;
  status = WriteReg(REG_OVF_COUNTER, 0x00);
  if (status != HAL_OK) return status;
  status = WriteReg(REG_FIFO_RD_PTR, 0x00);
  if (status != HAL_OK) return status;

  /* 4-sample averaging, FIFO rollover enabled. Effective rate: 25 sps. */
  status = WriteReg(REG_FIFO_CONFIG, 0x50);
  if (status != HAL_OK) return status;
  status = WriteReg(REG_MODE_CONFIG, 0x03);       /* SpO2 mode: Red + IR */
  if (status != HAL_OK) return status;
  status = WriteReg(REG_SPO2_CONFIG, 0x27);       /* 4096 nA, 100 sps, 411 us */
  if (status != HAL_OK) return status;
  status = WriteReg(REG_LED1_PA, 0x24);           /* Red LED current */
  if (status != HAL_OK) return status;
  return WriteReg(REG_LED2_PA, 0x24);             /* IR LED current */
}

HAL_StatusTypeDef MAX30102_ReadSample(uint32_t *red, uint32_t *ir)
{
  uint8_t pointers[3];
  uint8_t data[6];
  uint8_t count;
  HAL_StatusTypeDef status;

  if ((red == 0) || (ir == 0)) return HAL_ERROR;

  /* Reading from FIFO_WR_PTR also returns OVF_COUNTER and FIFO_RD_PTR. */
  status = ReadRegs(REG_FIFO_WR_PTR, pointers, 3);
  if (status != HAL_OK) return status;

  count = (uint8_t)((pointers[0] - pointers[2]) & 0x1F);
  if (count == 0) return HAL_BUSY;

  status = ReadRegs(REG_FIFO_DATA, data, 6);
  if (status != HAL_OK) return status;

  *red = (((uint32_t)data[0] << 16) | ((uint32_t)data[1] << 8) | data[2]) & 0x3FFFF;
  *ir  = (((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 8) | data[5]) & 0x3FFFF;
  return HAL_OK;
}
