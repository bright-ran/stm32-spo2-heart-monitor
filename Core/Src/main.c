/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "cmsis_os.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "stdio.h"
#include <string.h>
#include "TMP117.h"
#include "MAX30102.h"
#include "bsp_nt35510_lcd.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
typedef struct {
    uint32_t red;
    uint32_t ir;
} PPG_Data_t;

typedef enum { PPG_OFFLINE, NO_FINGER, COLLECTING, WINDOW_READY } PPG_State;
typedef struct {
    int32_t hr, spo2;          /* -1 means unavailable */
    PPG_State state;
    float temp;
    uint8_t temp_ok;
} Readings;
/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define FINGER_THRESHOLD 50000U
#define STEP_SAMPLES FreqS
#define PPG_GAP UINT32_MAX  /* outside 18-bit ADC range */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;
I2C_HandleTypeDef hi2c3;

SPI_HandleTypeDef hspi1;

UART_HandleTypeDef huart1;

SRAM_HandleTypeDef hsram3;

osThreadId_t PPGTaskHandle;
const osThreadAttr_t PPGTask_attributes = {
  .name = "PPGTask",
  .stack_size = 512 * 4,
  .priority = (osPriority_t) osPriorityHigh,
};
osThreadId_t LEDTaskHandle;
const osThreadAttr_t LEDTask_attributes = {
  .name = "LEDTask",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};
osThreadId_t AlgorithmTaskHandle;
const osThreadAttr_t AlgorithmTask_attributes = {
  .name = "AlgorithmTask",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityAboveNormal,
};
osThreadId_t TempTaskHandle;
const osThreadAttr_t TempTask_attributes = {
  .name = "TempTask",
  .stack_size = 256 * 4,
  .priority = (osPriority_t) osPriorityBelowNormal,
};
osThreadId_t UARTTaskHandle;
const osThreadAttr_t UARTTask_attributes = {
  .name = "UARTTask",
  .stack_size = 512 * 4,
  .priority = (osPriority_t) osPriorityLow,
};
osMessageQueueId_t myQueue01Handle;
const osMessageQueueAttr_t myQueue01_attributes = { .name = "myQueue01" };
osMessageQueueId_t myQueue02Handle;
const osMessageQueueAttr_t myQueue02_attributes = { .name = "myQueue02" };
osMutexId_t DataMutexHandle;
const osMutexAttr_t DataMutex_attributes = { .name = "DataMutex" };
/* USER CODE BEGIN PV */
static Readings latest = {-1, -1, PPG_OFFLINE, 0.0f, 0};
/* Watch these in Keil. Counts refer to the software queues only. */
static volatile uint32_t sampleDrops, waveDrops, ppgRestarts;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_FSMC_Init(void);
static void MX_I2C3_Init(void);
static void MX_SPI1_Init(void);
void StartPPGTask(void *argument);
void StartLEDTask(void *argument);
void StartAlgorithmTask(void *argument);
void StartTempTask(void *argument);
void StartUARTTask(void *argument);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
int fputc(int ch, FILE *f)
{
    uint8_t c = (uint8_t)ch;
    (void)f;
    return HAL_UART_Transmit(&huart1, &c, 1, 20) == HAL_OK ? ch : EOF;
}

static uint32_t ticks_ms(uint32_t ms)
{
    return (ms * osKernelGetTickFreq() + 999U) / 1000U;
}

static void publish_ppg(PPG_State state, int32_t hr, int32_t spo2)
{
    if (osMutexAcquire(DataMutexHandle, osWaitForever) != osOK) Error_Handler();
    latest.state = state;
    latest.hr = hr;
    latest.spo2 = spo2;
    osMutexRelease(DataMutexHandle);
}

static Readings snapshot(void)
{
    Readings copy;
    if (osMutexAcquire(DataMutexHandle, osWaitForever) != osOK) Error_Handler();
    copy = latest;
    osMutexRelease(DataMutexHandle);
    return copy;
}

