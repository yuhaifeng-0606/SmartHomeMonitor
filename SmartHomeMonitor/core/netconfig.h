#ifndef NETCONFIG_H
#define NETCONFIG_H

// ============================================================
//  NetConfig —— 网络配置（板端地址 / 端口）的唯一出口
//
//  ★ 为什么要有这个文件：
//     原来 sync.host / sync.port 的默认值散在 5 个地方硬编码
//     （DataSource 2 处、main.cpp 种子、设置页 2 处）。换一次局域网
//     就要改代码重编译，答辩现场换个路由器就废了。
//
//  ★ 取值的三级优先（后面的只是兜底，不会覆盖前面的）：
//       1) t_setting 表       —— 界面「系统设置 → 数据同步」改的值
//       2) config/network.ini  —— 直接编辑文件，适合批量部署/答辩前改
//       3) 内置默认             —— 上面都没有时用
//     写的时候两边一起写（见 save()），避免"界面改了、ini 没改，
//     重装后又回到旧地址"这种自相矛盾。
//
//  ★ 局域网变了怎么办（三层防护）：
//       ① 板端地址填 auto      → 启动时 UDP 广播找板子，DHCP 换 IP 也不怕
//       ② 手填 IP 连不上        → RemoteClient 每 3 次重连试一次广播发现，
//                                 发现到新 IP 自动切过去
//       ③ 全都发现不到          → 用 fallbackHost 兜底，同时在日志里写清
//                                 是"配置地址"还是"广播发现"来的
//
//  ★ 端口怎么改（用户问的那句"改端口 = 板端改监听并重启 + 客户端填新端口"）：
//       板端：改 ini 的 listenPort → systemctl restart smarthomemonitor
//       PC  ：改 ini 的 port（或界面里填）→ 立即连接，不用重启
//       两个值必须一致；不一致时的现象是 PC 一直"连不上"，日志里能看到
//       板端在监听 A 端口、PC 在连 B 端口。
// ============================================================

#include <QString>
#include <QtGlobal>

namespace NetConfig {

// 一次解析的结果（给界面/日志显示"这个地址是哪来的"）
struct Endpoint
{
    QString host;
    quint16 port = 0;
    QString source;         // "配置" / "广播发现" / "默认（未发现）"
    bool    autoHost = false;// 配置里填的是 auto
};

// ---- 文件位置与初始化 ----
QString iniPath();          // <exe目录>/config/network.ini
void    ensureIni();        // 不存在就写一份带注释的模板（幂等）

// ---- 读（优先级：t_setting > ini > 内置默认）----
QString  host();            // 可能是 "auto"
quint16  port();            // PC 端要连的端口
quint16  listenPort();      // 板端监听端口
bool     autoDiscover();    // 允许广播发现
QString  fallbackHost();    // auto 模式发现失败时的兜底地址

// ---- 写（t_setting 与 ini 同时写）----
void save(const QString& host, quint16 port);

// ---- 局域网广播发现 ----
//  PC 端向所有网卡的广播地址发 "SMARTHOME_DISCOVER/1"，
//  板端 SyncServer 的 UDP 监听收到就单播回 {"ev":"hello",...}。
//  成功返回 true 并填 ep->host/port；超时返回 false（ep 不被改动）。
bool discover(Endpoint* ep, int timeoutMs = 1200, QString* err = nullptr);

// ---- 统一入口：算出"这次到底连哪" ----
Endpoint resolve(int timeoutMs = 1200);

// ---- 本机对外 IP（给 OLED / 界面显示用）----
//  preferSameAs 传入对端地址时，优先返回与它同网段的网卡地址
QString localIp(const QString& preferSameAs = QString());

} // namespace NetConfig

#endif // NETCONFIG_H
