-- ============================================================
--  智能家居监控终端 —— 数据库初始化脚本（SQLite3）
--
--  执行方式（任选其一）：
--     sqlite3 smarthome.db < schema.sql
--     或 Navicat / DB Browser 打开执行全部语句
--
--  约定：
--    · 表结构唯一来源是本文件，程序里不写 CREATE TABLE
--    · 时间字段一律由程序写入（SQLite 老版本不支持列默认值 datetime(...)）
--    · 密码存 MD5（小写 32 位），绝不存明文
--    · admin/123456  管理员；operator/123456  操作员
-- ============================================================

PRAGMA journal_mode = WAL;

-- ---------- 用户与角色 ----------
CREATE TABLE IF NOT EXISTS t_user (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    account      TEXT    NOT NULL UNIQUE,
    password_md5 TEXT    NOT NULL,
    name         TEXT,
    role_id      INTEGER NOT NULL DEFAULT 1,
    status       INTEGER NOT NULL DEFAULT 1,   -- 1=正常 0=禁用
    create_time  TEXT
);

CREATE TABLE IF NOT EXISTS t_role (
    id   INTEGER PRIMARY KEY,
    code TEXT NOT NULL UNIQUE,    -- admin / operator
    name TEXT NOT NULL
);

-- ---------- 监控通道 ----------
CREATE TABLE IF NOT EXISTS t_monitor_channel (
    id           INTEGER PRIMARY KEY AUTOINCREMENT,
    channel_no   INTEGER NOT NULL,              -- 1~4
    source_type  TEXT    NOT NULL DEFAULT 'local',  -- local / rtsp
    camera_name  TEXT,                          -- local:/dev/video0 或 dshow 名；rtsp:rtsp://...
    video_dir    TEXT,                          -- h264/mp4 存储目录（不写 eMMC）
    image_dir    TEXT,                          -- 抓图目录
    interval_min INTEGER NOT NULL DEFAULT 1,    -- 分片间隔(分钟)
    enable       INTEGER NOT NULL DEFAULT 0     -- 0=关 1=开
);

-- ---------- 传感器/设备注册 ----------
CREATE TABLE IF NOT EXISTS t_device (
    id      INTEGER PRIMARY KEY AUTOINCREMENT,
    name    TEXT,
    type    TEXT,          -- dht11/smoke/fire/pir/rain/sound/ultrasonic/relay/fan/buzzer/sg90/oled/tm1637
    pin     TEXT,          -- 底板网络名（如 GPIO_1）
    channel INTEGER DEFAULT 0,
    unit    TEXT,
    enable  INTEGER DEFAULT 1
);

-- ---------- 传感器采样历史 ----------
CREATE TABLE IF NOT EXISTS t_sensor_data (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    device_id   INTEGER,
    value       TEXT,
    unit        TEXT,
    create_time TEXT
);

-- ---------- 报警 ----------
CREATE TABLE IF NOT EXISTS t_alarm (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    type        TEXT,              -- motion/smoke/fire/pir/rain/sound/distance/device_off
    device_id   INTEGER DEFAULT 0,
    channel_id  INTEGER DEFAULT 0,
    detail      TEXT,
    status      INTEGER DEFAULT 0, -- 0=未处理 1=处理中 2=已处理 3=误报
    handle_by   TEXT,
    handle_time TEXT,
    create_time TEXT
);

-- ---------- 录像记录 ----------
CREATE TABLE IF NOT EXISTS t_record (
    id         INTEGER PRIMARY KEY AUTOINCREMENT,
    channel_no INTEGER,
    path       TEXT,               -- mp4 完整路径
    start_time TEXT,
    end_time   TEXT,
    size       INTEGER DEFAULT 0
);

