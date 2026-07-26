/**
 * DeepSeek Usage Monitor — E-Ink Display (2.7")
 *
 * 从 DeepSeek API 获取账户余额和用量信息，每分钟刷新显示在墨水屏上。
 *
 * 所需库:
 *   - GxEPD2        https://github.com/ZinggJM/GxEPD2
 *   - ArduinoJson   https://arduinojson.org
 *
 * 接线参考:
 *   GxEPD2_270c(CS=15, DC=4, RST=2, BUSY=5)
 */

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <GxEPD2_3C.h>
#include <EEPROM.h>

// ═══════════════════════════════════════════════════════════════
//  用户配置区 — 见 config.h（首次使用请复制 config.example.h）
// ═══════════════════════════════════════════════════════════════

#if __has_include("config.h")
#include "config.h"
#else
#error "缺少 config.h — 请复制 config.example.h 为 config.h 并填写 WiFi 和 DeepSeek 账号信息"
#endif

// ═══════════════════════════════════════════════════════════════
//  API 常量
// ═══════════════════════════════════════════════════════════════

#define API_HOST        "platform.deepseek.com"
#define API_LOGIN       "/auth-api/v0/users/login"
#define API_SUMMARY     "/api/v0/users/get_user_summary"

// ═══════════════════════════════════════════════════════════════
//  全局对象
// ═══════════════════════════════════════════════════════════════

// 2.7" 三色墨水屏 (264x176)
GxEPD2_3C<GxEPD2_270c, GxEPD2_270c::HEIGHT> display(GxEPD2_270c(15, 4, 2, 5));

#include <Fonts/FreeSansBold9pt7b.h>

// EEPROM 布局: [0..3]=保存时的 Unix 时间戳  [8..]=token (NUL 结尾)
// JWT token 通常 300~800 字符，旧的 256 字节会截断导致缓存失效
#define EEPROM_SIZE      2048
#define TOKEN_TIME_ADDR  0
#define TOKEN_ADDR       8
#define TOKEN_MAX        (EEPROM_SIZE - TOKEN_ADDR - 1)

String authToken = "";
unsigned long lastUpdateMs = 0;
unsigned long bootTime = 0;

struct UsageData {
  String balance;
  String monthlyTokens;
  String tokenLimit;
  String monthlyCost;
  String estTokens;
  float usagePercent;
  bool valid;
};

// ── 函数声明 ──
bool connectWiFi();
String httpPost(const char* path, const String& body, bool withAuth);
String httpGet(const char* path);
String readResponseBody(WiFiClientSecure &client);
bool loginDeepSeek();
bool fetchUsageData(UsageData &data);
void saveToken(const String &token);
String loadToken();
void clearToken();
void displayUsage(const UsageData &data);
void displaySplash(const char* line1, const char* line2 = nullptr);
String fmtNumber(const String &num);

// ═══════════════════════════════════════════════════════════════
//  setup / loop
// ═══════════════════════════════════════════════════════════════

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== DeepSeek E-Ink Monitor (2.7\") ===");
  Serial.printf("Free heap: %d bytes\n", ESP.getFreeHeap());

  display.init();
  display.setRotation(0);  // 旋转 180°（相对原方向）
  display.setFullWindow();

  Serial.printf("After display.init() heap: %d bytes\n", ESP.getFreeHeap());

  EEPROM.begin(EEPROM_SIZE);

  displaySplash("Connecting WiFi...");
  if (!connectWiFi()) {
    displaySplash("WiFi FAILED", "Check SSID / Password");
    return;
  }
  displaySplash("WiFi OK");

  authToken = loadToken();

  if (authToken.length() == 0) {
    displaySplash("Logging in...");
    if (!loginDeepSeek()) {
      displaySplash("Login FAILED", "Check credentials");
      return;
    }
  }

  UsageData data;
  if (fetchUsageData(data)) {
    displayUsage(data);
    lastUpdateMs = millis();
  } else {
    displaySplash("Retry login...");
    clearToken();
    if (loginDeepSeek() && fetchUsageData(data)) {
      displayUsage(data);
      lastUpdateMs = millis();
    } else {
      displaySplash("API Error", "Retry in 30s");
      lastUpdateMs = millis() - UPDATE_INTERVAL_MS + 30000;
    }
  }

  bootTime = millis();
}

