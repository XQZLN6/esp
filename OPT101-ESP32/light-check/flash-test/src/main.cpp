/**
 * ============================================================
 * OPT101 光强闪烁检测 — 主程序 (main.cpp)
 * ============================================================
 *
 * 【系统架构】
 *   ESP32-S3 作为 WiFi 热点 (AP模式)，通过 ADC 读取 OPT101
 *   光电传感器的模拟电压，检测光强脉冲的频率，并将数据通过
 *   WebSocket 实时推送到网页浏览器显示波形和FFT频谱。
 *
 * 【数据流向】
 *   OPT101传感器 → ADC(GPIO5) → 滞回比较器(去抖) →
 *   频率计算(脉冲间隔法) → WebSocket推送(JSON) → 网页实时显示
 *
 * 【引脚说明】
 *   GPIO5 — 连接 OPT101 的 Vout 引脚（模拟输出）
 *   OPT101 是一种集成光电二极管和跨阻放大器的光传感器，
 *   输出电压与光照强度成正比。
 *
 * 【运行参数】
 *   - ADC 分辨率: 12位 (0~4095)
 *   - ADC 采样率: ~200Hz（硬件定时器精确控制，每5ms一次）
 *   - WebSocket 推送频率: ~100Hz（每10ms推送一次）
 *   - WiFi AP IP: 192.168.4.1（默认）
 *   - 定时器: Timer1 (Group0), 80分频→1MHz, 5000tick=5ms
 */

#include <WiFi.h>
#include "web.h"

// ==================== OPT101 传感器配置 ====================
#define OPT101_PIN  5    // ADC引脚，连接OPT101的Vout

// ==================== 环形缓冲区 + 硬件定时器 ====================
#define BUF_SIZE 128
volatile int  adcBuffer[BUF_SIZE];    // 环形缓冲区
volatile int  bufWriteIdx = 0;        // ISR 写入位置
volatile bool bufOverflow = false;    // 缓冲区溢出标志
         int  bufReadIdx  = 0;        // 主循环读取位置（仅主循环访问）

// 定时器句柄
hw_timer_t *g_timer = nullptr;

// ISR：每 sampleIntervalMs 触发一次，读 ADC → 写缓冲区
void IRAM_ATTR onTimerADC() {
  int val = analogRead(OPT101_PIN);
  int next = (bufWriteIdx + 1) % BUF_SIZE;
  if (next == bufReadIdx) {
    bufOverflow = true;   // 缓冲区满，丢弃本次值（主循环消费太慢）
    return;
  }
  adcBuffer[bufWriteIdx] = val;
  bufWriteIdx = next;
}

// ==================== WiFi 热点配置 ====================
const char* ssid     = "ESP32_OPT101";   // AP名称，手机/电脑搜索此WiFi连接
const char* password = "";               // 开放热点，无需密码

// ==================== UDP 广播配置 ====================
// UDP用于向局域网内其他设备广播传感器数据（辅助调试用）
WiFiUDP udp;
const uint16_t udpPort = 8888;                     // UDP监听端口
const IPAddress broadcastIP(192, 168, 4, 255);     // 广播地址（AP子网 192.168.4.x）

// ==================== 滞回比较器参数 ====================
// 作用：消除信号在阈值附近的小幅噪声引起的反复跳变
// 原理：类似施密特触发器，有两个阈值（上限和下限）
//       信号 > 1.5V → 判定为"高"
//       信号 < 1.2V → 判定为"低"
//       信号在 1.2V~1.5V 之间 → 保持之前状态不变（滞回区）
const float thresholdHigh = 1.5;   // 上限阈值 (V)
const float thresholdLow  = 1.2;   // 下限阈值 (V)

// ==================== 频率测量参数 ====================
// 超时：如果3秒内没有检测到新的脉冲上升沿，频率归零
// 这是因为稳定的光信号不会产生脉冲，频率应该为0
const unsigned long timeoutMs = 3000;

// ==================== 频率测量状态变量 ====================
unsigned long lastPulseTime = 0;     // 上一次检测到脉冲的时刻 (millis)
float         currentFreq    = 0.0;  // 当前测量的频率值 (Hz)
bool          hasValidPulse  = false;// 是否至少收到过一个有效脉冲（用于启动频率测量）
bool          lastStateHigh  = false;// 上一次滞回比较器的输出状态

/**
 * 滞回比较器（施密特触发器）
 *
 * @param voltage 当前ADC转换后的电压值 (0~3.3V)
 * @return true=信号为"高"电平, false=信号为"低"电平
 *
 * 【原理】
 *   直接用单一阈值判断高低会因噪声导致反复跳变。
 *   滞回比较器有两个阈值：上限(1.5V)和下限(1.2V)。
 *   只有超过上限才翻转为"高"，低于下限才翻转为"低"，
 *   在中间的"滞回区"保持之前状态，从而过滤噪声。
 *
 *   例如：信号从0V上升到1.4V → 仍为"低"（未超过1.5V）
 *        信号继续上升到1.6V → 翻转为"高"
 *        信号下降到1.3V → 仍为"高"（未低于1.2V）
 *        信号继续下降到1.0V → 翻转为"低"
 */
