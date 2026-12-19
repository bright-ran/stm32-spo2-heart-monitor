<a name="zh"></a>

# STM32 血氧与心率监测仪

[English](#english) · [快速开始](#zh-start) · [硬件接线](#zh-wiring) · [FreeRTOS 任务](#zh-tasks) · [串口与排查](#zh-logs)

基于 **STM32F407ZGT6 和 FreeRTOS** 的嵌入式监测项目。MAX30102 采集红光（RED）和红外光（IR）信号，固件据此估算心率与血氧饱和度（SpO₂），同时通过 TMP117 读取温度。

NT35510 屏幕上方显示心率、血氧和温度，下方逐点绘制两路光电容积脉搏波（PPG）。**绿线显示红外信号（IR），红线显示红光信号（RED）**。两条波形分别自动调整显示量程，扫到右端后从左端重新绘制。串口同步输出测量状态和队列投递失败次数，方便对照波形调试。

> 本项目用于嵌入式开发与信号处理学习。读数未经临床验证，TMP117 显示的是传感器所在位置的温度。请勿将读数用于医疗诊断。

<a name="zh-start"></a>

## 快速开始

1. 克隆工程。仓库已包含 STM32F4 HAL、CMSIS 和 FreeRTOS 源码，可直接打开 Keil 工程。

   ```bash
   git clone https://github.com/bright-ran/stm32-spo2-heart-monitor.git
   cd stm32-spo2-heart-monitor
   ```

2. 按下表接线。工程使用 **25 MHz 外部晶振**，系统时钟为 **168 MHz**。如果开发板晶振频率不同，请先核对时钟配置。
3. 用 Keil µVision 5 打开 [MDK-ARM/IIC.uvprojx](MDK-ARM/IIC.uvprojx)，选择 `IIC` 目标。工程记录的工具链为 Arm Compiler 5.06 Update 7 和 `Keil.STM32F4xx_DFP` 2.15.0。
4. 执行 **Rebuild all target files**，通过 SWD 下载固件。打开串口终端，设为 **115200、8N1**，复位开发板。
5. 将手指轻放在 MAX30102 上并保持静止。串口进入 `collecting` 后约 4 秒完成首个计算窗口。若信号不足，数值仍可能显示为 `---`。

<a name="zh-wiring"></a>

## 硬件接线

| 模块 | 接口 | STM32 引脚 |
| --- | --- | --- |
| MAX30102 | I²C3，7 位地址 `0x57` | SCL → PA8，SDA → PC9 |
| TMP117 | I²C1，7 位地址 `0x48` | SCL → PB6，SDA → PB7 |
| NT35510 LCD | FSMC Bank 1 / NORSRAM3，16 位 8080 并口 | CS → PG10，DC → PF0，RD → PD4，WR → PD5，背光 → PF9，复位 → PF11 |
| 外部字库 Flash（驱动目标为 W25Q128） | SPI1 | SCK → PB3，MISO → PB4，MOSI → PB5，CS → PG6 |
| 串口日志 | USART1 | TX → PA9，RX → PA10，与串口适配器共地 |
| 调试下载 | SWD | SWDIO → PA13，SWCLK → PA14 |

LCD 数据线按 D0 至 D15 的顺序连接到 `PD14, PD15, PD0, PD1, PE7–PE15, PD8–PD10`。完整引脚分配见 [IIC.ioc](IIC.ioc)。

**中文字库**需要单独准备。[字体驱动](MDK-ARM/fonts.c)按 GB2312 区位顺序从外部 SPI Flash 读取 32×32 点阵，起始偏移为 [fonts.h](MDK-ARM/fonts.h) 中的 `GBKCODE_START_ADDRESS`（`0x4E6000`）。仓库未附字库镜像。若数字和波形正常但中文缺失，请检查字库内容、偏移和 SPI 接线。

<a name="zh-tasks"></a>

## FreeRTOS 任务

[main.c](Core/Src/main.c) 通过 CMSIS-RTOS2 创建 5 个应用任务。SysTick 驱动 FreeRTOS，TIM6 为 HAL 提供时基。[FreeRTOSConfig.h](Core/Inc/FreeRTOSConfig.h) 将系统节拍设为 1 kHz，FreeRTOS 堆设为 24 KiB。

| 任务 | 优先级 | 栈大小 | 工作方式 |
| --- | --- | ---: | --- |
| `PPGTask` | High | 2 KiB | 轮询 MAX30102 FIFO，将每组样本分别发给算法和显示任务。通信失败或持续无数据时重试初始化。 |
| `AlgorithmTask` | AboveNormal | 4 KiB | 检测手指，维护滑动窗口，调用 [Maxim 参考算法](MDK-ARM/MAX30102_Algorithm.c)估算心率和 SpO₂。 |
| `LEDTask` | Normal | 4 KiB | 驱动 LCD，收到样本就绘制波形，约每 500 ms 刷新数值。 |
| `TempTask` | BelowNormal | 1 KiB | 约每秒通过 I²C1 [读取一次温度](MDK-ARM/TMP117.c)。 |
| `UARTTask` | Low | 2 KiB | 约每秒输出一次测量快照和诊断计数。 |

### 从采样到显示

- **采样**：[MAX30102 驱动](MDK-ARM/MAX30102.c)设置为每秒采样 100 次，每 4 次取平均，FIFO 每秒输出约 25 组 RED/IR 数据。
- **分发**：`myQueue01` 为算法缓存 64 组样本，`myQueue02` 为波形缓存 32 组样本。显示任务和串口任务通过 `DataMutex` 读取同一份测量结果，复制完成后释放锁，再绘图或打印。
- **计算**：首个窗口包含 100 组样本。之后保留 75 组，每新增 25 组重新计算一次，约每秒更新一次结果。IR 低于 `FINGER_THRESHOLD`（默认 50,000）或检测到采样中断时，算法清空窗口并撤下旧读数。

<a name="zh-logs"></a>

## 串口与排查

以下示例展示从未放手指到完成第一次计算的过程。数值仅用于说明日志格式。

```text
PPG=no finger HR=-1 SpO2=-1 Temp=26.50 C drops=0 waveDrops=0 retries=0
PPG=collecting HR=-1 SpO2=-1 Temp=26.50 C drops=0 waveDrops=0 retries=0
PPG=window ready HR=75 SpO2=98 Temp=26.50 C drops=0 waveDrops=0 retries=0
```

| 现象 | 含义与排查 |
| --- | --- |
| `offline` 或 `retries` 持续增加 | 检查 MAX30102 供电与 I²C3 接线。`retries` 记录初始化失败和采集超时等重试事件。 |
| `no finger` 与 `collecting` 反复切换 | 检查手指是否稳定覆盖传感器，并对照 IR 读数检查检测阈值。 |
| `window ready` 但 HR 或 SpO₂ 为 `-1` | 窗口已完成计算，该项未通过有效性或显示范围检查。LCD 显示 `---`。 |
| `Temp=---` | 暂无有效温度读数，检查 TMP117 地址与 I²C1 接线。 |
| `drops` 或 `waveDrops` 增加 | 分别表示算法或波形队列投递失败。前者会重建采样窗口。两个计数都不统计传感器硬件 FIFO 的溢出。 |

## 用 CubeMX 重新生成代码

> **先检查队列元素大小。** [IIC.ioc](IIC.ioc) 记录的是 `uint16_t`（2 字节），而 [main.c](Core/Src/main.c) 的两个队列均使用 `PPG_Data_t`（两个 `uint32_t`，共 8 字节）。重新生成可能把队列改回 2 字节，触发启动时的大小检查。请在 CubeMX 中将两个队列的元素类型设为 `PPG_Data_t`，或在生成后恢复两处 `sizeof(PPG_Data_t)`，再检查差异并编译。

工程记录的版本为 STM32CubeMX 6.17.0、STM32CubeF4 1.28.3。

## LCD 显示范围

若红色波形底部被截断，请核对 [LCD 尺寸定义](MDK-ARM/bsp_nt35510_lcd.h)和[波形布局](MDK-ARM/bsp_nt35510_lcd.c)。当前竖屏配置为 480×800，红色波形框从 Y=560 开始，高 260 像素，底边超出当前显示范围。

## 许可证

本项目采用 [MIT 许可证](LICENSE)。[FreeRTOS](Middlewares/Third_Party/FreeRTOS/Source/LICENSE)、STM32 HAL、CMSIS 和 Maxim 算法等第三方代码保留各自的许可与版权声明。

---

## English

### STM32 SpO₂ and Heart Rate Monitor

[中文](#zh) · [Quick start](#quick-start) · [Wiring](#wiring) · [FreeRTOS tasks](#freertos-tasks) · [Serial diagnostics](#serial-diagnostics)

This **STM32F407ZGT6 and FreeRTOS** project estimates heart rate and oxygen saturation (SpO₂) from the red and infrared channels of a MAX30102. A TMP117 measures temperature at the sensor.

The NT35510 LCD shows all three readings above two live photoplethysmography (PPG) traces. **The green trace shows the infrared channel (IR). The red trace shows the red-light channel (RED).** Each trace scales independently and sweeps from left to right. The serial log reports the acquisition state and queue drops alongside the readings.

> This project is for learning embedded programming and signal processing. The readings have not been clinically validated. The TMP117 measures local sensor temperature. Do not use these readings for medical diagnosis.

### Quick start

1. Clone the repository. It includes the STM32F4 HAL, CMSIS and FreeRTOS sources. You can build the Keil project directly.

   ```bash
   git clone https://github.com/bright-ran/stm32-spo2-heart-monitor.git
   cd stm32-spo2-heart-monitor
   ```

2. Connect the modules as shown below. The clock configuration assumes a **25 MHz external crystal** and a **168 MHz system clock**. Check the clock settings if your board uses a different crystal.
3. Open [MDK-ARM/IIC.uvprojx](MDK-ARM/IIC.uvprojx) in Keil µVision 5 and select the `IIC` target. The project specifies Arm Compiler 5.06 Update 7 and `Keil.STM32F4xx_DFP` 2.15.0.
4. Select **Rebuild all target files**, flash the board over SWD, open a serial terminal at **115200 baud, 8N1** and reset the board.
5. Rest a finger on the MAX30102 and keep it still. The first calculation takes about four seconds after the log reports `collecting`. A weak signal may still produce `---` on the display.

### Wiring

| Module | Interface | STM32 pins |
| --- | --- | --- |
| MAX30102 | I²C3, 7-bit address `0x57` | SCL → PA8, SDA → PC9 |
| TMP117 | I²C1, 7-bit address `0x48` | SCL → PB6, SDA → PB7 |
| NT35510 LCD | FSMC Bank 1 / NORSRAM3, 16-bit 8080 bus | CS → PG10, DC → PF0, RD → PD4, WR → PD5, backlight → PF9, reset → PF11 |
| External font flash (driver targets W25Q128) | SPI1 | SCK → PB3, MISO → PB4, MOSI → PB5, CS → PG6 |
| Serial log | USART1 | TX → PA9, RX → PA10, common ground with the serial adapter |
| Programming and debug | SWD | SWDIO → PA13, SWCLK → PA14 |

LCD data lines D0 through D15 map to `PD14, PD15, PD0, PD1, PE7–PE15, PD8–PD10`, respectively. See [IIC.ioc](IIC.ioc) for the full pin map.

**Chinese labels require a separate font image.** The [font driver](MDK-ARM/fonts.c) reads 32×32 glyphs in GB2312 row and column order from external SPI flash. The base offset is `GBKCODE_START_ADDRESS` (`0x4E6000`) in [fonts.h](MDK-ARM/fonts.h). The repository does not include the image. If numbers and traces appear but labels are missing, check the font image, offset and SPI wiring.

### FreeRTOS tasks

[main.c](Core/Src/main.c) creates five application tasks through CMSIS-RTOS2. SysTick drives FreeRTOS and TIM6 supplies the HAL time base. [FreeRTOSConfig.h](Core/Inc/FreeRTOSConfig.h) sets a 1 kHz tick and a 24 KiB FreeRTOS heap.

| Task | Priority | Stack | Behavior |
| --- | --- | ---: | --- |
| `PPGTask` | High | 2 KiB | Polls the MAX30102 FIFO and sends each sample to the algorithm and display queues. Retries initialization after communication errors or a data timeout. |
| `AlgorithmTask` | AboveNormal | 4 KiB | Detects finger contact, maintains the sliding window and runs the [Maxim reference algorithm](MDK-ARM/MAX30102_Algorithm.c). |
| `LEDTask` | Normal | 4 KiB | Drives the LCD, plots incoming samples and refreshes the numeric readings about every 500 ms. |
| `TempTask` | BelowNormal | 1 KiB | [Reads the TMP117](MDK-ARM/TMP117.c) over I²C1 about once a second. |
| `UARTTask` | Low | 2 KiB | Prints a snapshot of the readings and diagnostic counters about once a second. |

#### From sensor to screen

- **Acquisition.** The [MAX30102 driver](MDK-ARM/MAX30102.c) selects 100 samples per second with four-sample averaging. The FIFO delivers about 25 RED/IR pairs per second.
- **Distribution.** `myQueue01` holds 64 pairs for the algorithm and `myQueue02` holds 32 for the waveform display. The LCD and UART tasks copy the latest readings under `DataMutex`, then release the mutex before drawing or printing.
- **Calculation.** The first window contains 100 pairs. The algorithm retains 75 and takes 25 new pairs per update, producing a new estimate about once a second. An IR reading below `FINGER_THRESHOLD` (50,000 by default) or a detected sample gap clears the window and invalidates the previous readings.

### Serial diagnostics

These illustrative log lines show the transition from an uncovered sensor to a completed window.

```text
PPG=no finger HR=-1 SpO2=-1 Temp=26.50 C drops=0 waveDrops=0 retries=0
PPG=collecting HR=-1 SpO2=-1 Temp=26.50 C drops=0 waveDrops=0 retries=0
PPG=window ready HR=75 SpO2=98 Temp=26.50 C drops=0 waveDrops=0 retries=0
```

| Observation | What to check |
| --- | --- |
| `offline` or rising `retries` | Check MAX30102 power and I²C3 wiring. Retries include initialization failures and acquisition timeouts. |
| Repeated transitions between `no finger` and `collecting` | Keep the sensor covered and compare the IR level with the contact threshold. |
| `window ready` with HR or SpO₂ at `-1` | The calculation ran, but that reading failed the validity or display range check. The LCD shows `---`. |
| `Temp=---` | No valid temperature is available. Check the TMP117 address and I²C1 wiring. |
| Rising `drops` or `waveDrops` | These count failed sends to the algorithm and waveform queues, respectively. An algorithm queue failure resets the window. Neither counter measures hardware FIFO overflow. |

### Regenerating with CubeMX

> **Check the queue item size first.** [IIC.ioc](IIC.ioc) specifies `uint16_t` (2 bytes) for both queues. [main.c](Core/Src/main.c) uses `PPG_Data_t` (two `uint32_t` fields, 8 bytes). Regenerating can restore the 2-byte size and trigger the startup check. Set both item types to `PPG_Data_t` in CubeMX or restore both `sizeof(PPG_Data_t)` expressions after generation. Review the diff before rebuilding.

The project records STM32CubeMX 6.17.0 and STM32CubeF4 1.28.3.

### LCD dimensions

If the lower trace is clipped, compare the [LCD dimensions](MDK-ARM/bsp_nt35510_lcd.h) with the [waveform layout](MDK-ARM/bsp_nt35510_lcd.c). The current portrait configuration is 480×800. The red trace frame starts at Y=560 and is 260 pixels tall, so its bottom edge falls outside the configured display area.

### License

This project uses the [MIT License](LICENSE). Third-party components, including [FreeRTOS](Middlewares/Third_Party/FreeRTOS/Source/LICENSE), STM32 HAL, CMSIS and the Maxim algorithm, retain their respective licenses and copyright notices.