-- ---------- 联动规则 ----------
CREATE TABLE IF NOT EXISTS t_linkage_rule (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT,
    event_code  TEXT,              -- 事件码 motion/smoke/fire/pir/rain/sound/distance
    event_type  INTEGER DEFAULT 1,
    action      TEXT,              -- 动作码：snapshot/record/popup/buzzer/log/relay/sg90
    param       TEXT,
    channel_id  INTEGER DEFAULT 0,
    time_begin  TEXT DEFAULT '00:00',
    time_end    TEXT DEFAULT '23:59',
    enable      INTEGER DEFAULT 1,
    priority    INTEGER DEFAULT 5
);

-- ---------- 键值配置 ----------
CREATE TABLE IF NOT EXISTS t_setting (
    key   TEXT PRIMARY KEY,
    value TEXT
);

-- ---------- AI 长期记忆 ----------
CREATE TABLE IF NOT EXISTS t_ai_memory (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    k           TEXT,
    v           TEXT,
    update_time TEXT
);

-- ---------- 人脸登录（账号 <-> LBPH 标签） ----------
CREATE TABLE IF NOT EXISTS t_face (
    account TEXT PRIMARY KEY,      -- 对应 t_user.account
    label   INTEGER UNIQUE         -- LBPH 训练标签（样本存 face/dataset/<label>/）
);

-- ---------- 操作日志 ----------
CREATE TABLE IF NOT EXISTS t_log (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    level       TEXT,               -- DEBUG/INFO/WARN/ERROR
    module      TEXT,
    content     TEXT,
    create_time TEXT
);

-- ============================================================
--  种子数据
-- ============================================================

-- 角色
INSERT OR IGNORE INTO t_role(id, code, name) VALUES (1, 'admin',    '管理员');
INSERT OR IGNORE INTO t_role(id, code, name) VALUES (2, 'operator', '操作员');

-- 用户（密码均为 123456 的 MD5：e10adc3949ba59abbe56e057f20f883e）
INSERT OR IGNORE INTO t_user(account, password_md5, name, role_id, status, create_time)
    VALUES ('admin',    'e10adc3949ba59abbe56e057f20f883e', '管理员', 1, 1, datetime('now','localtime'));
INSERT OR IGNORE INTO t_user(account, password_md5, name, role_id, status, create_time)
    VALUES ('operator', 'e10adc3949ba59abbe56e057f20f883e', '操作员', 2, 1, datetime('now','localtime'));

-- 4 路监控通道（默认关闭，等用户配置设备后开启）
INSERT OR IGNORE INTO t_monitor_channel(channel_no, source_type, interval_min, enable)
    VALUES (1, 'local', 1, 0);
INSERT OR IGNORE INTO t_monitor_channel(channel_no, source_type, interval_min, enable)
    VALUES (2, 'local', 1, 0);
INSERT OR IGNORE INTO t_monitor_channel(channel_no, source_type, interval_min, enable)
    VALUES (3, 'local', 1, 0);
INSERT OR IGNORE INTO t_monitor_channel(channel_no, source_type, interval_min, enable)
    VALUES (4, 'local', 1, 0);

-- 默认配置
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('arm.enable',       '0');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('arm.time.begin',   '00:00');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('arm.time.end',     '23:59');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('record.auto',      '1');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('record.slice.minute','1');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('video.dir',        '');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('photo.dir',        '');
-- 报警阈值（伏特）：烟雾/火焰/雨滴，超限判定见 AlarmController::evaluate
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('alarm.smoke.v',    '1.80');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('alarm.flame.v',    '1.50');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('alarm.rain.v',     '1.50');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('alarm.buzzer.enable','1');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('alarm.relay.enable','0');

-- 板端 ↔ PC 端 数据同步（见 core/syncprotocol.h / docs/SYNC.md）
-- 板端用不到这两项（它就是数据源），只在 PC 端生效；
-- 板端下发 SETTINGS 时客户端会跳过 sync.* 前缀，不会互相覆盖。
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('sync.host',        '192.168.14.99');
INSERT OR IGNORE INTO t_setting(key, value) VALUES ('sync.port',        '9500');