bool isSignalHigh(float voltage) {
  static bool state = false;   // static保持跨函数调用的状态记忆
  if (voltage > thresholdHigh) {
    state = true;              // 超过上限 → 判定为高
  } else if (voltage < thresholdLow) {
    state = false;             // 低于下限 → 判定为低
  }
  // 在滞回区间内 → 保持之前的状态不变
  return state;
}

// ==================== 初始化 ====================
void setup() {
  Serial.begin(115200);           // 串口调试输出
  analogReadResolution(12);       // 设置ADC为12位精度 (0~4095)

  // ----- 硬件定时器初始化（默认5ms采样间隔，可通过网页修改）-----
  // Timer1 = Group0 Timer1（Timer0 被 Arduino 内核用于 millis/delay，不能占用）
  // 80MHz APB时钟 ÷ 80分频 = 1MHz（1tick = 1µs）
  // 默认 5000 tick = 5000µs = 5ms，自动重装载
  g_timer = timerBegin(1, 80, true);
  timerAttachInterrupt(g_timer, &onTimerADC, true);
  timerAlarmWrite(g_timer, 5000, true);  // 默认5ms=200Hz
  timerAlarmEnable(g_timer);

  // 启动WiFi热点（AP模式），其他设备可连接到此热点访问网页
  WiFi.softAP(ssid, password);
  IPAddress myIP = WiFi.softAPIP();
  Serial.print("AP IP: ");
  Serial.println(myIP);           // 输出IP地址：192.168.4.1

  // 初始化Web服务器(端口80)和WebSocket服务器(端口81)
  webBegin();

  // 启动UDP广播
  udp.begin(udpPort);
  Serial.printf("UDP broadcast on port %d, thresholds: %.2f/%.2fV\n",
                udpPort, thresholdLow, thresholdHigh);
  Serial.println("Hardware timer 5ms started (Timer1, Group0)");
}

// ==================== 主循环 ====================
void loop() {
  if (g_settings.pendingChange) {
    webApplySettings(g_timer);
  }

  // 等待 ISR 写入数据到环形缓冲区
  while (bufReadIdx == bufWriteIdx) {
    yield();
  }

  // 消费缓冲区中全部数据（正常时1个，卡顿后可能多个）
  while (bufReadIdx != bufWriteIdx) {
    int adcValue = adcBuffer[bufReadIdx];
    bufReadIdx = (bufReadIdx + 1) % BUF_SIZE;

    float voltage = adcValue * (3.3f / 4095.0f);
    bool nowHigh = isSignalHigh(voltage);

    // 频率检测
    if (!lastStateHigh && nowHigh) {
      unsigned long nowTime = millis();
      if (hasValidPulse) {
        unsigned long interval = nowTime - lastPulseTime;
        if (interval > 0 && interval < timeoutMs) {
          currentFreq = 1000.0f / interval;
          if (currentFreq > 50) currentFreq = 0;
        } else { currentFreq = 0; }
      } else { hasValidPulse = true; }
      lastPulseTime = nowTime;
    }
    lastStateHigh = nowHigh;

    if (hasValidPulse && (millis() - lastPulseTime > timeoutMs)) {
      currentFreq = 0; hasValidPulse = false;
    }

    // UDP 广播
    static unsigned long lastBroadcast = 0;
    if (millis() - lastBroadcast >= 200) {
      lastBroadcast = millis();
      char buffer[128];
      snprintf(buffer, sizeof(buffer), "Freq=%.2fHz, Voltage=%.2fV, State=%d",
               currentFreq, voltage, nowHigh ? 1 : 0);
      udp.beginPacket(broadcastIP, udpPort);
      udp.print(buffer);
      udp.endPacket();
      Serial.println(buffer);
    }

    webLoop();

    // 推送，带上溢出标志
    bool ov = bufOverflow;
    if (ov) bufOverflow = false;
    webPushData(adcValue, currentFreq, hasValidPulse, ov);
  }
}

// ==================== 动态设置应用函数 ====================
// 由 main.cpp loop() 在检测到 g_settings.pendingChange 时调用
// 使用 timerAlarmWrite() 动态更新硬件定时器周期
//
// 【为什么不在 WebSocket 回调中直接修改定时器？】
//   定时器 API 在 ISR 上下文中不安全。放在主循环中处理，
//   确保在非中断上下文中调用 timerAlarmWrite()。
void webApplySettings(hw_timer_t *timer) {
  if (!timer) return;
  timerAlarmWrite(timer, g_settings.sampleIntervalUs, true);
  g_settings.pendingChange = false;
  Serial.printf("[Settings] ADC/Push: %dHz (interval=%dus)\n",
                1000000 / g_settings.sampleIntervalUs, g_settings.sampleIntervalUs);
}