void loop() {
  unsigned long now = millis();

  // 无符号减法天然处理 millis() 回绕
  if (now - lastUpdateMs < UPDATE_INTERVAL_MS) {
    delay(500);
    return;
  }
  lastUpdateMs = now;

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("WiFi lost, reconnecting...");
    displaySplash("WiFi lost", "Reconnecting...");
    if (!connectWiFi()) return;
  }

  if (authToken.length() == 0) {
    if (!loginDeepSeek()) return;
  }

  UsageData data;
  if (fetchUsageData(data)) {
    displayUsage(data);
  } else {
    Serial.println("Fetch failed, re-login...");
    clearToken();
    if (loginDeepSeek() && fetchUsageData(data)) {
      displayUsage(data);
    }
  }
}

// ═══════════════════════════════════════════════════════════════
//  Wi-Fi
// ═══════════════════════════════════════════════════════════════

bool connectWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi OK  IP: ");
    Serial.println(WiFi.localIP());
    configTime("CST-8", "ntp.aliyun.com", "ntp1.aliyun.com", "pool.ntp.org");
    return true;
  }

  Serial.println("WiFi FAILED");
  return false;
}

// ═══════════════════════════════════════════════════════════════
//  HTTP
// ═══════════════════════════════════════════════════════════════

WiFiClientSecure* createSecureClient() {
  WiFiClientSecure* c = new WiFiClientSecure();
  if (!c) return nullptr;
  c->setInsecure();
  c->setBufferSizes(1024, 512);
  c->setTimeout(12000);
  return c;
}

String httpPost(const char* path, const String& body, bool withAuth) {
  Serial.printf("POST %s  heap: %d\n", path, ESP.getFreeHeap());

  WiFiClientSecure* client = createSecureClient();
  if (!client) return "";

  if (!client->connect(API_HOST, 443)) {
    delete client;
    return "";
  }

  String req = "POST ";
  req += path;
  req += " HTTP/1.1\r\nHost: ";
  req += API_HOST;
  req += "\r\nUser-Agent: DeepSeekUsage/1.0\r\nContent-Type: application/json\r\n";
  req += "x-app-version: 1.0.0\r\nOrigin: https://";
  req += API_HOST;
  req += "\r\n";

  if (withAuth && authToken.length() > 0) {
    req += "Authorization: Bearer ";
    req += authToken;
    req += "\r\n";
  }

  req += "Content-Length: ";
  req += body.length();
  req += "\r\nConnection: close\r\n\r\n";
  req += body;

  client->print(req);
  String resp = readResponseBody(*client);
  delete client;
  return resp;
}

String httpGet(const char* path) {
  Serial.printf("GET %s  heap: %d\n", path, ESP.getFreeHeap());

  WiFiClientSecure* client = createSecureClient();
  if (!client) return "";

  if (!client->connect(API_HOST, 443)) {
    delete client;
    return "";
  }

  String req = "GET ";
  req += path;
  req += " HTTP/1.1\r\nHost: ";
  req += API_HOST;
  req += "\r\nUser-Agent: DeepSeekUsage/1.0\r\n";
  req += "x-app-version: 1.0.0\r\nAuthorization: Bearer ";
  req += authToken;
  req += "\r\nConnection: close\r\n\r\n";

  client->print(req);
  String resp = readResponseBody(*client);
  delete client;
  return resp;
}

// 批量读取 n 字节到 out，带超时；必须持续喂看门狗（delay），否则 ESP8266 会复位
static bool readN(WiFiClientSecure &client, String &out, int n, unsigned long timeoutMs) {
  char buf[128];
  while (n > 0) {
    int avail = client.available();
    if (avail <= 0) {
      if (!client.connected()) return false;
      unsigned long t0 = millis();
      while (!client.available()) {
        if (millis() - t0 > timeoutMs) return false;
        if (!client.connected() && !client.available()) return false;
        delay(1);  // 喂看门狗
      }
      continue;
    }
    int toRead = min(n, min(avail, (int)sizeof(buf)));
    int got = client.read((uint8_t*)buf, toRead);
    if (got <= 0) return false;
    out.concat(buf, got);
    n -= got;
  }
  return true;
}

