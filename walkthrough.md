# 多模态具身智能桌面桌宠·鲸鱼娘（DeepSeek Minyue）全模块落地与验收指南

本项目已在 `D:\code\05-esp32\day08\xiaozhi-esp32` 代码库中完成 **全部 6 大核心模块** 的工业级代码实现，并已分 5 个独立 Commit 推送至远程 GitHub 仓库：
🔗 [https://github.com/zamatewi-cell/xiaozhi-esp32](https://github.com/zamatewi-cell/xiaozhi-esp32)

---

## 一、六大核心模块落地成果汇总

```mermaid
graph TD
    M1[模块 1: 鲸鱼娘 4 态精灵切片与渲染] --> M2[模块 2: 正弦呼吸动效 & FT6x36 摸头热区]
    M2 --> M3[模块 3: I2S 音频 RMS 实时口型同步 Lip-Sync]
    M3 --> M4[模块 4: MCP 硬件工具链注册 LED/DHT11/背光]
    M4 --> M5[模块 5: DeepSeek 鲸鱼娘云端人设 Prompt]
    M5 --> M6[模块 6: GC0308 摄像头人脸视线跟随与多模态拍照]
```

| 模块编号 | 模块名称 | 核心交付物 / 源代码 | 关键技术实现 | Git Commit |
| :--- | :--- | :--- | :--- | :--- |
| **模块 1** | **4 态精灵渲染** | `scripts/png_to_lvgl.py`<br>`minyue_sprite_*.c` | 自动裁剪 `docs/xiaod.png`，去白底转为 LVGL RGB565A8 格式，分配于 PSRAM | `961307c` |
| **模块 2** | **动效与触控** | `minyue_display.h`<br>`minyue_display.cc` | $A=3\text{px}, T=2500\text{ms}$ 呼吸正弦波微动；3 个触控热区（摸头、戳眼、控制中心）；修复 FT6x36 触摸注册进 LVGL | `1cb401f` |
| **模块 3** | **口型同步 (Lip-Sync)** | `CustomAudioCodec::OutputData`<br>`gec_esp32s3_board.cc` | I2S 音频流实时计算 RMS（1500/1200 滞回区间），通过 `Application::Schedule` 异步驱动口型张闭 | `b117148` |
| **模块 4** | **MCP 硬件工具** | `dht11_sensor.h`<br>`mcp_server.cc` | 注册 4 个核心 MCP Tools：`set_led_light`, `get_environment_data`, `set_pet_emotion`, `set_screen_brightness` | `b117148` |
| **模块 5** | **云端人设** | `docs/minyue-persona.md` | 开箱即用的 DeepSeek 鲸鱼娘 System Prompt，支持情绪标签自动调用与语气拟人化 | `3536e11` |
| **模块 6** | **视觉多模态** | `CONFIG_MINYUE_FACE_GAZE`<br>`gec_esp32s3_board.cc` | 5fps 空闲态 MSR01/MNP01 人脸检测与眼球微动跟踪；集成 `self.camera.take_photo` 多模态问答 | `1d332fb` |

---

## 二、关键硬件事实校准

在核对原理图与开发板实际硬件后，已在代码中完成以下关键硬件特性校准：
1. **LED6 极性反相校准**：
   * 原理图显示 `GPIO10` 驱动的 LED6 为**低电平点亮**（低电平导通，高电平熄灭）。
   * `SetLedBrightness` 已做占空比取反处理（`duty = 8191 - brightness * 81.91`），杜绝“开灯变关灯”的逻辑反向。
2. **摄像头型号校准**：
   * 板载 DVP 摄像头为 **GC0308**（而非 OV2640），驱动参数已沿用板级完美配置，确保抓拍画面稳定。

---

## 三、本地编译与烧录实操步骤（你在本地执行）

由于环境已完全就绪，请在本地 VS Code 或 PowerShell 终端中执行一键编译烧录：

```powershell
# 1. 进入工程根目录
cd D:\code\05-esp32\day08\xiaozhi-esp32

# 2. 一键编译、烧录并打开串口监视器 (假设开发板在 COM11)
idf.py -p COM11 build flash monitor
```

> [!TIP]
> **VS Code 图形化操作**：
> 点击底部状态栏的 **【ESP-IDF: Build, Flash and Monitor】** 火焰图标，即可全自动完成。

---

## 四、全功能上机验收清单（Checklist）

烧录完成后，按以下 6 个步骤进行逐项功能验证：

### 1. 待机呼吸动效测试
* **操作**：开机配网后，静置桌面。
* **预期现象**：屏幕中央清晰显示鲸鱼娘待机萌态（`IDLE`），角色带有自然的上下轻微正弦波呼吸起伏（周期约 2.5 秒）。

### 2. 电容触控摸头互动测试
* **操作 1（摸摸头）**：手指在屏幕上部（$Y < 120$ 头顶发卡区域）轻柔滑动。
  * **预期**：画面立即切换为**害羞眯眼大笑（`PETTING`）**，松手 1.5 秒后平滑回弹待机。
* **操作 2（戳眼睛）**：手指单次点击眼眶区域。
  * **预期**：画面短暂切换为**蚊香眼受惊状（`THINKING`）**。

### 3. 语音对话与实时口型同步（Lip-Sync）测试
* **操作**：说出唤醒词 *“小智你好”*，并提问 *“请介绍一下你自己”*。
* **预期现象**：
  * 唤醒等待回复时，表情切换为 **思考发呆（`THINKING`）**；
  * 大模型流式播报语音时，屏幕鲸鱼娘随着发音节奏**实时张嘴闭嘴（`SPEAKING` 与 `IDLE` 动态切换）**，声音停顿时嘴巴闭合。

### 4. MCP 硬件控制测试（小夜灯与温湿度）
* **测试 1（调光）**：对小智说 *“帮我把小夜灯打开，调暗一点”*。
  * **预期**：大模型调用 `set_led_light`，板载 LED6 亮起并保持微光，语音回复“小夜灯已经调暗啦”。
* **测试 2（温湿度）**：对小智说 *“现在房间温度多少度？”*。
  * **预期**：大模型调用 `get_environment_data` 读取 DHT11 单总线数据，并用自然语言汇报当前温湿度。

### 5. 云端大模型人设配置
* **操作**：登录 [xiaozhi.me](https://xiaozhi.me) 控制台，将 [`docs/minyue-persona.md`](file:///D:/code/05-esp32/day08/xiaozhi-esp32/docs/minyue-persona.md) 中的 System Prompt 复制粘贴到设备角色设定中。
* **预期**：小智正式具备软萌鲸鱼娘人设（“白饭 yyds！”、自称“溟月”）。

### 6. 多模态看图识物测试
* **操作**：拿一个水杯放在摄像头前，对小智说 *“帮我看看我手上拿的是什么”*。
* **预期**：小智触发摄像头拍照并上传多模态大模型，准确识别并语音回复。
