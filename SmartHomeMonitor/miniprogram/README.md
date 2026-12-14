# 微信小程序远程控制端（miniprogram）

> 智能家居监控终端的手机远程控制小程序：数据看板 + 设备控制 + MQTT 实时通信。
> 技术栈：原生微信小程序 + mqtt.js v4.2.1（MQTT over WebSocket）+ EMQX Cloud。

---

## 一、目录结构

```text
miniprogram/
├── project.config.json   # 微信开发者工具项目配置（appid 需替换）
├── app.json              # 页面路由 + tabBar（控制台 / 设置）
├── app.js                # 全局：持有 MQTT 客户端单例
├── app.wxss              # 全局样式：暗色 + 蓝色 + 玻璃拟态卡片
├── sitemap.json
├── config/mqtt.js        # MQTT 连接参数（host/port/username/password/devId）
├── utils/
│   ├── mqtt.min.js       # ★ 需手动下载（v4.2.1），见 utils/README.md
│   ├── mqtt-client.js    # MQTT 封装（连接/订阅/发布/状态/消息回调）
│   └── README.md
└── pages/
    ├── index/            # 控制台：数据卡片 + 安防 + 设备控制
    └── settings/         # 设置：EMQX Cloud 连接参数
```

## 二、快速上手

1. **下载 mqtt.min.js**：浏览器打开
   `https://unpkg.com/mqtt@4.2.1/dist/mqtt.min.js`，另存到 `utils/mqtt.min.js`。

2. **导入项目**：微信开发者工具「导入」本目录，`appid` 改成你自己的（或先用测试号）。

3. **填连接参数**：进「设置」页，填 EMQX Cloud 的 host / port / username / password / devId。
   - host：`a17e8e11.ala.cn-shenzhen.emqxsl.cn`（本项目部署专属域名；以 EMQX Cloud 控制台「概览」页为准）
   - port：`8084`（WSS，以控制台「概览」页为准）
   - username/password：在 EMQX Cloud 部署「访问控制 -> 认证」里创建
   - devId：与开发板烧录写入的一致

4. **连接**：点「保存并连接」，回到「控制台」看到数据即可。

## 三、Topic 约定（与开发板侧一致）

```text
smh/{devId}/report   设备 → 小程序：{"t":25.3,"h":60,"smoke":0,"fire":0,"rain":0,"dist":120,"arm":1,"alarm":0}
smh/{devId}/cmd      小程序 → 设备：{"dev":"relay","val":1}（relay/fan/buzzer/arm/record/servo）
smh/{devId}/cfg      小程序 → 设备：配置升级（阈值/布防时段）
```

## 四、开发调试 vs 正式发布

| 阶段 | 域名校验 | 说明 |
|---|---|---|
| 开发调试 | 关（勾选「不校验合法域名」） | 微信开发者工具详情 -> 本地设置 |
| 正式发布 | 开 | 需在「公众平台 -> 服务器域名 -> socket 合法域名」加 `wss://a17e8e11.ala.cn-shenzhen.emqxsl.cn`（本项目部署专属域名；若绑定 EMQX 官方小程序域名则填 `wss://wx.emqxcloud.cn`） |

## 五、关键提醒（EMQX 官方文档）

- 小程序只能 **wss**，代码里写作 **wxs**（本项目 `wxs://a17e8e11.ala.cn-shenzhen.emqxsl.cn:8084/mqtt`；官方示例域名 `wx.emqxcloud.cn` 未绑定）。
- 连接路径末尾必须带 **/mqtt**。
- 安卓真机需 TLS/443 端口（微信小程序历史 BUG），正式发布注意。
