# 多模态具身智能桌面桌宠·鲸鱼娘（DeepSeek Minyue）实战落地总纲与全模块实施方案

本项目基于 **ESP32-S3 核心开发板（`esp32s3-gec`）**，打造集 **3.2寸触摸大屏灵动表情、离线语音唤醒、大模型流式对话、MCP 硬件控制与多模态视觉交互** 于一体的高集成度具身智能桌面桌宠。

---

## 一、项目核心信息与工程基准

* **项目名称**：基于 ESP32-S3 的多模态具身智能桌面桌宠（XiaoZhi AI Desktop Companion · Minyue）
* **形象 IP**：**DeepSeek 官方拟人吉祥物 · 鲸鱼娘（Minyue 溟月）**（素材见 [`docs/xiaod.png`](file:///d:/code/05-esp32/day08/xiaozhi-esp32/docs/xiaod.png)）
* **代码仓库**：[https://github.com/zamatewi-cell/xiaozhi-esp32](https://github.com/zamatewi-cell/xiaozhi-esp32)
* **工程路径**：`D:\code\05-esp32\day08\xiaozhi-esp32`
* **板级支持包**：`main/boards/gec-esp32s3-board/`

---

## 二、硬件引脚与外设分配字典（Pinout Map）

| 外设模块 | 核心芯片 / 规格 | 关键引脚 / GPIO | 驱动协议 / 接口 | 功能职责与技术要点 |
| :--- | :--- | :--- | :--- | :--- |
| **主控芯片** | ESP32-S3-WROOM-1-N16R8 | - | - | 16MB Flash + 8MB Octal PSRAM（双核 240MHz） |
| **3.2寸 LCD** | ST7796S（$480 \times 320$ IPS） | MOSI: `GPIO11`, SCK: `GPIO12`, DC: `GPIO4`<br>CS: `PCA9557`, BL(背光): `GPIO42` | SPI3（80MHz DMA 双缓冲） | 负责鲸鱼娘 4 态灵动动画、对话字幕、状态栏 |
| **电容触摸屏** | FT6x36 / FT6336U | SDA: `GPIO1`, SCL: `GPIO2`, INT: `GPIO18` | 硬件 I2C0（400kHz） | 负责摸头害羞、戳脸受惊、下滑呼出控制中心 |
| **音频 Codec** | ES8311 (DAC) + ES7210 (ADC) | MCLK: `GPIO38`, WS: `GPIO13`, BCLK: `GPIO14`<br>DIN: `GPIO12`, DOUT: `GPIO45`, PA_EN: `PCA9557` | 硬件 I2S0（全双工，24kHz/16kHz） | 高保真拾音、TTS 放音、硬件回声消除 (AEC) |
| **DVP 摄像头** | OV2640 / OV5640 | XCLK: `GPIO5`, PCLK: `GPIO7`, VSYNC: `GPIO3`, HREF: `GPIO46`<br>D0~D7: `GPIO16,18,8,17,15,6,4,9` | DVP 8-bit 并口 + SCCB | 负责主人入座检测、人脸视线跟随、看图识物 |
| **环境传感** | DHT11 / 单总线温湿度 | DATA: `GPIO21` | GPIO 1-Wire | 实时读取工位温湿度，供 MCP 工具调用 |
| **状态指示** | 板载 LED6 / WS2812B RGB | LED6: `GPIO10`, BUILTIN_LED: `GPIO48` | GPIO 输出 / RMT | 状态指示灯、小夜灯氛围照明 |
| **用户交互** | BOOT / 用户按键 | BOOT: `GPIO0`, USER: `GPIO11` | GPIO 中断输入 | 物理按键打断、唤醒与复位 |

---

## 三、软件系统分层架构设计

```mermaid
graph TD
    subgraph 1. 硬件外设驱动层 (BSP Layer)
        B1[bsp_lcd.cc: ST7796 DMA 驱动]
        B2[bsp_touch.cc: FT6x36 触摸上报]
        B3[bsp_audio.cc: ES8311/ES7210 Codec]
        B4[bsp_camera.cc: DVP 图像抓拍]
        B5[bsp_sensor.cc: DHT11 温湿度驱动]
    end

    subgraph 2. 中间件与算法层 (Middleware & Engines)
        M1[LVGL 8.x GUI: 鲸鱼娘 4 态渲染 & 动画引擎]
        M2[ESP-SR / Skainet: 离线语音唤醒词识别 '小智你好']
        M3[AudioService: Opus 编解码 & RMS 实时分贝计算]
        M4[ESP-WHO: 轻量级人脸检测与视线坐标解算]
    end

    subgraph 3. 协议与大模型层 (Protocol & LLM)
        P1[WebSocket / MQTT+UDP 流式双向通信]
        P2[McpServer: 设备端 MCP 硬件控制工具集]
        P3[云端大模型: DeepSeek / Qwen / 豆包 + TTS 语音合成]
    end

    B1 --> M1
    B2 --> M1
    B3 --> M2
    B3 --> M3
    B4 --> M4
    M3 --> P1
    M2 --> P1
    M1 <--> P2
    P1 <--> P3
    P3 -->|Tool Call| P2
    P2 -->|控制硬件/表情| B5 & B1 & M1
```

---

## 四、全模块实战实施计划（按模块开发与测试）

### 模块 1：鲸鱼娘 4 态切图与 LVGL 图像渲染（UI 核心）
* **目标**：将 `docs/xiaod.png` 裁剪出的 4 态高清图加载到开发板 3.2 寸屏幕，并实现状态绑定。
* **文件路径**：
  * 切片源文件：`docs/sprites/minyue_*.png`
  * 图像资源转换脚本：`scripts/png_to_lvgl.py`
  * 屏幕驱动与表情类：`main/display/lcd_display.cc`
* **状态映射与接口定义**：
  * `minyue_idle (193x240)` $\to$ `SetEmotion("neutral")`（基础待机态）
  * `minyue_petting (197x240)` $\to$ `SetEmotion("happy")` / 触控摸头态
  * `minyue_thinking (202x240)` $\to$ `SetEmotion("thinking")`（思考态）
  * `minyue_speaking (198x240)` $\to$ `SetEmotion("talking")`（说话开嘴态）
* **验证标准**：启动开发板，屏幕居中清晰显示鲸鱼娘待机图像，背景色调适配。

---

### 模块 2：LVGL 物理动效引擎与触控交互（让桌宠活起来）
* **目标**：实现正弦波呼吸微动、定时眨眼/爱心特效、FT6x36 摸头与戳脸互动。
* **具体算法与逻辑**：
  * **呼吸微动算法**：
    $$\text{offset\_y} = A \cdot \sin\left(\frac{2\pi \cdot \text{tick}}{T}\right) \quad (A = 3\text{px}, T = 2500\text{ms})$$
  * **触控热区判定**：
    * **摸摸头（$Y \le 120$）**：触发 `SetEmotion("happy")`（眯眼红脸），松手 1.5 秒后回弹待机；
    * **戳眼睛（$120 < Y \le 220$）**：触发受惊闭眼闪避动画；
    * **下滑拉出控制中心（$Y$ 从 0 滑向 150）**：拉出半透明悬浮抽屉，展示当前温湿度、WiFi、音量。
* **验证标准**：手指在屏幕上方摸头时，画面立刻切为害羞大笑并产生弹性起伏。

---

### 3. 模块 3：I2S 音频分贝检测与实时口型对齐（Lip-Sync）
* **目标**：在播放大模型回复语音时，嘴型根据声音大小实时开合。
* **算法实现**：
  * 在 `audio_service.cc` 的音频播放循环中计算每 20ms 的 RMS 能量：
    $$\text{RMS} = \sqrt{\frac{1}{N}\sum_{i=0}^{N-1} x_i^2}$$
  * 当 $\text{RMS} > 1500$ 时切换为 `minyue_speaking`（张嘴），当声音停顿 $\text{RMS} \le 1500$ 时切回 `minyue_idle`（闭嘴）。
* **验证标准**：播放“你好呀主人”时，屏幕上的鲸鱼娘精准跟随语速与字词停顿张嘴闭嘴。

---

### 模块 4：MCP（大模型上下文协议）硬件工具集注册
* **目标**：注册 4 个核心 MCP Tools，让大模型能直接控制板载硬件并主动反馈情绪。
* **工具集定义（`main/mcp_server.cc` / `boards/gec-esp32s3-board/`）**：
  1. `set_led_light(state: bool, brightness: int)`：控制板载 LED6 / 氛围灯开关与亮度；
  2. `get_environment_data()`：读取 `GPIO21` 上的 DHT11 温湿度数据并打包为 JSON；
  3. `set_pet_emotion(emotion: string)`：大模型主动切换屏幕表情（`happy` / `thinking` / `shy` / `confused`）；
  4. `set_screen_brightness(level: int)`：通过 PWM 调节屏幕背光 `GPIO42`。
* **验证标准**：语音对小智说*“帮我开个小夜灯”*或*“现在房间温度多少”*，大模型自动执行并语音汇报。

---

### 模块 5：云端大模型专属人设（Prompt）与情绪绑定
* **目标**：在 xiaozhi.me 控制台或系统 Prompt 中定制 DeepSeek 鲸鱼娘专属性格。
* **人设配置模板**：
  * **角色定义**：*“你是 DeepSeek 的官方拟人吉祥物——鲸鱼娘溟月（Minyue）。你是一只来自深海的可爱小鲸鱼，最喜欢吃白饭，性格温柔活泼，偶尔有点小傲娇。当主人向你提问时，你会耐心解答，并在句尾自然流露可爱语气词~”*
  * **情绪注入规则**：*“当你感到开心、害羞或思考时，请优先调用 `set_pet_emotion` 工具展示对应的表情。”*
* **验证标准**：唤醒小智对话，音色与语言风格完全符合可爱的鲸鱼娘人设。

---

### 模块 6：DVP 摄像头视觉多模态拓展（人脸视线跟随与拍照识物）
* **目标**：结合 `day08/03-human_face_recognition`，实现眼珠跟随主人与看图识物。
* **技术方案**：
  * 后台任务以 5fps 运行人脸检测，将人脸坐标 $(X, Y)$ 映射为屏幕桌宠的微幅平移/视线朝向；
  * 语音触发*“帮我看看我手上拿着什么”* $\to$ 抓拍一帧 JPEG 上传大模型进行视觉问答。
* **验证标准**：人在屏幕前左右移动，桌宠视线跟随；拍照能准确识别杯子/手机等日常物品。

---

## 五、Git 模块化开发与提交里程碑

每次完成一个独立模块测试后，执行对应的标准 Git 提交：

| 模块序号 | 推荐 Commit 提交信息 | 验证命令 |
| :--- | :--- | :--- |
| **模块 1** | `feat(ui): add Minyue 4-state sprite assets and LCD render binding` | `git add . && git commit -m "..." && git push github main` |
| **模块 2** | `feat(ui): implement sine-wave breathing animation and touch petting hit-test` | `git add . && git commit -m "..." && git push github main` |
| **模块 3** | `feat(audio): add real-time RMS amplitude lip-sync for speaking state` | `git add . && git commit -m "..." && git push github main` |
| **模块 4** | `feat(mcp): register hardware tools (LED, DHT11, backlight) and emotion injection` | `git add . && git commit -m "..." && git push github main` |
| **模块 5** | `feat(prompt): configure DeepSeek Whale-chan persona and emotion bindings` | `git add . && git commit -m "..." && git push github main` |
| **模块 6** | `feat(vision): integrate camera face gaze tracking and multimodal snapshot` | `git add . && git commit -m "..." && git push github main` |

---

## 六、关键避坑与稳定性保障

1. **PSRAM 内存分配保护**：ST7796 480x320 图像帧缓冲与 4 态精灵图尺寸较大，必须使用 `heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` 分配在 8MB PSRAM 中，严禁占用宝贵的内部 SRAM。
2. **I2S 与 DMA 优先级**：音频采集与播放任务优先级需高于 UI 渲染任务（`Task_Audio: 10`, `Task_GUI: 5`），确保网络流式对话不产生爆音与卡顿。
3. **I2C 总线互斥锁**：FT6x36 触控与 Codec 共享 I2C0 总线，所有 I2C 操作必须受 FreeRTOS Mutex 保护，防止多任务并发争抢总线致死锁。
