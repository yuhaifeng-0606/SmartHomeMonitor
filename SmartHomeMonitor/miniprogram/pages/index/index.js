// pages/index/index.js —— 控制台：数据看板 + 设备控制 + 报警记录
const mqttClient = require('../../utils/mqtt-client.js');
const mqttCfg = require('../../config/mqtt.js');

Page({
  data: {
    status: 'offline',
    connected: false,
    devId: mqttCfg.devId,

    // 传感器数据（来自 report topic）
    temp: '--', humi: '--', smoke: 0, fire: 0, rain: 0, dist: '--',
    arm: 0, alarm: 0,

    // 执行器本地镜像（0 关 / 1 开）
    //  led = LED 模块（CN3p26），不再借用继电器
    led: 0, fan: 0, buzzer: 0, servo: 0,

    // 报警记录（板端推送 alarm_list）
    alarms: [],

    // 报警阈值（与板端同一份配置，report 里带 thS/thF/thR）
    thS: 0.6, thF: 1.5, thR: 1.5,
    editingTh: false     // 正在改阈值时不接受 report 覆盖（否则每秒被打断）
  },

  getCfg() {
    const saved = wx.getStorageSync('mqttCfg');
    return saved || mqttCfg;
  },

  onLoad() {
    mqttClient.onStatus((s) => {
      this.setData({ status: s, connected: s === 'online' });
    });
    mqttClient.onReport((data) => this.handleReport(data));

    const cfg = this.getCfg();
    if (cfg.username && cfg.username !== 'YOUR_USERNAME') {
      mqttClient.connect(cfg);
    } else {
      wx.showToast({ title: '请先到「设置」填连接参数', icon: 'none', duration: 2000 });
    }
  },

  onShow() {
    // 切回来先按真实状态刷新一次（页面可能一直停留在"离线"）
    this.setData({ connected: mqttClient.getStatus() === 'online' });
    const cfg = this.getCfg();
    if (cfg.username && cfg.username !== 'YOUR_USERNAME' && mqttClient.getStatus() === 'offline') {
      mqttClient.connect(cfg);
    }
    // 每次回到控制台刷新一次报警记录
    if (mqttClient.getStatus() === 'online') this.loadAlarms();
  },

  handleReport(data) {
    // 板端回的报警列表 / 删除结果（混在 report topic 里）
    if (data.ev === 'alarm_list') {
      this.setData({ alarms: data.rows || [] });
      return;
    }
    if (data.ev === 'alarm_del') {
      if (data.ok) wx.showToast({ title: '已删除', icon: 'success', duration: 1000 });
      return;
    }

    const d = {
      temp: data.t != null ? data.t : '--',
      humi: data.h != null ? data.h : '--',
      smoke: data.smoke || 0,
      fire: data.fire || 0,
      rain: data.rain || 0,
      dist: data.dist != null ? data.dist : '--',
      arm: data.arm || 0,
      alarm: data.alarm || 0
    };
    // 执行器真实状态（含触摸屏/红外操作的），以板端为准
    if (data.led != null) d.led = data.led;
    if (data.fan != null) d.fan = data.fan;
    if (data.buzzer != null) d.buzzer = data.buzzer;
    if (data.servo != null) d.servo = data.servo > 0 ? 1 : 0;   // 0°/90° → 关/开
    // 阈值跟着板端走（板端/PC 保存后这里自动刷新，不用手动点）
    // ★ 正在输入时不覆盖，否则 report 每秒一帧会把输入框重置
    if (!this.data.editingTh) {
      if (data.thS != null && data.thS !== this.data.thS) d.thS = data.thS;
      if (data.thF != null && data.thF !== this.data.thF) d.thF = data.thF;
      if (data.thR != null && data.thR !== this.data.thR) d.thR = data.thR;
    }

    this.setData(d);
    if (data.alarm) {
      wx.vibrateShort({ type: 'medium' });
    }
  },

  // 控制设备：dev 对应 cmd topic 的 dev 字段，key 对应本地状态
  toggle(e) {
    const dev = e.currentTarget.dataset.dev;
    const key = e.currentTarget.dataset.key;
    const val = this.data[key] ? 0 : 1;
    this.setData({ [key]: val });
    mqttClient.publishCmd(dev, val);
  },

  // 拉取报警记录（板端会回 alarm_list）
  loadAlarms() {
    mqttClient.publishObj({ req: 'alarm_list' });
  },

  // 阈值输入：只记在实例上，不 setData（避免光标被重置导致"改不动"）
  onThreshInput(e) {
    const k = e.currentTarget.dataset.k;
    this['_th_' + k] = e.detail.value;
  },

  onThreshFocus() { this.setData({ editingTh: true }); },
  onThreshBlur()  { this.setData({ editingTh: false }); },

  // 保存阈值 → cfg topic → ESP 透传 → 板端 DataSource::setThresholds
  saveThresholds() {
    const s = parseFloat(this['_th_thS'] != null ? this['_th_thS'] : this.data.thS);
    const f = parseFloat(this['_th_thF'] != null ? this['_th_thF'] : this.data.thF);
    const r = parseFloat(this['_th_thR'] != null ? this['_th_thR'] : this.data.thR);
    if (isNaN(s) || isNaN(f) || isNaN(r)) {
      wx.showToast({ title: '阈值必须是数字', icon: 'none' });
      return;
    }
    mqttClient.publishCfg({ threshold: { smoke: s, flame: f, rain: r } });
    this.setData({ thS: s, thF: f, thR: r, editingTh: false });
    wx.showToast({ title: '已下发到板端', icon: 'success', duration: 1200 });
  },

  // 删除单条报警记录
  delAlarm(e) {
    const id = e.currentTarget.dataset.id;
    wx.showModal({
      title: '删除报警记录',
      content: '确认删除这一条？',
      success: (r) => {
        if (r.confirm) mqttClient.publishObj({ req: 'alarm_del', id: id });
      }
    });
  },

  goSettings() {
    wx.switchTab({ url: '/pages/settings/settings' });
  }
});
