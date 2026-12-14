# -*- coding: utf-8 -*-
"""ESP-01S 双向链路验证

下行：本机 MQTT -> EMQX -> ESP-01S -> UART(COM11)   [cmd topic]
上行：本机写 UART -> ESP-01S -> EMQX -> 本机 MQTT   [report topic]

协议以 docs/DESIGN.md §11.2 为准：
  上行 {"t":25.3,"h":60,"smoke":0,"fire":0,"rain":0,"dist":120,"arm":1,"alarm":0}
  下行 {"dev":"relay","val":1}
"""
import sys, time, threading, json, ssl, serial
import paho.mqtt.client as mqtt

HOST, PORT = "a17e8e11.ala.cn-shenzhen.emqxsl.cn", 8883
USER, PASS = "device", "0606"
DEV = "dev001"
TP_CMD  = f"smh/{DEV}/cmd"
TP_RPT  = f"smh/{DEV}/report"
COM, BAUD = "COM11", 115200

got = {"uart": [], "report": [], "mqtt_ok": False}

def on_connect(c, u, f, rc, props=None):
    if rc == 0:
        got["mqtt_ok"] = True
        print("[MQTT] 已连接 EMQX (rc=0)")
        c.subscribe(TP_RPT)
    else:
        print(f"[MQTT] 连接失败 rc={rc}")

def on_message(c, u, msg):
    p = msg.payload.decode("utf-8", "ignore")
    if msg.topic == TP_RPT:
        got["report"].append(p)
        print(f"[REPORT] {p}")

def uart_read(ser, stop):
    buf = b""
    while not stop.is_set():
        try:
            n = ser.in_waiting
            if n:
                buf += ser.read(n)
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    s = line.decode("utf-8", "ignore").strip()
                    if s:
                        got["uart"].append(s)
                        if not s.startswith("#"):
                            print(f"[UART ] {s}")
            else:
                time.sleep(0.03)
        except Exception as e:
            print(f"[UART-ERR] {e}")
            break

def main():
    try:
        ser = serial.Serial(COM, BAUD, timeout=0.5)
        print(f"[COM ] 已打开 {COM} @ {BAUD}")
    except Exception as e:
        print(f"[COM ] 打开失败: {e}")
        sys.exit(1)

    cid = f"pc_verify_{int(time.time())}"
    cli = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid)
    cli.username_pw_set(USER, PASS)
    cli.tls_set(cert_reqs=ssl.CERT_NONE)
    cli.tls_insecure_set(True)
    cli.on_connect, cli.on_message = on_connect, on_message
    try:
        cli.connect(HOST, PORT, 30)
    except Exception as e:
        print(f"[MQTT] 无法连接: {e}")
        ser.close(); sys.exit(1)
    cli.loop_start()
    time.sleep(2)

    stop = threading.Event()
    th = threading.Thread(target=uart_read, args=(ser, stop), daemon=True)
    th.start()

    # ---------- 阶段 1：下行 cmd ----------
    print("\n--- 阶段1 下行：小程序 -> 开发板 ---")
    downs = [
        {"dev": "relay",  "val": 1}, {"dev": "relay",  "val": 0},
        {"dev": "fan",    "val": 1}, {"dev": "fan",    "val": 0},
        {"dev": "buzzer", "val": 1}, {"dev": "buzzer", "val": 0},
    ]
    for d in downs:
        body = json.dumps(d, separators=(",", ":"))
        cli.publish(TP_CMD, body)
        print(f"[PUB ] {TP_CMD}  {body}")
        time.sleep(1.2)

    # ---------- 阶段 2：上行 report ----------
    print("\n--- 阶段2 上行：开发板 -> 小程序 ---")
    ups = [
        '{"t":26.5,"h":58,"smoke":0,"fire":0,"rain":0,"dist":130,"arm":1,"alarm":0}',
        '{"t":27.1,"h":57,"smoke":1,"fire":0,"rain":1,"dist":45,"arm":1,"alarm":1}',
    ]
    for u in ups:
        ser.write((u + "\n").encode())
        ser.flush()
        print(f"[WRT ] 写入串口  {u}")
        time.sleep(2.0)

    time.sleep(1.5)
    stop.set(); th.join(1.0)
    cli.loop_stop(); cli.disconnect(); ser.close()

    # ---------- 判定 ----------
    echo = [l for l in got["uart"] if '"dev"' in l]
    hb   = [l for l in got["uart"] if l.startswith("#HB")]

    print("\n" + "=" * 60)
    print("验 证 结 果")
    print("=" * 60)
    print(f"MQTT 连接            : {'成功' if got['mqtt_ok'] else '失败'}")
    print(f"串口行数             : {len(got['uart'])}（心跳 {len(hb)}）")
    print()
    print(f"[下行] 发送 {len(downs)} 条，串口回显 {len(echo)} 条   {'PASS' if len(echo) >= len(downs) else 'FAIL'}")
    for l in echo[:6]:
        print(f"        {l}")
    print()
    print(f"[上行] 写入 {len(ups)} 条，report 收到 {len(got['report'])} 条   {'PASS' if len(got['report']) >= len(ups) else 'FAIL'}")
    for l in got["report"][:4]:
        print(f"        {l}")

    ok = len(echo) >= len(downs) and len(got["report"]) >= len(ups)
    print()
    if ok:
        print(">>> 双向链路全部打通 <<<")
        print("    下行：小程序 -> EMQX -> ESP-01S -> 开发板 UART")
        print("    上行：开发板 UART -> ESP-01S -> EMQX -> 小程序")
    elif not echo and not hb:
        print(">>> 串口无输出：ESP 没运行（GPIO0 还接 GND / 没上电 / 供电不足）")
    else:
        print(">>> 部分通过，按上面 FAIL 的那一侧排查")
    sys.exit(0 if ok else 2)

if __name__ == "__main__":
    main()