String readResponseBody(WiFiClientSecure &client) {
  unsigned long t = millis();
  while (!client.available() && client.connected()) {
    if (millis() - t > 15000) {
      client.stop();
      return "";
    }
    delay(1);  // 喂看门狗
  }

  int contentLength = -1;
  bool chunked = false;
  String line;

  while (client.available() || client.connected()) {
    line = client.readStringUntil('\n');
    String lower = line;
    lower.toLowerCase();
    if (lower.startsWith("content-length:"))
      contentLength = line.substring(line.indexOf(':') + 1).toInt();
    if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0)
      chunked = true;
    if (line == "\r" || line.length() == 0) break;
    if (!client.available() && !client.connected()) break;
  }

  String body;
  if (chunked) {
    while (client.available() || client.connected()) {
      String sizeLine = client.readStringUntil('\n');
      sizeLine.trim();
      if (sizeLine.length() == 0) continue;
      int chunkSize = (int)strtol(sizeLine.c_str(), nullptr, 16);
      if (chunkSize <= 0) break;
      if (!readN(client, body, chunkSize, 3000)) break;
      client.readStringUntil('\n');  // 消费块尾 CRLF
    }
  } else if (contentLength > 0) {
    body.reserve(contentLength);  // 预分配，避免堆碎片
    readN(client, body, contentLength, 3000);
  } else {
    // 无长度信息：读到连接关闭
    char buf[128];
    while (client.available() || client.connected()) {
      int avail = client.available();
      if (avail > 0) {
        int got = client.read((uint8_t*)buf, min(avail, (int)sizeof(buf)));
        if (got > 0) body.concat(buf, got);
      } else {
        delay(5);
      }
    }
  }

  client.stop();
  return body;
}

// ═══════════════════════════════════════════════════════════════
//  DeepSeek API
// ═══════════════════════════════════════════════════════════════

bool loginDeepSeek() {
  if (DS_MOBILE[0] == 0 || DS_PASSWORD[0] == 0) {
    Serial.println("Credentials not set!");
    return false;
  }

  String deviceId = String("esp8266_") + String(ESP.getChipId(), HEX);

  JsonDocument doc;
  doc["email"] = "";
  doc["mobile"] = DS_MOBILE;
  doc["password"] = DS_PASSWORD;
  doc["area_code"] = DS_AREA_CODE;
  doc["device_id"] = deviceId;
  doc["os"] = "web";

  String body;
  serializeJson(doc, body);

  String resp = httpPost(API_LOGIN, body, false);
  if (resp.length() == 0) {
    Serial.println("Login: empty response");
    return false;
  }

  JsonDocument jd;
  DeserializationError err = deserializeJson(jd, resp);
  if (err) {
    Serial.print("Login JSON error: ");
    Serial.println(err.c_str());
    return false;
  }

  int code = jd["code"] | -1;
  if (code != 0) {
    Serial.printf("Login API error, code=%d\n", code);
    return false;
  }

  const char* token = jd["data"]["biz_data"]["user"]["token"];
  if (!token || strlen(token) == 0) {
    Serial.println("Login: no token");
    return false;
  }

  authToken = String(token);
  saveToken(authToken);
  Serial.println("Login OK");
  return true;
}

bool fetchUsageData(UsageData &data) {
  data.valid = false;

  String summaryResp = httpGet(API_SUMMARY);
  if (summaryResp.length() == 0) {
    Serial.println("Fetch summary: empty");
    return false;
  }

  // 只解析需要的字段，显著降低内存峰值（完整响应可能有数 KB）
  JsonDocument filter;
  filter["code"] = true;
  filter["data"]["biz_data"]["monthly_token_usage"] = true;
  filter["data"]["biz_data"]["current_token"] = true;
  filter["data"]["biz_data"]["normal_wallets"][0]["balance"] = true;
  filter["data"]["biz_data"]["normal_wallets"][0]["token_estimation"] = true;
  filter["data"]["biz_data"]["monthly_costs"][0]["amount"] = true;

  JsonDocument summaryDoc;
  DeserializationError err = deserializeJson(summaryDoc, summaryResp,
                                             DeserializationOption::Filter(filter));
  if (err) {
    Serial.print("Summary JSON error: ");
    Serial.println(err.c_str());
    return false;
  }

  int summaryCode = summaryDoc["code"] | -1;
  if (summaryCode != 0) {
    Serial.printf("Summary API error, code=%d\n", summaryCode);
    return false;
  }

  JsonObject bizData = summaryDoc["data"]["biz_data"];
  if (bizData.isNull()) {
    Serial.println("Summary: no biz_data");
    return false;
  }

  String monthlyTokens = bizData["monthly_token_usage"] | "0";
  String tokenLimit   = bizData["current_token"] | "0";

  String balance = "0", estTokens = "0";
  JsonArray wallets = bizData["normal_wallets"];
  if (wallets.size() > 0) {
    balance   = wallets[0]["balance"] | "0";
    estTokens = wallets[0]["token_estimation"] | "0";
  }

  String monthlyCost = "0";
  JsonArray costs = bizData["monthly_costs"];
  if (costs.size() > 0) {
    monthlyCost = costs[0]["amount"] | "0";
  }

  float pct = 0;
  float used = monthlyTokens.toFloat();
  float limit = tokenLimit.toFloat();
  if (limit > 0) pct = (used / limit) * 100.0;
  if (pct > 100) pct = 100;

  data.balance       = balance;
  data.monthlyTokens = monthlyTokens;
  data.tokenLimit    = tokenLimit;
  data.monthlyCost   = monthlyCost;
  data.estTokens     = estTokens;
  data.usagePercent  = pct;
  data.valid         = true;

  Serial.printf("Data: bal=%s tok=%s/%s cost=%s\n",
    balance.c_str(), monthlyTokens.c_str(), tokenLimit.c_str(), monthlyCost.c_str());
  return true;
}

