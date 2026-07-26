/**
 * ============================================================
 * Web 服务器 & WebSocket 接口 (web.h)
 * ============================================================
 *
 * 【功能说明】
 *   提供对外接口函数，封装了 ESP32 上的：
 *   - HTTP 服务器（端口80）：提供网页HTML页面
 *   - WebSocket 服务器（端口81）：实时双向通信
 *     · 下行：推送传感器数据到浏览器
 *     · 上行：接收浏览器发来的设置命令（采样率等）
 *
 * 【通信架构】
 *   浏览器 ──HTTP(80)──→ ESP32 获取网页
 *   浏览器 ←─WebSocket(81)─→ ESP32 双向实时通信
 */

#ifndef WEB_H
#define WEB_H

#include <Arduino.h>

// ==================== 传感器设置结构体 ====================
// 可通过网页修改，ESP32 主循环检测 pendingChange 后应用
struct SensorSettings {
  int sampleIntervalUs;    // ADC 采样间隔 (µs)，默认 5000µs → 200Hz
  int pushIntervalUs;      // 推送间隔 (µs)，= 采样间隔
  bool pendingChange;      // 有新的设置等待主循环应用
};

// 全局设置实例（定义在 web.cpp 中）
extern SensorSettings g_settings;

// ==================== 原有接口 ====================

void webBegin();
void webLoop();
void webPushData(float adcValue, float freq, bool valid, bool overflow = false);

// ==================== 新增接口 ====================

/**
 * 应用待处理的设置变更
 *
 * 由 main.cpp 的 loop() 在检测到 g_settings.pendingChange 时调用。
 * 内部调用 timerAlarmWrite() 更新硬件定时器周期。
 *
 * @param timer  ESP32 硬件定时器句柄（main.cpp 中的全局变量）
 */
void webApplySettings(hw_timer_t *timer);

#endif