/* Only the acquisition task calls this. Do not join discontinuous windows. */
static void flush_samples(void)
{
    const PPG_Data_t gap = { PPG_GAP, 0 };
    if (osMessageQueueReset(myQueue01Handle) != osOK ||
        osMessageQueuePut(myQueue01Handle, &gap, 0, 0) != osOK ||
        osMessageQueueReset(myQueue02Handle) != osOK)
        Error_Handler();
}

static void process_sample(PPG_Data_t p)
{
    static uint32_t red[BUFFER_SIZE], ir[BUFFER_SIZE];
    static uint32_t used;
    int32_t hr, spo2;
    int8_t hr_ok, spo2_ok;
    if (p.red == PPG_GAP || p.ir < FINGER_THRESHOLD) {
        used = 0;
        publish_ppg(p.red == PPG_GAP ? PPG_OFFLINE : NO_FINGER, -1, -1);
        return;
    }
    if (used == 0) publish_ppg(COLLECTING, -1, -1);
    red[used] = p.red;
    ir[used++] = p.ir;
    if (used < BUFFER_SIZE) return;

    maxim_heart_rate_and_oxygen_saturation(ir, BUFFER_SIZE, red,
                                          &spo2, &spo2_ok, &hr, &hr_ok);
    /* Keep the original project's display limits. */
    if (!hr_ok || hr < 40 || hr > 200) hr = -1;
    if (!spo2_ok || spo2 < 70 || spo2 > 100) spo2 = -1;
    publish_ppg(WINDOW_READY, hr, spo2);
    used = BUFFER_SIZE - STEP_SAMPLES;
    memmove(red, red + STEP_SAMPLES, used * sizeof(red[0]));
    memmove(ir, ir + STEP_SAMPLES, used * sizeof(ir[0]));
}

/* Same text positions as the current BSP. Its normal API cannot blank temp. */
static void draw_field(uint16_t y, char *text)
{
    LCD_SetColors(WHITE, BLACK);
    NT35510_Clear(160, y, 128, 32);
    NT35510_DisplayStringEx(160, y, 32, 32, (uint8_t *)text, 0);
}

