// pages/settings/settings.js —— 连接配置
const mqttClient = require('../../utils/mqtt-client.js');
const mqttCfg = require('../../config/mqtt.js');

Page({
  data: {
    host: '', port: '', username: '', password: '', devId: '',
    status: 'offline'
  },

  onLoad() {
    const saved = wx.getStorageSync('mqttCfg');
    const c = saved || mqttCfg;
    this.setData({
      host: c.host || '',
      port: c.port || '',
      username: c.username || '',
      password: c.password || '',
      devId: c.devId || ''
    });
    mqttClient.onStatus((s) => this.setData({ status: s }));
    if (mqttClient.getStatus() !== 'offline') this.setData({ status: mqttClient.getStatus() });
  },

  onInput(e) {
    const key = e.currentTarget.dataset.key;
    this.setData({ [key]: e.detail.value });
  },

  saveAndConnect() {
    const cfg = {
      protocol: 'wxs',
      host: this.data.host,
      port: Number(this.data.port) || 8084,
      path: '/mqtt',
      username: this.data.username,
      password: this.data.password,
      devId: this.data.devId,
      topicReport: 'smh/{devId}/report',
      topicCmd: 'smh/{devId}/cmd',
      topicCfg: 'smh/{devId}/cfg',
      clientIdPrefix: 'wxminiprogram'
    };
    wx.setStorageSync('mqttCfg', cfg);
    mqttClient.connect(cfg);
    wx.showToast({ title: '已发起连接', icon: 'none' });
  },

  disconnect() {
    mqttClient.disconnect();
    wx.showToast({ title: '已断开', icon: 'none' });
  }
});
