// config/mqtt.js —— MQTT 连接参数（EMQX Cloud）
// 请到 EMQX Cloud 部署「概览」页查看：连接地址 / 端口 / 认证信息
// 并在【访问控制 -> 认证】里创建用户名密码后填入。
module.exports = {
  // 协议：小程序只能 wss，写作 wxs（微信小程序规范）
  protocol: 'wxs',

  // EMQX Cloud 部署 a17e8e11 的微信小程序 WSS 地址（以「客户端连接指引」为准）
  host: 'a17e8e11.ala.cn-shenzhen.emqxsl.cn',

  // 端口：WSS 8084
  port: 8084,

  // 连接路径：EMQX Cloud 固定 /mqtt，不要漏
  path: '/mqtt',

  // 认证（EMQX Cloud 部署 a17e8e11 的「访问控制 -> 认证」里创建）
  // 三个用户 yhf / device / app，密码均为 0606
  // 小程序端用 app；设备端（ESP-01S）用 device
  username: 'app',
  password: '0606',

  // 设备 ID：与开发板烧录写入的一致
  devId: 'dev001',

  // Topic（自动拼 devId）
  topicReport: 'smh/{devId}/report',  // 设备 -> 小程序（传感器数据）
  topicCmd: 'smh/{devId}/cmd',        // 小程序 -> 设备（控制指令）
  topicCfg: 'smh/{devId}/cfg',        // 小程序 -> 设备（配置升级）

  // 客户端 ID 前缀（同用户名多端可区分）
  clientIdPrefix: 'wxminiprogram'
};
