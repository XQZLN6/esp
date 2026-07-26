/**
 * ============================================================
 * Web 服务器 & WebSocket 实现 (web.cpp)
 * ============================================================
 *
 * 【文件结构】
 *   1. 内嵌HTML网页 (index_html, 存储在Flash中)
 *   2. C++ 服务器端代码 (WebServer + WebSocketsServer)
 *
 * 【FFT功能概述】
 *   网页端实现了完整的 FFT（快速傅里叶变换）频谱分析功能。
 *   数据流：OPT101传感器 → ESP32 ADC → WebSocket → 浏览器JS →
 *           fftBuffer[] → computeFFT() → 频谱柱状图
 *
 *   FFT 原理详见 JS 代码中的注释。
 */

#include "web.h"
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>

// =====================================================================
// 第一部分：内嵌网页 (HTML + CSS + JavaScript)
// =====================================================================
// PROGMEM 关键字将网页内容存储在 Flash 中（不占用 RAM）
// R"rawliteral(...)rawliteral" 是 C++11 原始字符串字面量，
// 括号内的所有字符（包括换行、引号）都原样保留
// =====================================================================
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>OPT101 实时波形 + FFT</title>
    <style>
        body {
            font-family: 'Segoe UI', sans-serif;
            margin: 20px;
            background: #1e1e2f;
            color: #eee;
        }
        .container {
            max-width: 1200px;
            margin: auto;
            background: #2a2a3a;
            padding: 20px;
            border-radius: 12px;
        }
        h2 { text-align: center; margin-top: 0; }
        .status {
            text-align: center;
            padding: 8px;
            margin-bottom: 20px;
            border-radius: 20px;
            background: #3a3a4a;
            font-weight: bold;
        }
        .connected { color: #4caf50; }
        .disconnected { color: #f44336; }
        canvas { max-height: 500px; width: 100%; background:#222; }
        .info {
            display: flex;
            justify-content: space-between;
            margin-top: 15px;
            font-size: 1.2em;
        }
        .value { font-weight: bold; color: #ffaa66; }
        .controls {
            margin-top: 20px;
            display: flex;
            gap: 12px;
            align-items: center;
            flex-wrap: wrap;
        }
        .controls button {
            padding: 10px 20px;
            border: none;
            border-radius: 6px;
            font-size: 16px;
            cursor: pointer;
            color: #fff;
            transition: 0.2s;
        }
        .controls button:hover { opacity: 0.8; }
        .btn-start { background: #4caf50; }
        .btn-stop { background: #f44336; }
        .btn-save { background: #2196f3; }
        .btn-csv { background: #ff9800; }
        .rec-status { font-weight: bold; margin-left: 10px; }
        .fft-section {
            margin-top: 15px;
            padding-top: 10px;
            border-top: 1px solid #444;
        }
        .fft-section h3 {
            margin: 0 0 8px 0;
            font-size: 1em;
            color: #aaa;
        }
    </style>
</head>
<body>
<div class="container">
    <h2>📈 OPT101 光强实时波形 + FFT频谱</h2>

    <!-- 连接状态指示器 -->
    <div class="status" id="statusLabel">⚪ 连接中...</div>
    <div id="overflowWarn" style="display:none;text-align:center;padding:4px;margin-bottom:10px;border-radius:6px;background:#663300;color:#ffaa00;font-weight:bold;font-size:13px;">⚠️ 缓冲区溢出！数据速率过高，部分ADC采样已丢弃</div>

    <!-- 波形画布：显示ADC原始值的实时波形 -->
    <canvas id="waveCanvas" width="800" height="300"></canvas>

    <!-- ===== FFT 频谱分析区域 ===== -->
    <div class="fft-section">
        <h3>📊 FFT 频谱分析（实时滑动窗口，每32点更新）
            <span id="fftStatus" style="color:#4caf50;">● 等待数据…</span>
            <span id="fftPeakFreq"
                  style="margin-left:12px;color:#ffaa66;font-weight:bold;"></span>
        </h3>
        <!-- FFT频谱图画布：显示频率-幅度柱状图 -->
        <canvas id="fftCanvas" width="800" height="250"></canvas>
    </div>

    <!-- 时频图 -->
    <div class="fft-section">
        <h3>🌊 时频图 <span id="specStatus" style="color:#aaa;font-size:0.85em;"></span></h3>
        <canvas id="specCanvas" width="800" height="400"></canvas>
    </div>

    <!-- 实时数据信息栏 -->
    <div class="info">
        <span>📡 ADC: <span id="currentValue" class="value">--</span></span>
        <span>📊 6秒均值: <span id="avgFreqLabel" class="value">--</span> Hz</span>
        <span>🕒 推送频率: <span id="sampleRateLabel">~100</span> Hz</span>
    </div>

    <!-- 采样率设置 + 控制按钮区 -->
    <div class="controls">
        <span style="font-size:14px;">⚙️ ADC采样率:</span>
        <input type="number" id="sampleRateInput" value="200" min="20" max="300" step="1"
            style="width:75px;padding:6px 8px;border-radius:6px;font-size:14px;background:#3a3a4a;color:#eee;border:1px solid #555;">
        <span style="font-size:14px;color:#eee;">Hz</span>
        <span style="font-size:12px;color:#888;">（20-300Hz）</span>
        <button id="startRecBtn" class="btn-start">▶ 开始录制</button>
        <button id="stopRecBtn" class="btn-stop" style="display:none;">⏹ 停止录制</button>
        <button id="exportAllBtn" class="btn-save" style="background:#ff9800;">📦 导出全部</button>
        <span id="recStatus" class="rec-status" style="color:#aaa;">空闲</span>
    </div>
</div>

<script>
// ==================================================================
//                         JavaScript 代码
// ==================================================================
// 本段代码运行在浏览器中，负责：
// 1. 通过 WebSocket 接收 ESP32 发送的 ADC 数据
// 2. 实时绘制波形曲线
// 3. 执行 FFT 频谱分析（Cooley-Tukey 算法）
// 4. 绘制频谱柱状图
// ==================================================================

// ==================== 波形显示常量 ====================
const MAX_POINTS    = 10000;
const DISPLAY_POINTS = 600;
const Y_MAX        = 4000;  // Y轴最大值（对应ADC最大值4095，取整便于显示）
const Y_TICKS      = [0, 1000, 2000, 3000, 4000];  // Y轴刻度
const Y_LABEL_WIDTH = 40;   // Y轴标签宽度(px)，为波形区域留出空间

// ==================== 波形数据缓冲区 ====================
// dataBuffer[]:     存储最近200个ADC原始值，用于绘制波形
// dataTimestamps[]: 存储每个数据点到达时的实际时间戳(ms)
//                   用于精确计算实际采样率（而非假设的固定采样率）
let dataBuffer     = [];
let dataTimestamps = [];

// ==================== 画布对象 ====================
let ws;          // WebSocket 连接对象
let ctx;         // 波形画布的 2D 绘图上下文
let canvasW;     // 波形画布宽度
let canvasH;     // 波形画布高度

// ==================== FFT 参数与变量 ====================
/**
 * 【FFT_SIZE = 128 的含义】
 *   FFT 分析使用 128 个采样点。为什么选 128？
 *   1. 必须是 2 的幂（Cooley-Tukey 算法要求）：128 = 2^7
 *   2. 采集时间：128点 / 100Hz采样率 ≈ 1.28秒
 *      这段时间足够捕获 50Hz 信号的约 64 个完整周期
 *   3. 频率分辨率：采样率 / FFT_SIZE = 100Hz / 128 ≈ 0.78 Hz/bin
 *      意味着能区分相差约 0.78Hz 的频率分量
 *
 * 【滑动窗口机制】
 *   每新收到 8 个数据点，取 dataBuffer 中最近 128 个点做一次 FFT。
 *   更新周期：8点 ÷ 100Hz = 80ms（约每秒12.5次FFT）。
 *   步长 8 点提供约 94% 的重叠率（120/128），频谱过渡平滑。
 */
const FFT_SIZE  = 128;
const FFT_STEP  = 32;     // 每新增32个数据点触发一次FFT（约1秒更新一次）

let fftMagnitudes = [];
let fftReady      = false;
let fftPeakFreq   = 0;
let fftNyquist    = 50;        // 共享Nyquist，drawFFT和时频图用同一值
let knownPushRateHz = 200;     // ADC=推送，默认200Hz
let fftNewCount   = 0;
let fftTimestamps = [];
let signalValid   = false;
let fftCtx;

// 时频图
const SPEC_MAX_SECS = 6;
let specRows       = [];
let specTimestamps = [];
let specPeakFreqs  = [];
let specCtx;

// ==================== 录制功能变量 ====================
let isRecording  = false;     // 是否正在录制
let recDataList  = [];        // 录制数据（仅录制窗口内）
let recStartTime = 0;
let pageStartTime = Date.now(); // 页面打开时刻，用于计算相对时间
let allDataList  = [];
const ALL_DATA_MAX = 10000;
let startRecBtn, stopRecBtn, exportAllBtn, recStatusText;

// ==================== 画布初始化 ====================
function initCanvas(){
    // 获取波形画布
    const canvas = document.getElementById("waveCanvas");
    ctx     = canvas.getContext("2d");
    canvasW = canvas.width;    // 800
    canvasH = canvas.height;   // 300
    ctx.font = "12px Arial";
    ctx.fillStyle = "#ffffff";

    // 获取FFT频谱画布
    const fftCanvas = document.getElementById("fftCanvas");
    fftCtx = fftCanvas.getContext("2d");
    const specCanvas = document.getElementById("specCanvas");
    specCtx = specCanvas.getContext("2d");
}

// ==================================================================
//                      FFT 核心算法实现
// ==================================================================
//
// 【什么是FFT（快速傅里叶变换）？】
//   FFT 是一种高效的算法，能将时域信号（随时间变化的电压值）
//   转换为频域信号（各个频率分量的强度）。
//
// 【直观理解】
//   想象你听到一段音乐，耳朵能分辨出其中有低音鼓、中音吉他、
//   高音铃铛同时发声。FFT 就像"数学的耳朵"，能把混合的波形
//   拆解成各个频率成分，告诉你：50Hz有多强、100Hz有多强……
//
// 【本项目的实际应用】
//   OPT101 检测的是光强信号。如果光源是交流电驱动的LED灯，
//   其亮度会以 100Hz（全波整流后）或 50Hz 的频率闪烁。
//   人眼看不到这种闪烁，但 OPT101 传感器可以检测到。
//   FFT 帮助我们找出光强信号中隐藏的闪烁频率。
//
// 【算法】Cooley-Tukey 基-2 时域抽取法 (DIT) FFT
//   这是最经典的FFT算法，由 Cooley 和 Tukey 在1965年提出。
//   时间复杂度 O(N·log₂N)，而直接计算 DFT 需要 O(N²)。
//   举例：128个点的DFT需要128²=16384次运算，
//         FFT只需要 128×7=896次（7=log₂128）
//
//   算法分为两个阶段：
//   阶段1 — 位逆序重排 (bit-reversal permutation)
//     将输入数据按二进制位逆序重新排列。例如：
//     index=1 (001₂) → 位逆序=4 (100₂) → data[1]和data[4]交换
//     这是为了后续蝶形运算能正确配对的必要步骤。
//
//   阶段2 — 蝶形运算 (butterfly computation)
//     自底向上逐层合并。每层将两个半长度的DFT结果
//     组合成一个完整长度的DFT结果。合并时乘以"旋转因子"
//     (twiddle factor) W_N^k = e^(-j·2π·k/N)。
//
//     蝶形运算的数学公式（一个蝶形单元）：
//       temp      = X[k+N/2] · W_N^k
//       X_new[k]       = X[k] + temp
//       X_new[k+N/2]   = X[k] - temp
//
//     直观理解：就像把信号"旋转"到正确的频率位置再相加。
//
//   [图解：8点FFT的蝶形运算网络]
//   第1层(2点DFT)  第2层(4点DFT)   第3层(8点DFT)
//   x[0] ──┬── + ──────┬── + ────── X[0]
//   x[4] ──┴── - ──┐   │
//   x[2] ──┬── + ──│── + ─┐────── X[1]
//   x[6] ──┴── - ──│── - ─┘  ┌─── X[2]
//   x[1] ──┬── + ──│── + ───│─── X[3]
//   x[5] ──┴── - ──│── - ─┐  │
//   x[3] ──┬── + ──│── + ─│──│── X[4]
//   x[7] ──┴── - ──│── - ─│──│── X[5]
//                  └── + ─│──│── X[6]
//                    └── - ─┘── X[7]
//   (简化示意，实际还有旋转因子乘法的细节)
//
// @param re  输入/输出：时域信号的实部 → 频域信号的实部（原地修改）
// @param im  输入/输出：时域信号的虚部 → 频域信号的虚部（原地修改）
//            输入时 im 通常全为0（因为ADC采样的是实数信号）
//            输出时 im 包含各频率的虚部分量
// ==================================================================
function fft(re, im) {
    const n = re.length;    // n 必须是 2 的幂，这里 n = 128

    // ----- 阶段1：位逆序重排 (Bit-reversal permutation) -----
    // 将数据按位逆序索引重新排列，使后续蝶形运算能正确配对。
    //
    // 例如 n=8 时：
    //   原始索引 (二进制) → 位逆序 (二进制) → 新索引
    //       0 (000)    →     000      →     0  (不变)
    //       1 (001)    →     100      →     4  (交换 1↔4)
    //       2 (010)    →     010      →     2  (不变)
    //       3 (011)    →     110      →     6  (交换 3↔6)
    //       4 (100)    →     001      →     1  (交换 4↔1)
    //       5 (101)    →     101      →     5  (不变)
    //       6 (110)    →     011      →     3  (交换 6↔3)
    //       7 (111)    →     111      →     7  (不变)
    //
    // 只交换 i < j 的情况，避免重复交换。
    for (let i = 1, j = 0; i < n; i++) {
        let bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;  // 计算 i 的位逆序 j
        j ^= bit;
        if (i < j) {
            // 交换 re[i] ↔ re[j], im[i] ↔ im[j]
            [re[i], re[j]] = [re[j], re[i]];
            [im[i], im[j]] = [im[j], im[i]];
        }
    }

    // ----- 阶段2：蝶形运算 (Butterfly computation) -----
    // len = 当前层DFT的长度（2, 4, 8, 16, ..., n）
    // 每层将上一层的多个短DFT两两合并为更长的DFT
    //
    // 旋转因子 (twiddle factor)：
    //   W_len = e^(-j·2π/len) = cos(2π/len) - j·sin(2π/len)
    //   W_len^k = cos(2π·k/len) - j·sin(2π·k/len)
    //
    // 蝶形公式（对于一对元素 X[p] 和 X[q]，q = p + half）：
    //   t_re = X[q].re · cos(ang·k) - X[q].im · sin(ang·k)
    //   t_im = X[q].re · sin(ang·k) + X[q].im · cos(ang·k)
    //   X_new[q].re = X[p].re - t_re
    //   X_new[q].im = X[p].im - t_im
    //   X_new[p].re = X[p].re + t_re
    //   X_new[p].im = X[p].im + t_im
    //
    for (let len = 2; len <= n; len <<= 1) {
        const half = len >> 1;                           // 半长度 = 需要配对的间距
        const ang  = -2 * Math.PI / len;                 // 基准旋转角（负号因为是正向FFT）
        for (let i = 0; i < n; i += len) {               // 遍历每个子DFT块
            for (let k = 0; k < half; k++) {              // 遍历块内的蝶形对
                // 计算旋转因子 W_len^k
                const wr = Math.cos(ang * k);             // cos(-2π·k/len)
                const wi = Math.sin(ang * k);             // sin(-2π·k/len)

                // 蝶形运算：一次乘法+一次加减法
                // temp = X[i+k+half] × W_len^k (复数乘法)
                const tr = re[i + k + half] * wr - im[i + k + half] * wi;
                const ti = re[i + k + half] * wi + im[i + k + half] * wr;

                // X_new[i+k+half] = X[i+k] - temp
                re[i + k + half] = re[i + k] - tr;
                im[i + k + half] = im[i + k] - ti;

                // X_new[i+k] = X[i+k] + temp
                re[i + k] += tr;
                im[i + k] += ti;
            }
        }
    }
}

// ==================================================================
// 汉宁窗 (Hanning Window) — 减少 FFT 频谱泄漏
// ==================================================================
//
// 【什么是频谱泄漏？】
//   FFT 假设输入信号在分析窗口内是周期性重复的。但实际采样
//   的信号在窗口边界处通常不是整周期，导致首尾不连续。
//   FFT 会把这种"不连续"当作信号的一部分，产生虚假的频率分量，
//   这种现象叫"频谱泄漏"。
//
// 【窗函数的作用】
//   对信号乘以一个窗函数，让信号在窗口两端逐渐衰减到0，
//   消除首尾不连续，从而减少频谱泄漏。
//
// 【汉宁窗公式】
//   w[n] = 0.5 × (1 - cos(2π·n / (N-1))),  n = 0,1,...,N-1
//
//   窗的形状像一口倒扣的钟：
//   w[0]   = 0           ← 完全衰减
//   w[N/4] ≈ 0.5         ← 半衰减
//   w[N/2] = 1.0         ← 窗中心，不衰减
//   w[3N/4]≈ 0.5         ← 半衰减
//   w[N-1] = 0           ← 完全衰减
//
// 【代价】
//   加窗会使频率分辨率略微降低（主瓣变宽），
//   但大幅减少了旁瓣（虚假频率分量），利大于弊。
//
//   [图示：不加窗 vs 加窗的频谱形状]
//   不加窗（矩形窗）：  主瓣窄，旁瓣高（-13dB）
//   汉宁窗：           主瓣略宽，旁瓣低（-31dB）
//
// @param arr  输入数组，原地修改（每个元素乘以窗函数系数）
// ==================================================================
function applyHanningWindow(arr) {
    const n = arr.length;
    for (let i = 0; i < n; i++) {
        // w[i] = 0.5 × (1 - cos(2π × i / (n-1)))
        arr[i] *= 0.5 * (1 - Math.cos(2 * Math.PI * i / (n - 1)));
    }
}

// ==================================================================
// FFT 计算主函数 — 从采样数据到频谱（滑动窗口版本）
// ==================================================================
//
// 【数据来源】
//   每次从 dataBuffer 中取最近的 128 个点，不再维护独立的 fftBuffer。
//   这实现了真正的"滑动窗口"：新数据进来、旧数据滑出，FFT 始终
//   反映最近 ~1.28 秒的频谱。
//
// @param samples    128 个 ADC 采样值（应已包含在 dataBuffer 末尾）
// @param timestamps 对应的 128 个时间戳（用于计算实际采样率）
// ==================================================================
function computeFFT(samples, timestamps) {
    if (samples.length < FFT_SIZE) return;

    // ---- Step 1: 去除直流分量 (DC offset) ----
    const mean = samples.reduce((a, b) => a + b, 0) / FFT_SIZE;
    const re   = samples.map(v => v - mean);  // 去直流 = 交流分量
    const im   = new Array(FFT_SIZE).fill(0); // 实数信号，虚部全零

    // ---- Step 2: 加汉宁窗（减少频谱泄漏）----
    applyHanningWindow(re);

    // ---- Step 3: 执行 FFT（原地修改 re, im）----
    fft(re, im);

    // ---- Step 4: 计算幅度谱 ----
    fftMagnitudes = [];
    let maxMag = 0, maxIdx = 0;
    for (let i = 0; i < FFT_SIZE / 2; i++) {
        const mag = Math.sqrt(re[i] * re[i] + im[i] * im[i]);
        fftMagnitudes.push(mag);
        if (mag > maxMag) { maxMag = mag; maxIdx = i; }
    }

    // ---- Step 5: 计算实际频率（使用传入的时间戳）----
    const binWidth = knownPushRateHz / FFT_SIZE;
    fftNyquist     = knownPushRateHz / 2.0;

    if (maxIdx > 0 && binWidth > 0 && maxMag > fftMagnitudes[0] * 0.1) {
        fftPeakFreq = maxIdx * binWidth;
    } else {
        fftPeakFreq = 0;
    }

    // 保存时间戳引用（供 drawFFT 计算 Nyquist 频率、导出CSV等使用）
    fftTimestamps = timestamps;
    fftReady = true;
}

// ==================================================================
// 绘制 FFT 频谱图
// ==================================================================
// 将 fftMagnitudes[] 中的幅度数据绘制为彩色柱状图。
// X轴 = 频率(Hz)，Y轴 = 幅度
// 颜色从绿渐变到红，表示低频到高频。
// ==================================================================
function drawFFT() {
    if (!fftCtx) return;  // 画布未初始化则跳过

    const cw = fftCtx.canvas.width;    // 800
    const ch = fftCtx.canvas.height;   // 250
    // 绘图边距
    const m  = { top: 10, right: 10, bottom: 30, left: 45 };
    const pw = cw - m.left - m.right;  // 可用绘图宽度
    const ph = ch - m.top - m.bottom;  // 可用绘图高度

    // 清空画布
    fftCtx.clearRect(0, 0, cw, ch);
    fftCtx.fillStyle = "#1e1e2f";
    fftCtx.fillRect(0, 0, cw, ch);

    // 没有频谱数据时只显示空白画布
    if (!fftReady || fftMagnitudes.length === 0) { return; }

    const numBins = fftMagnitudes.length;
    const maxMag  = Math.max(...fftMagnitudes, 0.001);

    // 频谱曲线
    fftCtx.beginPath();
    for (let i = 0; i < numBins; i++) {
        const x = m.left + (i + 0.5) * (pw / numBins);
        const h = (fftMagnitudes[i] / maxMag) * ph * 0.9;
        const y = m.top + ph - h;
        if (i === 0) fftCtx.moveTo(x, y); else fftCtx.lineTo(x, y);
    }
    fftCtx.lineTo(m.left + (numBins - 0.5) * (pw / numBins), m.top + ph);
    fftCtx.lineTo(m.left + 0.5 * (pw / numBins), m.top + ph);
    fftCtx.closePath();
    fftCtx.fillStyle = "rgba(76, 175, 80, 0.15)";
    fftCtx.fill();
    fftCtx.strokeStyle = "#4caf50";
    fftCtx.lineWidth = 2;
    fftCtx.stroke();

    // 绘制Y轴刻度标签（幅度值）
    fftCtx.fillStyle = "#888";
    fftCtx.font = "10px Arial";
    fftCtx.textAlign = "right";
    const ySteps = 4;
    for (let i = 0; i <= ySteps; i++) {
        const y = m.top + ph - (i / ySteps) * ph;
        fftCtx.fillText((maxMag * i / ySteps).toFixed(0), m.left - 5, y + 3);
        // 水平网格线
        fftCtx.strokeStyle = "#333";
        fftCtx.beginPath();
        fftCtx.moveTo(m.left, y);
        fftCtx.lineTo(cw - m.right, y);
        fftCtx.stroke();
    }

    // 绘制X轴频率标签
    fftCtx.textAlign = "center";
    // Nyquist频率 = 采样率 / 2，决定了X轴的上限
    const nyquist = fftNyquist;

    // X轴标注频率值（等间隔取约6个点）
    for (let f = 0; f <= Math.ceil(nyquist);
         f += Math.max(1, Math.round(nyquist / 6))) {
        const x = m.left + (f / nyquist) * pw;
        fftCtx.fillText(f + "Hz", x, ch - m.bottom + 15);
        // 垂直网格线
        fftCtx.strokeStyle = "#333";
        fftCtx.beginPath();
        fftCtx.moveTo(x, m.top);
        fftCtx.lineTo(x, m.top + ph);
        fftCtx.stroke();
    }

    // Y轴标签"幅度"（旋转文字）
    fftCtx.save();
    fftCtx.translate(12, m.top + ph / 2);
    fftCtx.rotate(-Math.PI / 2);
    fftCtx.fillText("幅度", 0, 0);
    fftCtx.restore();
}

// ==================================================================
// 3D瀑布图 — 频率轴(底部水平)、时间轴(右上斜)、幅度轴(向上)
// ==================================================================
const WF_ANGLE = 0.55;  // 深度轴倾斜角 (rad)
const WF_DEPTH = 220;   // 深度方向像素
const WF_AMP   = 90;    // 幅度方向像素

function project3D(bin, rowIndex, amplitude, numBins, totalRows, cw, ch) {
    const mx = 55, my = 30;
    const pw = cw - mx - 30;
    const freqX = (bin / numBins) * pw;
    const depth = (rowIndex / Math.max(totalRows - 1, 1)) * WF_DEPTH;
    const dx = depth * Math.cos(WF_ANGLE);
    const dy = depth * Math.sin(WF_ANGLE);
    const ampH = amplitude * WF_AMP;
    const sx = mx + freqX + dx;
    const baseY = ch - 50 - dy;
    const sy = baseY - ampH;
    return {sx, sy, baseY};
}

function magnitudeToColor(mag, maxMag) {
    const ratio = Math.min(mag / Math.max(maxMag, 0.001), 1.0);
    let r, g, b;
    if (ratio < 0.25) { const t = ratio/0.25; r=0; g=Math.floor(50*t); b=Math.floor(100+155*t); }
    else if (ratio < 0.5) { const t = (ratio-0.25)/0.25; r=0; g=Math.floor(50+180*t); b=Math.floor(255-55*t); }
    else if (ratio < 0.75) { const t = (ratio-0.5)/0.25; r=Math.floor(255*t); g=Math.floor(230+25*t); b=Math.floor(200*(1-t)); }
    else { const t = (ratio-0.75)/0.25; r=255; g=Math.floor(255*(1-t)); b=0; }
    return {r, g, b};
}

function updateSpectrogram() {
    if (!fftReady || fftMagnitudes.length === 0) return;
    const now = Date.now();
    specRows.push([...fftMagnitudes]);
    specTimestamps.push(now);
    specPeakFreqs.push(fftPeakFreq);
    const cutoff = now - SPEC_MAX_SECS * 1000;
    while (specTimestamps.length > 0 && specTimestamps[0] < cutoff) {
        specTimestamps.shift(); specRows.shift(); specPeakFreqs.shift();
    }
    drawSpectrogram();
}

function drawSpectrogram() {
    if (!specCtx) return;
    const ctx = specCtx, cw = ctx.canvas.width, ch = ctx.canvas.height;
    const numBins = 64, totalRows = specRows.length;
    ctx.clearRect(0, 0, cw, ch);
    ctx.fillStyle = "#1e1e2f";
    ctx.fillRect(0, 0, cw, ch);
    if (totalRows === 0 || !fftReady) { drawWaterfallAxes(ctx,cw,ch,totalRows); return; }

    let globalMax = 0.001;
    for (let r = 0; r < totalRows; r++)
        for (let b = 0; b < numBins; b++)
            if (specRows[r][b] > globalMax) globalMax = specRows[r][b];

    // 从远到近画曲线（旧→新，painter's algorithm）
    for (let row = 0; row < totalRows; row++) {
        const age = row / Math.max(totalRows - 1, 1);
        const r = Math.floor(40 + age * 80);
        const g = Math.floor(80 + age * 175);
        const b = Math.floor(180 - age * 130);
        const alpha = 0.4 + age * 0.6;
        ctx.strokeStyle = `rgba(${r},${g},${b},${alpha})`;
        ctx.lineWidth = 1.2;
        ctx.beginPath();
        for (let bin = 0; bin < numBins; bin++) {
            const amp = specRows[row][bin] / globalMax;
            const p = project3D(bin, row, amp, numBins, totalRows, cw, ch);
            if (bin === 0) ctx.moveTo(p.sx, p.sy);
            else ctx.lineTo(p.sx, p.sy);
        }
        ctx.stroke();
    }
    drawWaterfallAxes(ctx, cw, ch, totalRows);
}

function drawWaterfallAxes(ctx, cw, ch, totalRows) {
    const numBins = 64, maxRows = Math.max(totalRows, 1);
    const o  = project3D(0, 0, 0, numBins, maxRows, cw, ch);
    const fe = project3D(numBins, 0, 0, numBins, maxRows, cw, ch);
    const te = project3D(0, Math.max(totalRows-1, 0), 0, numBins, maxRows, cw, ch);

    ctx.strokeStyle = "#888"; ctx.lineWidth = 1; ctx.setLineDash([]);
    // 频率轴（底边）
    ctx.beginPath(); ctx.moveTo(o.sx, o.baseY); ctx.lineTo(fe.sx, fe.baseY); ctx.stroke();
    // 时间轴（右边深度方向）
    ctx.beginPath(); ctx.moveTo(fe.sx, fe.baseY); ctx.lineTo(te.sx, te.baseY); ctx.stroke();
    // 幅度轴（向上）
    ctx.strokeStyle = "#aaa";
    ctx.beginPath(); ctx.moveTo(o.sx, o.baseY); ctx.lineTo(o.sx, o.baseY - WF_AMP - 10); ctx.stroke();

    // 频率标签
    ctx.fillStyle = "#aaa"; ctx.font = "10px Arial"; ctx.textAlign = "center";
    const nyquist = fftNyquist;
    for (let f = 0; f <= Math.ceil(nyquist); f += Math.max(1, Math.round(nyquist/5))) {
        const bin = Math.round((f/nyquist)*numBins);
        const p = project3D(bin, 0, 0, numBins, maxRows, cw, ch);
        ctx.fillText(f+'Hz', p.sx, p.baseY+15);
    }
    ctx.fillText('频率 →', fe.sx+30, fe.baseY);

    // 时间标签
    ctx.textAlign = "left";
    for (let i = 0; i <= 4; i++) {
        const row = Math.floor((i/4)*Math.max(totalRows-1,0));
        const p = project3D(numBins, row, 0, numBins, maxRows, cw, ch);
        ctx.fillText((row*FFT_SIZE).toString(), p.sx+8, p.baseY+4);
    }
    ctx.save();
    const lp = project3D(numBins, Math.floor(Math.max(totalRows-1,0)/2), 0, numBins, maxRows, cw, ch);
    ctx.translate(lp.sx+40, lp.baseY); ctx.rotate(WF_ANGLE);
    ctx.fillText('采样点 →', 0, 0); ctx.restore();

    // 幅度标签
    ctx.textAlign = "right";
    ctx.fillText('幅度 ↑', o.sx-5, o.baseY-WF_AMP-15);

    // 状态
    const uniqueSamples = totalRows>0 ? FFT_SIZE+(totalRows-1)*FFT_STEP : 0;
    let avgFreq = 0;
    if (specPeakFreqs.length>0) { const s=specPeakFreqs.reduce((a,b)=>a+b,0); avgFreq=s/specPeakFreqs.length; }
    document.getElementById("specStatus").innerText = totalRows+'次FFT · '+uniqueSamples+'采样点';
    document.getElementById("avgFreqLabel").innerText = avgFreq.toFixed(2);
}

// ==================================================================
// 波形绘制
// ==================================================================

// 绘制坐标轴和网格
function drawAxisGrid(){
    ctx.strokeStyle = "#666";
    ctx.lineWidth = 1;

    // 垂直网格线（每隔40px）
    for (let i = Y_LABEL_WIDTH; i < canvasW; i += 40) {
        ctx.beginPath();
        ctx.moveTo(i, 0);
        ctx.lineTo(i, canvasH);
        ctx.stroke();
    }

    // 水平网格线 + Y轴刻度标签
    const scaleY = canvasH / Y_MAX;   // 像素/ADC单位
    Y_TICKS.forEach(val => {
        const yPos = canvasH - val * scaleY;
        ctx.beginPath();
        ctx.moveTo(Y_LABEL_WIDTH, yPos);
        ctx.lineTo(canvasW, yPos);
        ctx.stroke();
        ctx.fillText(val.toString(), 5, yPos + 4);
    });

    // Y轴旋转标签"ADC数值"
    ctx.save();
    ctx.translate(15, canvasH / 2);
    ctx.rotate(-Math.PI / 2);
    ctx.fillText("ADC数值", 0, 0);
    ctx.restore();

    // 绘图区域边框
    ctx.strokeStyle = "#777";
    ctx.strokeRect(Y_LABEL_WIDTH, 0, canvasW - Y_LABEL_WIDTH, canvasH);
}

// 绘制实时波形曲线
function drawWave(){
    ctx.clearRect(0, 0, canvasW, canvasH);
    if (dataBuffer.length < 2) { drawAxisGrid(); return; }
    const drawCount = Math.min(dataBuffer.length, DISPLAY_POINTS);
    const startIdx  = dataBuffer.length - drawCount;
    const stepX  = (canvasW - Y_LABEL_WIDTH) / drawCount;
    const scaleY = canvasH / Y_MAX;
    ctx.beginPath();
    ctx.strokeStyle = "#4caf50";
    ctx.lineWidth   = 2;
    for (let i = 0; i < drawCount; i++) {
        const x = Y_LABEL_WIDTH + i * stepX;
        const y = canvasH - dataBuffer[startIdx + i] * scaleY;
        i === 0 ? ctx.moveTo(x, y) : ctx.lineTo(x, y);
    }
    ctx.stroke();
    ctx.lineTo(Y_LABEL_WIDTH + (drawCount - 1) * stepX, canvasH);
    ctx.lineTo(Y_LABEL_WIDTH, canvasH);
    ctx.closePath();
    ctx.fillStyle = "rgba(76, 175, 80, 0.1)";
    ctx.fill();
    drawAxisGrid();
}

// ==================================================================
// 从时间戳计算实际采样率
// ==================================================================
// 由于 WebSocket 推送间隔可能波动（网络延迟、ESP32负载变化），
// 不能用假设的固定采样率（如100Hz）。此函数根据实际时间戳
// 计算真实的平均采样率。
//
// @param tsArray  时间戳数组（Date.now() 毫秒值）
// @return 实际采样率 (Hz)，数据不足时返回 0
// ==================================================================
function getActualSampleRate(tsArray) {
    if (tsArray.length < 20) return 0;    // 至少20个数据点才有意义

    const n  = tsArray.length;
    // 时间跨度（秒）
    const dt = (tsArray[n - 1] - tsArray[0]) / 1000.0;
    if (dt < 0.05) return 0;              // 时间跨度太短，不准

    // 采样率 = (数据点数 - 1) / 时间跨度
    return (n - 1) / dt;
}

// ==================================================================
// JS端频率计算 — 过零检测法 (Zero-Crossing Detection)
// ==================================================================
// 这是独立于ESP32端频率测量的备用方法。
// ESP32端用滞回比较器检测脉冲（硬件方式），
// JS端用软件过零检测，两种方法可以互相验证。
//
// 【过零检测原理】
//   1. 去直流（减均值），让信号围绕0上下波动
//   2. 统计信号穿越0的次数
//   3. 每次过零 = 半个周期，因此：频率 = (过零次数/2) / 时间窗口
//
//   例如：在1秒内检测到100次过零，
//   频率 = (100 / 2) / 1.0 = 50 Hz
//
//   [图解]
//   信号:  /\  /\  /\  /\
//         /  \/  \/  \/  \
//   -----0---0---0---0----  ← 过零点（信号穿越均值线）
//   过零次数 = 8（4个完整周期）
//   周期数 = 8 / 2 = 4
//   频率 = 4 / 时间窗口
// ==================================================================
function computeJsFreq() {
    if (dataBuffer.length < 20 || dataTimestamps.length < 20) return 0;

    // 实际时间窗口（秒）
    const dt = (dataTimestamps[dataTimestamps.length - 1] -
                dataTimestamps[0]) / 1000.0;
    if (dt < 0.1) return 0;   // 时间窗口小于0.1秒，结果不可靠

    // Step 1: 去除直流分量
    // 计算所有数据的平均值（= 直流分量 ≈ 光强的平均值）
    const mean = dataBuffer.reduce((a, b) => a + b, 0) / dataBuffer.length;

    // Step 2: 统计过零次数
    // 过零 = 相邻两点分别位于均值线的两侧 → a × b < 0
    let crossings = 0;
    for (let i = 1; i < dataBuffer.length; i++) {
        const a = dataBuffer[i - 1] - mean;   // 前一点（去直流后）
        const b = dataBuffer[i] - mean;       // 当前点（去直流后）
        if (a * b < 0) crossings++;           // 异号 → 穿越了均值线
    }

    // Step 3: 计算频率
    // crossings/2 = 完整周期数（每个周期穿越均值线2次：上升一次，下降一次）
    // 频率 = 周期数 / 时间
    return (crossings / 2) / dt;
}

// ==================================================================
// WebSocket 数据接收处理
// ==================================================================
// 每次收到 ESP32 推送的 JSON 数据时调用。
//
// 接收格式: {"v": ADC值, "f": 频率Hz, "ok": 有效性}
// 例如: {"v":2048.0,"f":25.00,"ok":1}
//
// 此函数是数据流的中枢，它：
// 1. 解析 JSON 获取 ADC值 和 频率
// 2. 将数据加入波形缓冲区（dataBuffer）
// 3. 将数据加入 FFT 缓冲区（如果 fftActive）
// 4. 触发波形重绘
// 5. 触发 FFT 计算（当缓冲区满128点）
// ==================================================================
function pushData(rawStr) {
    // ---- 解析 JSON ----
    let adcVal = 0, freqVal = 0, ok = 0, ov = 0;
    try {
        const obj = JSON.parse(rawStr);
        adcVal  = obj.v;
        freqVal = obj.f;
        ok      = obj.ok;
        ov      = obj.ov || 0;
    } catch (e) {
        // 兼容旧格式（纯数字字符串）
        adcVal  = parseFloat(rawStr);
        freqVal = 0;
        ok      = 0;
    }
    if (isNaN(adcVal)) return;

    signalValid = (ok === 1);

    // 缓冲区溢出警告
    if (ov === 1) {
        const warn = document.getElementById("overflowWarn");
        warn.style.display = "block";
        setTimeout(() => { warn.style.display = "none"; }, 3000);
    }

    // ---- 全部数据累积（相对时间秒，从页面打开算起）----
    allDataList.push({
        timeSec: (Date.now() - pageStartTime) / 1000,
        adcValue: adcVal,
        voltage: adcVal * 3.3 / 4095
    });
    while (allDataList.length > ALL_DATA_MAX) allDataList.shift();

    // ---- 录制功能：保存数据 ----
    if (isRecording) {
        recDataList.push({
            timeSec: (Date.now() - recStartTime) / 1000,
            adcValue: adcVal,
            voltage: adcVal * 3.3 / 4095
        });
    }

    // ---- 波形缓冲区更新 ----
    // dataBuffer 始终保持最近 MAX_POINTS(200) 个点
    dataBuffer.push(adcVal);
    dataTimestamps.push(Date.now());
    while (dataBuffer.length > MAX_POINTS) {
        dataBuffer.shift();
        dataTimestamps.shift();
    }
    drawWave();   // 重绘波形

    // ---- 显示信息更新 ----
    document.getElementById("currentValue").innerText = adcVal.toFixed(1);

    // ---- FFT 滑动窗口：每新增 8 个数据点重新计算一次 ----
    // 不需要手动点击按钮，数据一到就自动触发。
    // 每次都取 dataBuffer 中最近 128 个点做 FFT，旧数据自动滑出。
    fftNewCount++;
    if (fftNewCount >= FFT_STEP && dataBuffer.length >= FFT_SIZE) {
        fftNewCount = 0;
        // 从波形缓冲区取最近128个点（真正的滑动窗口）
        computeFFT(dataBuffer.slice(-FFT_SIZE), dataTimestamps.slice(-FFT_SIZE));
        drawFFT();
        updateSpectrogram();
        // 更新主频率显示
        const peakInfo = fftPeakFreq > 0
            ? '  |  主频: ' + fftPeakFreq.toFixed(2) + ' Hz'
            : '';
        document.getElementById("fftStatus").innerHTML =
            '<span style="color:#4caf50;">● 实时运行中</span>';
        document.getElementById("fftPeakFreq").innerText = peakInfo;
    }
}

// ==================================================================
// WebSocket 连接管理
// ==================================================================
function connectWs(){
    // 清理可能残留的旧连接
    if (ws) { try { ws.close(); } catch (e) {} }

    // 创建 WebSocket 连接到 ESP32 的 81 端口
    // window.location.hostname = "192.168.4.1"（ESP32的AP地址）
    ws = new WebSocket(`ws://${window.location.hostname}:81`);

    // 连接成功
    ws.onopen = () => {
        document.getElementById("statusLabel").innerText = "🟢 已连接";
        document.getElementById("statusLabel").className = "status connected";
    };

    // 收到数据 → 交给 pushData 处理
    ws.onmessage = (e) => {
        try {
            const msg = JSON.parse(e.data);
            if (msg.cmd === 'sync') {
                document.getElementById('sampleRateInput').value = msg.hz;
                document.getElementById('sampleRateLabel').innerText = '~'+msg.hz;
                knownPushRateHz = msg.hz;
                return;
            }
        } catch(_) {}
        pushData(e.data);
    };

    // 连接错误（用于调试）
    ws.onerror = (e) => {
        console.error("WebSocket error:", e);
    };

    // 连接断开 → 5秒后自动重连
    ws.onclose = () => {
        document.getElementById("statusLabel").innerText = "🔴 断开，5秒重连";
        document.getElementById("statusLabel").className = "status disconnected";
        setTimeout(connectWs, 5000);
    };
}

// ==================================================================
// 按钮事件绑定
// ==================================================================
function bindButtonEvent(){
    startRecBtn   = document.getElementById("startRecBtn");
    stopRecBtn    = document.getElementById("stopRecBtn");
    exportAllBtn  = document.getElementById("exportAllBtn");
    recStatusText = document.getElementById("recStatus");

    // ---- 开始录制 ----
    startRecBtn.onclick = () => {
        if (isRecording) return;
        isRecording  = true;
        recDataList  = [];
        recStartTime = Date.now();
        startRecBtn.style.display = "none";
        stopRecBtn.style.display  = "block";
        recStatusText.innerText   = "🔴 正在录制...";
        recStatusText.style.color = "#f44336";
    };

    // ---- 生成报告（共用函数）----
    function buildReport(title, csvDataList) {
        const ts = new Date().getTime();
        const waveImg = document.getElementById("waveCanvas").toDataURL("image/png");
        const fftImg  = fftReady ? document.getElementById("fftCanvas").toDataURL("image/png") : null;
        const specImg = (specRows.length>0) ? document.getElementById("specCanvas").toDataURL("image/png") : null;

        // CSV（使用传入的数据源，时间单位秒）
        let recCsv = '';
        if (csvDataList && csvDataList.length > 0) {
            recCsv = "时间s,ADC数值,电压V\n";
            csvDataList.forEach(item => {
                recCsv += `${item.timeSec.toFixed(3)},${item.adcValue},${item.voltage.toFixed(4)}\n`;
            });
        }
        // FFT CSV
        let fftCsv = '';
        if (fftReady && fftMagnitudes.length > 0) {
            const bw = fftNyquist / (FFT_SIZE / 2);
            fftCsv = "频率Hz,幅度\n";
            fftMagnitudes.forEach((mag, i) => { fftCsv += `${(i*bw).toFixed(3)},${mag.toFixed(2)}\n`; });
        }
        // 时频图JSON
        let specJson = '';
        if (specRows.length > 0) {
            const bw = fftNyquist / (FFT_SIZE / 2);
            const data = specRows.map((row, idx) => ({
                fftIndex: idx,
                frequencies: row.map((mag, bin) => ({hz:+(bin*bw).toFixed(2), amp:+mag.toFixed(2)}))
            }));
            specJson = JSON.stringify(data, null, 2);
        }

        const esc = (s) => s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
        const avgFreq = specPeakFreqs.length>0 ? (specPeakFreqs.reduce((a,b)=>a+b,0)/specPeakFreqs.length).toFixed(2) : '--';

        return `<!DOCTYPE html><html><head><meta charset="UTF-8"><title>${title}</title>
<style>body{font-family:sans-serif;background:#1e1e2f;color:#eee;padding:20px;max-width:900px;margin:auto;}
h1{color:#ffaa66;text-align:center}h2{color:#4caf50;border-bottom:1px solid #444;margin-top:30px}
img{max-width:100%;border:1px solid #555;margin:10px 0}
pre{background:#2a2a3a;padding:10px;border-radius:4px;overflow:auto;max-height:350px;font-size:12px}
.info{color:#aaa;font-size:14px}</style></head><body>
<h1>${title}</h1>
<p class="info">导出时间: ${new Date().toLocaleString()}</p>
<p class="info">ADC/推送: ${knownPushRateHz}Hz | Nyquist: ${fftNyquist.toFixed(1)}Hz</p>
<p class="info">FFT峰值: ${fftPeakFreq.toFixed(2)}Hz | 6秒均值: ${avgFreq}Hz | 数据: ${csvDataList?csvDataList.length:0}点</p>
<h2>📈 波形截图</h2><img src="${waveImg}">
<h2>📊 FFT 频谱图</h2>${fftImg?'<img src="'+fftImg+'">':'<p>FFT尚未就绪</p>'}
<h2>🌊 时频图 (3D瀑布图)</h2>${specImg?'<img src="'+specImg+'">':'<p>时频图尚未就绪</p>'}
<h2>📋 数据 CSV (${csvDataList?csvDataList.length:0}点)</h2><pre>${esc(recCsv)||'无录制数据'}</pre>
<h2>📊 FFT 频谱数据 CSV (${fftMagnitudes.length} bins)</h2><pre>${esc(fftCsv)||'FFT未就绪'}</pre>
<h2>🗂️ 时频图原始数据 JSON (${specRows.length} 行 × ${fftMagnitudes.length} bins)</h2><pre>${esc(specJson)||'时频图未就绪'}</pre>
</body></html>`;
    }

    // ---- 停止录制 → 完整报告（录制窗口数据）----
    stopRecBtn.onclick = () => {
        if (!isRecording) return;
        isRecording = false;
        startRecBtn.style.display = "block";
        stopRecBtn.style.display  = "none";
        recStatusText.innerText   = "✅ 报告已下载";
        recStatusText.style.color = "#4caf50";
        const html = buildReport("📈 OPT101 录制报告", recDataList);
        const blob = new Blob([html], {type:"text/html;charset=utf-8"});
        const url = URL.createObjectURL(blob);
        const a = document.createElement("a");
        a.download = "OPT101_录制报告_"+new Date().getTime()+".html";
        a.href=url; a.click(); URL.revokeObjectURL(url);
    };

    // ---- 导出全部 → 完整报告（从打开至今的全部数据，上限10000）----
    exportAllBtn.onclick = () => {
        const html = buildReport("📈 OPT101 全部数据报告", allDataList);
        const blob = new Blob([html], {type:"text/html;charset=utf-8"});
        const url = URL.createObjectURL(blob);
        const a = document.createElement("a");
        a.download = "OPT101_全部数据_"+new Date().getTime()+".html";
        a.href=url; a.click(); URL.revokeObjectURL(url);
    };
}

// ==================================================================
// 页面加载完成后的初始化
// ==================================================================
function onSampleRateChange() {
    let hz = parseInt(document.getElementById('sampleRateInput').value);
    if (isNaN(hz) || hz < 20) hz = 20;
    if (hz > 300) hz = 300;
    document.getElementById('sampleRateInput').value = hz;
    knownPushRateHz = hz;
    allDataList = [];
    if (ws && ws.readyState === WebSocket.OPEN)
        ws.send(JSON.stringify({cmd:'setRate',hz:hz}));
    document.getElementById('sampleRateLabel').innerText = '~'+hz;
}

window.onload = () => {
    try { connectWs(); } catch(e) { console.error(e); }
    try {
        initCanvas(); drawAxisGrid(); drawFFT(); drawSpectrogram(); bindButtonEvent();
        const inp = document.getElementById('sampleRateInput');
        inp.onchange = onSampleRateChange;
        inp.onkeyup = (e) => { if (e.key==='Enter') onSampleRateChange(); };
    } catch(e) {
        document.getElementById("statusLabel").innerText = "❌ JS错误: "+e.message;
    }
};
</script>

</body>
</html>
)rawliteral";

// =====================================================================
// 第二部分：C++ 服务器端代码
// =====================================================================

// 全局设置（默认: 5ms采样 / 10ms推送）
SensorSettings g_settings = {5000, 5000, false};  // 默认200Hz → 5000µs

// 全局服务器对象
WebServer server(80);
WebSocketsServer webSocket(81);

// ==================== HTTP 请求处理 ====================

void handleRoot() {
  server.send(200, "text/html", index_html);
}

void handleNotFound() {
  server.send(404, "text/plain", "404: Not Found");
}

// ==================== WebSocket 事件回调 ====================
void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t * payload, size_t length) {
  if (type == WStype_CONNECTED) {
    Serial.printf("[WebSocket] Client #%u connected\n", num);
    char settingsMsg[48];
    int hz = 1000000 / g_settings.sampleIntervalUs;
    snprintf(settingsMsg, sizeof(settingsMsg), "{\"cmd\":\"sync\",\"hz\":%d}", hz);
    webSocket.sendTXT(num, settingsMsg);
  } else if (type == WStype_DISCONNECTED) {
    Serial.printf("[WebSocket] Client #%u disconnected\n", num);
  } else if (type == WStype_TEXT) {
    char text[64] = {0};
    size_t len = length < 63 ? length : 63;
    memcpy(text, payload, len);
    int hz = 0;
    if (sscanf(text, "{\"cmd\":\"setRate\",\"hz\":%d}", &hz) == 1) {
      if (hz >= 20 && hz <= 300) {
        g_settings.sampleIntervalUs = 1000000 / hz;
        g_settings.pushIntervalUs   = g_settings.sampleIntervalUs;
        g_settings.pendingChange    = true;
      }
    }
  }
}

// ==================== 对外接口函数实现 ====================

// 初始化 Web 服务器和 WebSocket 服务器
void webBegin() {
  // 注册 HTTP 路由
  server.on("/", handleRoot);
  server.onNotFound(handleNotFound);
  server.begin();   // 启动 HTTP 服务器（监听 80 端口）
  Serial.println("[Web] HTTP server started on port 80");

  // 启动 WebSocket 服务器并注册事件回调
  webSocket.begin(); // 启动 WebSocket 服务器（监听 81 端口）
  webSocket.onEvent(onWebSocketEvent);
  Serial.println("[Web] WebSocket server started on port 81");
}

// Web 服务主循环 — 必须在 loop() 中频繁调用
void webLoop() {
  server.handleClient();  // 处理 HTTP 请求（新客户端连接、数据收发）
  webSocket.loop();       // 处理 WebSocket（新连接握手、数据帧、心跳）
}

// 将传感器数据以 JSON 格式推送到所有已连接的 WebSocket 客户端
void webPushData(float adcValue, float freq, bool valid, bool overflow) {
  char buf[80];
  snprintf(buf, sizeof(buf),
           "{\"v\":%.1f,\"f\":%.2f,\"ok\":%d,\"ov\":%d}",
           adcValue, freq, valid ? 1 : 0, overflow ? 1 : 0);
  webSocket.broadcastTXT(buf);
}