// ═══════════════════════════════════════════════════════════════
//  Token 持久化 (EEPROM)
// ═══════════════════════════════════════════════════════════════

void saveToken(const String &token) {
  if ((int)token.length() > TOKEN_MAX) {
    // 超长不截断保存（截断的 token 无效），仅保留在内存中使用
    Serial.printf("Token too long to cache (%d > %d)\n", token.length(), TOKEN_MAX);
    for (int i = 0; i <= TOKEN_MAX; i++) EEPROM.write(TOKEN_ADDR + i, 0);
    EEPROM.commit();
    return;
  }
  for (int i = 0; i <= TOKEN_MAX; i++) {
    EEPROM.write(TOKEN_ADDR + i, i < (int)token.length() ? token[i] : 0);
  }
  // 保存当前 Unix 时间戳（NTP 未同步时值很小，加载时会跳过过期判断）
  uint32_t t = (uint32_t)time(nullptr);
  EEPROM.write(TOKEN_TIME_ADDR + 0, (t >> 24) & 0xFF);
  EEPROM.write(TOKEN_TIME_ADDR + 1, (t >> 16) & 0xFF);
  EEPROM.write(TOKEN_TIME_ADDR + 2, (t >> 8) & 0xFF);
  EEPROM.write(TOKEN_TIME_ADDR + 3, t & 0xFF);
  EEPROM.commit();
}

void clearToken() {
  authToken = "";
  for (int i = 0; i <= TOKEN_MAX; i++) EEPROM.write(TOKEN_ADDR + i, 0);
  EEPROM.commit();
}

String loadToken() {
  String tok;
  tok.reserve(TOKEN_MAX);
  for (int i = 0; i < TOKEN_MAX; i++) {
    char c = EEPROM.read(TOKEN_ADDR + i);
    if (c == 0) break;
    // token 应为可打印 ASCII；否则是未初始化的 flash 垃圾 (0xFF)
    if (c < 0x21 || c > 0x7E) {
      clearToken();
      return "";
    }
    tok += c;
  }
  if (tok.length() == 0) return "";

  uint32_t saved = 0;
  saved |= ((uint32_t)EEPROM.read(TOKEN_TIME_ADDR + 0)) << 24;
  saved |= ((uint32_t)EEPROM.read(TOKEN_TIME_ADDR + 1)) << 16;
  saved |= ((uint32_t)EEPROM.read(TOKEN_TIME_ADDR + 2)) << 8;
  saved |= EEPROM.read(TOKEN_TIME_ADDR + 3);

  // 只有两边都是有效的 Unix 时间戳才做过期判断（跨重启依然正确）；
  // NTP 未同步时先信任 token，失效会走 401 → 重新登录兜底
  uint32_t nowT = (uint32_t)time(nullptr);
  const uint32_t MIN_VALID_EPOCH = 1600000000UL;  // 2020-09
  if (nowT > MIN_VALID_EPOCH && saved > MIN_VALID_EPOCH &&
      nowT - saved > 6UL * 60 * 60) {
    clearToken();
    return "";
  }
  return tok;
}

// ═══════════════════════════════════════════════════════════════
//  工具函数
// ═══════════════════════════════════════════════════════════════

