// esp01s_mqtt_bridge.ino —— ESP-01S 智能家居 MQTT 桥接固件
// 链路：微信小程序 <-WSS-> EMQX Cloud <-MQTT-> ESP-01S <-UART-> 开发板(i.MX6ULL)
// 职责：
//   1) STA 连 WiFi
//   2) 连 EMQX Cloud，订阅 cmd/cfg topic
//   3) 收到小程序指令 → UART 透传给开发板
//   4) 收到开发板传感器 JSON → publish 到 report topic
//
// 烧录：Arduino IDE 选「Generic ESP8266 Module」，波特率 115200，
//       通过 USB-TTL(CH340) 接 ESP-01S（RX->TX, TX->RX, CH_PD/EN 拉高, GPIO0 拉低进烧录）

#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>

// ============ 1. WiFi（改成你的热点/路由器） ============
const char* WIFI_SSID = "犇骉";
const char* WIFI_PASS = "yhf88888";

// ============ 2. EMQX Cloud（部署 a17e8e11） ============
// MQTT host 用部署的 MQTT 地址（与小程序 WSS 同域名，端口不同）
const char* MQTT_HOST = "a17e8e11.ala.cn-shenzhen.emqxsl.cn";
const int   MQTT_PORT = 8883;                 // EMQX Cloud Serverless 只开 8883(TLS)/8084(WSS)，1883 是关闭的
const char* MQTT_USER = "device";
const char* MQTT_PASS = "0606";
const char* DEV_ID    = "dev001";

// ============ 3. Topic（与小程序端 config/mqtt.js 一致） ============
String TP_REPORT = "smh/" + String(DEV_ID) + "/report";  // 上行：设备 -> 小程序
String TP_CMD    = "smh/" + String(DEV_ID) + "/cmd";     // 下行：小程序 -> 设备（控制）
String TP_CFG    = "smh/" + String(DEV_ID) + "/cfg";     // 下行：小程序 -> 设备（配置）

WiFiClientSecure espClient;
PubSubClient mqtt(espClient);

// ---- 连 WiFi ----
void wifiConnect() {
  WiFi.mode(WIFI_STA);
  // CH340 的 3.3V LDO 只有 ~100mA，带不动 ESP 满功率发射（峰值 400mA 会掉压断 USB）
  // 降到 8.5dBm 峰值电流大幅下降，室内十几米够用
  WiFi.setOutputPower(8.5);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    // 30 秒连不上就重启，避免静默死等（Serial 被开发板占用，无法打印诊断）
    if (millis() - t0 > 30000UL) ESP.restart();
  }
  // '#' 开头是诊断行，开发板端解析时直接丢弃
  Serial.print(F("#WIFI OK ip="));
  Serial.print(WiFi.localIP());
  Serial.print(F(" rssi="));
  Serial.println(WiFi.RSSI());
}

// ---- 收到小程序指令 → 透传给开发板 ----
void mqttCallback(char* topic, byte* payload, unsigned int len) {
  String msg;
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
  Serial.println(msg);          // 发给开发板 UART（开发板解析执行）
}

// ---- 断线重连 + 订阅 ----
void mqttReconnect() {
  int retry = 0;
  while (!mqtt.connected()) {
    if (mqtt.connect(DEV_ID, MQTT_USER, MQTT_PASS)) {
      mqtt.subscribe(TP_CMD.c_str());
      mqtt.subscribe(TP_CFG.c_str());
      retry = 0;
      Serial.println(F("#MQTT OK"));   // 诊断行
    } else {
      delay(3000);
      // 连续 20 次（约 1 分钟）连不上 → 重启，防止卡死在这里
      if (++retry > 20) ESP.restart();
    }
  }
}

void setup() {
  Serial.begin(115200);          // 与开发板 UART 通信
  wifiConnect();
  // TLS：跳过证书校验（省 RAM，ESP-01S 只有 80KB 可用堆）
  // 缓冲区必须缩小，默认 16KB rx 会直接 OOM 重启
  espClient.setInsecure();
  espClient.setBufferSizes(1024, 512);
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setCallback(mqttCallback);
  mqtt.setBufferSize(512);       // 默认 256 字节，传感器 JSON 长了会被截断
  mqtt.setKeepAlive(60);
}

// ---- 周期性诊断心跳（'#' 开头，开发板端丢弃）----
void heartbeat() {
  static unsigned long last = 0;
  unsigned long now = millis();
  if (now - last < 5000UL) return;
  last = now;
  Serial.print(F("#HB up="));
  Serial.print(now / 1000);
  Serial.print(F("s w="));          // w: 0=WL_IDLE 3=CONNECTED 6=DISCONNECTED
  Serial.print((int)WiFi.status());
  Serial.print(F(" m="));           // m: MQTT 是否连接
  Serial.print(mqtt.connected() ? 1 : 0);
  Serial.print(F(" rssi="));
  Serial.print(WiFi.RSSI());
  Serial.print(F(" heap="));
  Serial.println(ESP.getFreeHeap());
}

void loop() {
  if (!mqtt.connected()) mqttReconnect();
  mqtt.loop();
  heartbeat();

  // 开发板发来的传感器 JSON（一行一条）→ publish 到 report
  if (Serial.available()) {
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() > 0 && !line.startsWith("#")) {
      mqtt.publish(TP_REPORT.c_str(), line.c_str());
    }
  }
}
