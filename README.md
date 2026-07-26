# DeepSeek Usage E-Ink Monitor

用 ESP8266 + 2.7 寸三色墨水屏实时显示 DeepSeek 账户余额和本月用量。

- 屏幕：2.7" 三色墨水屏（GxEPD2_270c，264×176）
- 主控：ESP8266（NodeMCU 等）
- 显示内容：余额（红色大字）、本月已用 token、本月消费、更新时间、消费进度条
- 每 3 分钟自动刷新；登录 token 缓存在 EEPROM，6 小时内重启免登录

## 接线

| 墨水屏 | ESP8266 |
|--------|---------|
| CS     | GPIO15  |
| DC     | GPIO4   |
| RST    | GPIO2   |
| BUSY   | GPIO5   |

## 依赖库

- [GxEPD2](https://github.com/ZinggJM/GxEPD2)（及其依赖 Adafruit GFX）
- [ArduinoJson](https://arduinojson.org) 7.x
- ESP8266 Arduino Core 3.x

## 使用

1. 克隆后确保 sketch 文件夹名为 `e-ink_api_27`（与 .ino 同名，Arduino IDE 要求）
2. 复制 `config.example.h` 为 `config.h`，填入 WiFi 和 DeepSeek 账号信息
3. Arduino IDE 选择 NodeMCU 1.0 (ESP-12E) 或对应的 ESP8266 板型，编译烧录

`config.h` 已被 `.gitignore` 排除，密码不会进入 git。

## 说明

本项目通过 platform.deepseek.com 的网页端接口（手机号+密码登录）获取账户概要，
非官方 API，接口变动可能导致失效。