String fmtNumber(const String &num) {
  // 直接操作字符串，不经过 float
  int dot = num.indexOf('.');
  String intPart = (dot >= 0) ? num.substring(0, dot) : num;
  String decPart;

  if (dot >= 0) {
    // 截断到小数点后 2 位（不四舍五入）
    decPart = num.substring(dot + 1);
    if (decPart.length() > 2) decPart = decPart.substring(0, 2);
    else while (decPart.length() < 2) decPart += '0';
  }

  String out;
  int len = intPart.length();
  for (int i = 0; i < len; i++) {
    if (i > 0 && (len - i) % 3 == 0) out += ',';
    out += intPart[i];
  }

  if (decPart.length() > 0) {
    out += '.';
    out += decPart;
  }
  return out;
}

// ═══════════════════════════════════════════════════════════════
//  显示函数
// ═══════════════════════════════════════════════════════════════

void displaySplash(const char* line1, const char* line2) {
  Serial.print("Splash: ");
  Serial.println(line1);
  if (line2) Serial.println(line2);

  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);
    display.setTextColor(GxEPD_BLACK);
    display.setFont(NULL);
    display.setTextSize(2);
    display.setCursor(10, 50);
    display.print(line1);
    if (line2) {
      display.setCursor(10, 80);
      display.print(line2);
    }
  } while (display.nextPage());
}

void displayUsage(const UsageData &data) {
  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);

    int16_t cx = 8;
    int16_t w  = display.width() - 16;

    // ═══ Title — FreeSansBold9pt7b ═══
    display.setTextColor(GxEPD_BLACK);
    display.setTextSize(1);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(cx, 16);
    display.print("Usage");
    display.drawFastHLine(cx, 22, w, GxEPD_BLACK);

    // ═══ 1) BALANCE — 内建字体 textSize(2) RED ═══
    display.setTextSize(1);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(cx, 44);
    display.print("BALANCE");

    display.setTextSize(1);
    display.setFont(NULL);
    display.setTextSize(3);
    display.setTextColor(GxEPD_RED);
    display.setCursor(6, 58);
    display.print(fmtNumber(data.balance));
    display.setTextColor(GxEPD_BLACK);

    display.drawFastHLine(cx, 86, w, GxEPD_BLACK);

    // ═══ 2) USED TOKENS — 内建字体 textSize(2) ═══
    display.setTextSize(1);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(cx, 106);
    display.print("USED TOKENS");

    display.setTextSize(1);
    display.setFont(NULL);
    display.setTextSize(2);
    display.setCursor(cx, 120);
    display.print(fmtNumber(data.monthlyTokens));

    display.drawFastHLine(cx, 140, w, GxEPD_BLACK);

    // ═══ 3) MTH COST — 内建字体 textSize(2) ═══
    display.setTextSize(1);
    display.setFont(&FreeSansBold9pt7b);
    display.setCursor(cx, 160);
    display.print("MTH COST");

    display.setTextSize(1);
    display.setFont(NULL);
    display.setTextSize(2);
    display.setCursor(cx, 174);
    display.print(fmtNumber(data.monthlyCost));

    display.drawFastHLine(cx, 194, w, GxEPD_BLACK);

    // ═══ Update time — 内建字体 textSize(2) ═══
    char ts[30];
    struct tm tinfo;
    if (getLocalTime(&tinfo, 500)) {
      snprintf(ts, sizeof(ts), "%02d:%02d:%02d",
               tinfo.tm_hour, tinfo.tm_min, tinfo.tm_sec);
    } else {
      unsigned long up = (millis() - bootTime) / 1000;
      snprintf(ts, sizeof(ts), "%02d:%02d:%02d",
               (int)(up / 3600), (int)((up % 3600) / 60), (int)(up % 60));
    }
    display.setTextSize(1);
    display.setFont(NULL);
    display.setTextSize(2);
    display.setCursor(6, 214);
    display.print(ts);

    // ═══ Progress bar 分母50元, 余额>50时分母100 ═══
    float costVal = data.monthlyCost.toFloat();
    float balanceVal = data.balance.toFloat();
    float denom = (balanceVal > 50.0) ? 100.0 : 50.0;
    float costPct = costVal / denom * 100.0;
    if (costPct > 100.0) costPct = 100.0;

    int16_t bx = 8;
    int16_t by = 240;
    int16_t bw = w;
    int16_t bh = 12;
    display.drawRect(bx, by, bw, bh, GxEPD_BLACK);
    display.drawRect(bx + 1, by + 1, bw - 2, bh - 2, GxEPD_BLACK);
    int16_t fillW = (int16_t)((bw - 4) * costPct / 100.0);
    if (fillW > 0) {
      display.fillRect(bx + 2, by + 2, fillW, bh - 4, GxEPD_BLACK);
    }

  } while (display.nextPage());

  Serial.println("Display updated");
}
