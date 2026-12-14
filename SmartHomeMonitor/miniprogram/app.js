// app.js —— 全局逻辑：持有 MQTT 客户端单例，供各页面共享
const mqttClient = require('./utils/mqtt-client.js');

App({
  globalData: {
    mqttClient: mqttClient,
    // 设备 ID：与开发板侧烧录写入的一致，用于拼 topic
    devId: 'dev001'
  },
  onLaunch() {
    // 启动时若已配置连接参数，可自动连接
    // 首次使用请先到「设置」页填 EMQX Cloud 参数
  }
});
