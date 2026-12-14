# utils 目录说明

## 需要手动下载 mqtt.min.js

本目录缺一个 `mqtt.min.js`（第三方库，约 180KB，不在仓库内）。

**版本要求**：`v4.2.1`（EMQX 官方验证：原生微信小程序可用版本为 v4.2.1 / v4.2.0 / v4.1.0 / v2.18.9）。

**下载方式（任选）**：

1. 直接下载（推荐）：
   ```
   https://unpkg.com/mqtt@4.2.1/dist/mqtt.min.js
   ```
   浏览器打开后另存为 `mqtt.min.js`，放到本目录。

2. 或从 EMQX 官方示例仓库 `emqx/MQTT-Client-Examples` 的 `wechat-miniprogram` 目录取。

## 完成后

- 文件结构应为：
  ```
  utils/
  ├── mqtt.min.js      <- 下载的库
  └── mqtt-client.js   <- 封装（已写好）
  ```

- 填 `config/mqtt.js`：EMQX Cloud 的 host / port / username / password / devId。

## 关键提醒（EMQX 官方文档）

- 小程序只能 **wss** 协议，代码里写作 **wxs**。
- 端口默认 **8084**（以控制台概览页为准）。
- 连接路径末尾必须带 **/mqtt**。
- 正式发布需在「微信公众平台 -> 开发设置 -> 服务器域名 -> socket 合法域名」加 `wss://wx.emqxcloud.cn`；开发调试可先勾选「不校验合法域名」。