static void draw_readings(Readings r)
{
    char buf[16];
    if (r.temp_ok) {
        NT35510_VitalSigns_Update(r.hr, r.spo2, r.temp);
        return;
    }
    if (r.hr >= 0) snprintf(buf, sizeof buf, "%ld", (long)r.hr);
    draw_field(60, r.hr < 0 ? "---" : buf);
    if (r.spo2 >= 0) snprintf(buf, sizeof buf, "%ld", (long)r.spo2);
    draw_field(140, r.spo2 < 0 ? "---" : buf);
    draw_field(220, "---");
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

/* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_I2C1_Init();
  MX_USART1_UART_Init();
  MX_FSMC_Init();
  MX_I2C3_Init();
  MX_SPI1_Init();
  /* USER CODE BEGIN 2 */
  /* PG6 is active-low flash CS. The repo font driver accesses SPI DR directly. */
  HAL_GPIO_WritePin(GPIOG, GPIO_PIN_6, GPIO_PIN_SET);
  __HAL_SPI_ENABLE(&hspi1);
  printf("\r\nBoot: LCD init\r\n");
  NT35510_Init();
  NT35510_VitalSigns_Init();
  NT35510_Waveform_Init();
  printf("Boot: RTOS init\r\n");
/* USER CODE END 2 */
  if (osKernelInitialize() != osOK) Error_Handler();
  DataMutexHandle = osMutexNew(&DataMutex_attributes);
  /* USER CODE BEGIN RTOS_MUTEX */
  if (!DataMutexHandle) Error_Handler();
  /* USER CODE END RTOS_MUTEX */
  /* USER CODE BEGIN RTOS_SEMAPHORES */
  /* USER CODE END RTOS_SEMAPHORES */
  /* USER CODE BEGIN RTOS_TIMERS */
  /* USER CODE END RTOS_TIMERS */
  myQueue01Handle = osMessageQueueNew(64, sizeof(PPG_Data_t), &myQueue01_attributes);
  myQueue02Handle = osMessageQueueNew(32, sizeof(PPG_Data_t), &myQueue02_attributes);
  /* USER CODE BEGIN RTOS_QUEUES */
  if (!myQueue01Handle || !myQueue02Handle ||
      osMessageQueueGetMsgSize(myQueue01Handle) != sizeof(PPG_Data_t) ||
      osMessageQueueGetMsgSize(myQueue02Handle) != sizeof(PPG_Data_t))
      Error_Handler();
  /* USER CODE END RTOS_QUEUES */
  PPGTaskHandle = osThreadNew(StartPPGTask, NULL, &PPGTask_attributes);
  LEDTaskHandle = osThreadNew(StartLEDTask, NULL, &LEDTask_attributes);
  AlgorithmTaskHandle = osThreadNew(StartAlgorithmTask, NULL, &AlgorithmTask_attributes);
  TempTaskHandle = osThreadNew(StartTempTask, NULL, &TempTask_attributes);
  UARTTaskHandle = osThreadNew(StartUARTTask, NULL, &UARTTask_attributes);

  /* USER CODE BEGIN RTOS_THREADS */
  if (!PPGTaskHandle || !LEDTaskHandle || !AlgorithmTaskHandle ||
      !TempTaskHandle || !UARTTaskHandle) Error_Handler();
  /* USER CODE END RTOS_THREADS */
  /* USER CODE BEGIN RTOS_EVENTS */
  /* USER CODE END RTOS_EVENTS */
  osKernelStart();

  /* USER CODE BEGIN WHILE */
  Error_Handler(); /* Scheduler returned unexpectedly */
  while (1)
  {
    /* USER CODE END WHILE */
    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 25;
  RCC_OscInitStruct.PLL.PLLN = 336;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 100000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief I2C3 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C3_Init(void)
{

  /* USER CODE BEGIN I2C3_Init 0 */

  /* USER CODE END I2C3_Init 0 */

  /* USER CODE BEGIN I2C3_Init 1 */

  /* USER CODE END I2C3_Init 1 */
  hi2c3.Instance = I2C3;
  hi2c3.Init.ClockSpeed = 100000;
  hi2c3.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c3.Init.OwnAddress1 = 0;
  hi2c3.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c3.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c3.Init.OwnAddress2 = 0;
  hi2c3.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c3.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c3) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C3_Init 2 */

  /* USER CODE END I2C3_Init 2 */

}

/**
  * @brief SPI1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI1_Init(void)
{

  /* USER CODE BEGIN SPI1_Init 0 */

  /* USER CODE END SPI1_Init 0 */

  /* USER CODE BEGIN SPI1_Init 1 */

  /* USER CODE END SPI1_Init 1 */
  /* SPI1 parameter configuration*/
  hspi1.Instance = SPI1;
  hspi1.Init.Mode = SPI_MODE_MASTER;
  hspi1.Init.Direction = SPI_DIRECTION_2LINES;
  hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi1.Init.NSS = SPI_NSS_SOFT;
  hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
  hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi1.Init.CRCPolynomial = 10;
  if (HAL_SPI_Init(&hspi1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI1_Init 2 */

  /* USER CODE END SPI1_Init 2 */

}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOF, GPIO_PIN_9|GPIO_PIN_11, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOG, GPIO_PIN_6, GPIO_PIN_RESET);

  /*Configure GPIO pins : PF9 PF11 */
  GPIO_InitStruct.Pin = GPIO_PIN_9|GPIO_PIN_11;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);

  /*Configure GPIO pin : PG6 */
  GPIO_InitStruct.Pin = GPIO_PIN_6;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* FSMC initialization function */
