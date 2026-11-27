# STM32 血氧心率监测仪（stm32-spo2-heart-monitor）

基于 **STM32F407** + **MAX30102** + **TMP117** + **NT35510 LCD** 的便携式血氧 / 心率 / 体温监测设备，支持在 LCD 上以**示波器式逐点滚动**方式实时显示未经算法处理的原始波形。

## 功能特性

- **心率 / 血氧测量**：MAX30102 采集 RED / IR 原始光电信号，经 Maxim 官方算法计算心率（bpm）与血氧饱和度（%）
- **原始波形实时显示**：LCD 下半屏开辟两条波形带，绿色显示 IR（心率信号）、红色显示 RED（血氧信号），每采到一个样本画一列，写满后循环覆盖，量程自适应跟随信号幅度
- **体温测量**：TMP117 高精度数字温度传感器，显示分辨率 0.1 ℃
- **串口日志**：USART1（115200 8N1）实时输出温度、心率、血氧及状态信息
- **手指检测**：IR 信号强度低于阈值时提示无手指，避免无效计算

## 硬件组成

| 模块 | 型号 | 接口 | 说明 |
|------|------|------|------|
| 主控 | STM32F407ZGT6 | - | 168 MHz |
| 血氧心率传感器 | MAX30102 | I2C3 | RED + IR 双通道，SpO2 模式，100 sps / 4 次平均 |
| 温度传感器 | TMP117 | I2C1 | 高精度数字体温计 |
| 显示屏 | NT35510 LCD | FSMC Bank1 NORSRAM3 | 480×854，8080 并口 |
| 日志输出 | - | USART1 | 115200 8N1 |

具体引脚分配请查看 CubeMX 配置文件 `IIC.ioc`。

## 软件环境

- Keil MDK 5（µVision）
- STM32CubeMX（如需重新生成底层代码，打开 `IIC.ioc`）
- STM32F4xx HAL 库（已包含在 `Drivers/` 中，无需额外安装）

## 快速开始

1. 克隆本仓库：

   ```bash
   git clone https://github.com/bright-ran/stm32-spo2-heart-monitor.git
   ```

2. 用 Keil MDK 打开工程文件 `MDK-ARM/IIC.uvprojx`；
3. 按 `IIC.ioc` 中的引脚配置连接 MAX30102、TMP117 和 LCD；
4. 编译并下载到开发板；
5. 手指按在 MAX30102 上保持静止，约 4 秒后屏幕显示心率 / 血氧数值，同时下方滚动显示两路原始波形。

## 目录结构

```
├── Core/            # 主程序（main.c）、外设初始化、中断
├── Drivers/         # STM32F4xx HAL 库与 CMSIS
├── MDK-ARM/         # Keil 工程与应用层驱动
│   ├── IIC.uvprojx          # Keil 工程文件
│   ├── MAX30102.c/h         # MAX30102 驱动（FIFO 读取）
│   ├── MAX30102_Algorithm.c/h # 心率/血氧算法
│   ├── TMP117.c/h           # TMP117 温度传感器驱动
│   ├── bsp_nt35510_lcd.c/h  # LCD 驱动 + 波形滚动显示
│   └── fonts.c/h            # 字库
└── IIC.ioc          # CubeMX 配置文件
```

## 效果展示

（欢迎补充实拍照片：将图片放入 `docs/` 文件夹并在此引用）

## 许可证

本项目基于 [MIT License](LICENSE) 开源。
