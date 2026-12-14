// utils/mqtt-client.js —— MQTT 客户端封装（依赖 mqtt.min.js v4.2.1）
//
// ★ 回调必须是**多播**：控制台和环境检测页都订阅 report，单回调会被
//   后加载的页面覆盖，表现是"切到环境页再回来，控制台数据不更新了"。
const mqtt = require('./mqtt.min.js');

let client = null;
let _status = 'offline';        // online / offline / connecting
let _reportHandlers = [];       // [(dataObj) => void]
let _statusHandlers = [];       // [(status) => void]
let _cfg = null;

function buildUrl(cfg) {
  return cfg.protocol + '://' + cfg.host + ':' + cfg.port + cfg.path;
}

function topic(cfg, tpl) {
  return tpl.replace('{devId}', cfg.devId);
}

function connect(cfg) {
  // 已连同一个部署就不重复建连接（两个页面 onLoad 都会调一次）
  if (client && _cfg && _cfg.host === cfg.host && _cfg.devId === cfg.devId) {
    setStatus(_status);        // 顺手把当前状态再广播一次，页面能立刻同步
    return;
  }
  if (client) { try { client.end(true); } catch (e) {} client = null; }

  _cfg = cfg;
  setStatus('connecting');

  const url = buildUrl(cfg);
  const options = {
    username: cfg.username,
    password: cfg.password,
    clientId: cfg.clientIdPrefix + '_' + Math.random().toString(16).slice(2, 8),
    reconnectPeriod: 3000,
    connectTimeout: 30 * 1000,
    clean: true
  };

  try {
    client = mqtt.connect(url, options);
  } catch (e) {
    console.error('[mqtt] connect error:', e);
    setStatus('offline');
    return;
  }

  client.on('connect', () => {
    setStatus('online');
    client.subscribe(topic(cfg, cfg.topicReport), { qos: 0 }, (err) => {
      if (err) console.error('[mqtt] subscribe fail:', err);
    });
  });

  client.on('reconnect', () => setStatus('connecting'));
  client.on('close', () => setStatus('offline'));
  client.on('error', (e) => { console.error('[mqtt] error:', e); });

  client.on('message', (tp, payload) => {
    let data;
    try {
      data = JSON.parse(payload.toString());
    } catch (e) {
      console.warn('[mqtt] 非 JSON 消息:', tp);
      return;
    }
    _reportHandlers.forEach((h) => { try { h(data); } catch (e) {} });
  });
}

function publishCmd(dev, val) {
  if (!client || !_cfg) return false;
  client.publish(topic(_cfg, _cfg.topicCmd), JSON.stringify({ dev, val }));
  return true;
}

// 发任意 JSON 到 cmd topic（报警记录查询/删除等非 dev/val 指令）
function publishObj(obj) {
  if (!client || !_cfg) return false;
  client.publish(topic(_cfg, _cfg.topicCmd), JSON.stringify(obj));
  return true;
}

function publishCfg(cfgObj) {
  if (!client || !_cfg) return false;
  client.publish(topic(_cfg, _cfg.topicCfg), JSON.stringify(cfgObj));
  return true;
}

function disconnect() {
  if (client) { try { client.end(true); } catch (e) {} client = null; }
  setStatus('offline');
}

// ---- 订阅（多播，可多个页面同时收）----
function onReport(handler) {
  if (typeof handler === 'function' && _reportHandlers.indexOf(handler) < 0)
    _reportHandlers.push(handler);
}
function offReport(handler) {
  const i = _reportHandlers.indexOf(handler);
  if (i >= 0) _reportHandlers.splice(i, 1);
}
function onStatus(handler) {
  if (typeof handler === 'function' && _statusHandlers.indexOf(handler) < 0)
    _statusHandlers.push(handler);
}
function offStatus(handler) {
  const i = _statusHandlers.indexOf(handler);
  if (i >= 0) _statusHandlers.splice(i, 1);
}
function getStatus() { return _status; }

function setStatus(s) {
  _status = s;
  _statusHandlers.forEach((h) => { try { h(s); } catch (e) {} });
}

module.exports = {
  connect, disconnect,
  publishCmd, publishObj, publishCfg,
  onReport, offReport, onStatus, offStatus,
  getStatus
};