static void MX_FSMC_Init(void)
{

  /* USER CODE BEGIN FSMC_Init 0 */

  /* USER CODE END FSMC_Init 0 */

  FSMC_NORSRAM_TimingTypeDef Timing = {0};
  FSMC_NORSRAM_TimingTypeDef ExtTiming = {0};

  /* USER CODE BEGIN FSMC_Init 1 */

  /* USER CODE END FSMC_Init 1 */

  /** Perform the SRAM3 memory initialization sequence
  */
  hsram3.Instance = FSMC_NORSRAM_DEVICE;
  hsram3.Extended = FSMC_NORSRAM_EXTENDED_DEVICE;
  /* hsram3.Init */
  hsram3.Init.NSBank = FSMC_NORSRAM_BANK3;
  hsram3.Init.DataAddressMux = FSMC_DATA_ADDRESS_MUX_DISABLE;
  hsram3.Init.MemoryType = FSMC_MEMORY_TYPE_SRAM;
  hsram3.Init.MemoryDataWidth = FSMC_NORSRAM_MEM_BUS_WIDTH_16;
  hsram3.Init.BurstAccessMode = FSMC_BURST_ACCESS_MODE_DISABLE;
  hsram3.Init.WaitSignalPolarity = FSMC_WAIT_SIGNAL_POLARITY_LOW;
  hsram3.Init.WrapMode = FSMC_WRAP_MODE_DISABLE;
  hsram3.Init.WaitSignalActive = FSMC_WAIT_TIMING_BEFORE_WS;
  hsram3.Init.WriteOperation = FSMC_WRITE_OPERATION_ENABLE;
  hsram3.Init.WaitSignal = FSMC_WAIT_SIGNAL_DISABLE;
  hsram3.Init.ExtendedMode = FSMC_EXTENDED_MODE_ENABLE;
  hsram3.Init.AsynchronousWait = FSMC_ASYNCHRONOUS_WAIT_DISABLE;
  hsram3.Init.WriteBurst = FSMC_WRITE_BURST_DISABLE;
  hsram3.Init.PageSize = FSMC_PAGE_SIZE_NONE;
  /* Timing */
  Timing.AddressSetupTime = 15;
  Timing.AddressHoldTime = 15;
  Timing.DataSetupTime = 255;
  Timing.BusTurnAroundDuration = 15;
  Timing.CLKDivision = 16;
  Timing.DataLatency = 17;
  Timing.AccessMode = FSMC_ACCESS_MODE_A;
  /* ExtTiming */
  ExtTiming.AddressSetupTime = 15;
  ExtTiming.AddressHoldTime = 15;
  ExtTiming.DataSetupTime = 255;
  ExtTiming.BusTurnAroundDuration = 15;
  ExtTiming.CLKDivision = 16;
  ExtTiming.DataLatency = 17;
  ExtTiming.AccessMode = FSMC_ACCESS_MODE_A;

  if (HAL_SRAM_Init(&hsram3, &Timing, &ExtTiming) != HAL_OK)
  {
    Error_Handler( );
  }

  /* USER CODE BEGIN FSMC_Init 2 */

  /* USER CODE END FSMC_Init 2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/* USER CODE BEGIN Header_StartPPGTask */
/* USER CODE END Header_StartPPGTask */
void StartPPGTask(void *argument)
{
  /* USER CODE BEGIN 5 */
    (void)argument;
    PPG_Data_t p;
    uint32_t last;
    HAL_StatusTypeDef rc;
    for (;;) {
        if (MAX30102_Init() != HAL_OK) {
            ++ppgRestarts;
            osDelay(ticks_ms(2000));
            continue;
        }
        last = HAL_GetTick();
        for (;;) {
            rc = MAX30102_ReadSample(&p.red, &p.ir);
            if (rc == HAL_OK) {
                last = HAL_GetTick();
                if (osMessageQueuePut(myQueue01Handle, &p, 0, 0) != osOK) {
                    ++sampleDrops;
                    flush_samples();
                    osDelay(1);
                    continue;
                }
                if (osMessageQueuePut(myQueue02Handle, &p, 0, 0) != osOK)
                    ++waveDrops;
                osDelay(1);
            } else if (rc == HAL_BUSY && HAL_GetTick() - last < 500U) {
                osDelay(ticks_ms(10));
            } else {
                ++ppgRestarts;
                flush_samples();
                osDelay(ticks_ms(1000));
                break;
            }
        }
    }
  /* USER CODE END 5 */
}

/* USER CODE BEGIN Header_StartLEDTask */
/* USER CODE END Header_StartLEDTask */
void StartLEDTask(void *argument)
{
  /* USER CODE BEGIN StartLEDTask */
    (void)argument;
    /* The CubeMX task is named LEDTask. It owns the NT35510 LCD. */
    PPG_Data_t wave;
    uint32_t last = osKernelGetTickCount() - ticks_ms(500);
    for (;;) {
        if (osMessageQueueGet(myQueue02Handle, &wave, NULL, ticks_ms(40)) == osOK)
            NT35510_Waveform_Push(wave.red, wave.ir);
        if (osKernelGetTickCount() - last >= ticks_ms(500)) {
            last = osKernelGetTickCount();
            draw_readings(snapshot());
        }
    }
  /* USER CODE END StartLEDTask */
}

/* USER CODE BEGIN Header_StartAlgorithmTask */
/* USER CODE END Header_StartAlgorithmTask */
void StartAlgorithmTask(void *argument)
{
  /* USER CODE BEGIN StartAlgorithmTask */
    (void)argument;
    PPG_Data_t p;
    for (;;) {
        if (osMessageQueueGet(myQueue01Handle, &p, NULL, ticks_ms(600)) != osOK)
            { p.red = PPG_GAP; p.ir = 0; }
        process_sample(p);
    }
  /* USER CODE END StartAlgorithmTask */
}

/* USER CODE BEGIN Header_StartTempTask */
/* USER CODE END Header_StartTempTask */
void StartTempTask(void *argument)
{
  /* USER CODE BEGIN StartTempTask */
    (void)argument;
    float t;
    HAL_StatusTypeDef rc;
    for (;;) {
        rc = TMP117_ReadTemperature(&t);
        if (osMutexAcquire(DataMutexHandle, osWaitForever) != osOK) Error_Handler();
        latest.temp_ok = (rc == HAL_OK);
        if (latest.temp_ok) latest.temp = t;
        osMutexRelease(DataMutexHandle);
        osDelay(ticks_ms(1000));
    }
  /* USER CODE END StartTempTask */
}

/* USER CODE BEGIN Header_StartUARTTask */
/* USER CODE END Header_StartUARTTask */
void StartUARTTask(void *argument)
{
  /* USER CODE BEGIN StartUARTTask */
    (void)argument;
    static const char *const names[] = {
        "offline", "no finger", "collecting", "window ready"
    };
    Readings r;
    for (;;) {
        r = snapshot();
        printf("PPG=%s HR=%ld SpO2=%ld Temp=", names[r.state],
               (long)r.hr, (long)r.spo2);
        if (r.temp_ok) printf("%.2f C", (double)r.temp);
        else printf("---");
        printf(" drops=%lu waveDrops=%lu retries=%lu\r\n",
               (unsigned long)sampleDrops, (unsigned long)waveDrops,
               (unsigned long)ppgRestarts);
        osDelay(ticks_ms(1000));
    }
  /* USER CODE END StartUARTTask */
}


void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  /* USER CODE BEGIN Callback 0 */
  /* USER CODE END Callback 0 */
  if (htim->Instance == TIM6) HAL_IncTick();
  /* USER CODE BEGIN Callback 1 */
  /* USER CODE END Callback 1 */
}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
