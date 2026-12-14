// pages/env/env.js —— 环境检测：11 项实时数据（全部来自板端 report）
const mqttClient = require('../../utils/mqtt-client.js');
const mqttCfg = require('../../config/mqtt.js');

Page({
  data: {
    connected: false,
    // 环境传感
    temp: '--', humi: '--',
    smoke: 0, fire: 0, pir: 0, rain: 0, light: 0, dist: '--',
    // 设备状态
    led: 0, fan: 0, buzzer: 0, relay: 0, servo: 0,
    relay1: 0, relay2: 0
  },

  getCfg() {
    const saved = wx.getStorageSync('mqttCfg');
    return saved || mqttCfg;
  },

  onLoad() {
    mqttClient.onStatus((s) => this.setData({ connected: s === 'online' }));
    mqttClient.onReport((d) => this.handleReport(d));
    this.ensureConnect();
  },

  onShow() {
    // ★ 从别的页面切回来时，连接可能早就建立了（onLoad 之后没有新的
    //   setStatus 事件），这里必须主动读一次当前状态，否则一直显示"离线"。
    this.setData({ connected: mqttClient.getStatus() === 'online' });
    this.ensureConnect();
  },

  ensureConnect() {
    const cfg = this.getCfg();
    if (cfg.username && cfg.username !== 'YOUR_USERNAME' && mqttClient.getStatus() === 'offline') {
      mqttClient.connect(cfg);
    }
  },

  handleReport(d) {
    if (d.ev) return;   // 忽略 alarm_list 等查询回包

    this.setData({
      temp:  d.t != null ? d.t : '--',
      humi:  d.h != null ? d.h : '--',
      smoke: d.smoke || 0,
      fire:  d.fire || 0,
      pir:   d.pir || 0,
      rain:  d.rain || 0,
      light: d.light || 0,
      dist:  d.dist != null ? d.dist : '--',
      led:    d.led || 0,
      fan:    d.fan || 0,
      buzzer: d.buzzer || 0,
      relay:  d.relay || 0,
      relay1: d.relay1 || 0,
      relay2: d.relay2 || 0,
      servo:  d.servo != null ? d.servo : 0
    });
  },

  // 继电器 T1/T2：环境页里也能直接点按控制
  toggle(e) {
    const dev = e.currentTarget.dataset.dev;
    const key = e.currentTarget.dataset.key;
    const val = this.data[key] ? 0 : 1;
    this.setData({ [key]: val });
    mqttClient.publishCmd(dev, val);
  }
});
