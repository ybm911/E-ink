/**
 * config.example.h — 配置模板
 *
 * 使用方法：复制本文件为 config.h，填入你自己的信息。
 * config.h 已被 .gitignore 排除，不会被提交。
 */

#pragma once

// ── Wi-Fi ──
#define WIFI_SSID       "your-wifi-ssid"
#define WIFI_PASS       "your-wifi-password"

// ── DeepSeek 账号（platform.deepseek.com 登录手机号/密码）──
#define DS_MOBILE       "13800000000"
#define DS_PASSWORD     "your-deepseek-password"
#define DS_AREA_CODE    "+86"

// ── 刷新间隔（毫秒）──
#define UPDATE_INTERVAL_MS  180000
