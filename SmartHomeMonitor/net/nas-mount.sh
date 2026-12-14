#!/bin/sh
# ============================================================
#  nas-mount.sh —— 板子挂载 PC 的共享目录到 /mnt/nas（DESIGN §3.6）
#
#  ★ 方向必须记牢（不要写反）：
#       PC（Windows）把 D:\Graduation_project\SmartHomeData 共享出去
#       板子挂过来 → /mnt/nas
#       采集线程直接 avio_open("/mnt/nas/record/ch1_xxx.mkv")
#       → 文件其实一直写在 PC 的盘上，PC 本地双击就能播，一次都不落 eMMC
#
#    反过来（板上起 Samba/NFS 让 PC 来挂）是错的：录像先落 eMMC 再被拉走
#    = 每段视频写两次闪存；smbd 还会跟采集抢 528MHz 的 CPU。
#
#  ★ 协议为什么是 NFS 而不是 CIFS：
#       这块板子的内核 4.19.35-imx6 里 **没有编进 cifs 模块**
#       （/lib/modules/4.19.35-imx6/kernel/fs 下只有 binfmt_misc/btrfs/fat/isofs/nfs/nls/overlayfs/udf），
#       装 cifs-utils 也没用，mount -t cifs 会报 "unknown filesystem type"。
#       nfs 客户端是内置的（nfs-common 已装，/sbin/mount.nfs 在），所以走 NFSv3。
#       PC 端用 WinNFSd（单文件用户态 NFS 服务端，见 tools/nfs/start-nfs.bat），
#       不装驱动、不动系统服务，导出别名就是下面 pcShare 对应的 /nas。
#
#  ★ PC 地址从哪儿来（三级，改 DHCP 也不用改配置）：
#       1) 环境变量 PC_IP_HINT   —— 主程序 SyncServer 在客户端接入时传进来
#       2) /run/smarthome/pc.ip  —— 主程序写入的"最近连上来的 PC"
#       3) config/network.ini    —— [storage] pcHost（手填/答辩固定 IP）
#
#  用法：
#       nas-mount.sh              正常挂载（开机由 systemd 调）
#       nas-mount.sh --quiet      只写 syslog，不打印（自动重试时用）
#       nas-mount.sh --test       诊断：打印解析到的地址、挂载结果、写入测速
#       nas-mount.sh --umount     卸载（换 PC / 重新挂之前用）
# ============================================================

APP_DIR=$(cd "$(dirname "$0")/.." 2>/dev/null && pwd)
INI="$APP_DIR/config/network.ini"
[ -f "$INI" ] || INI="/root/SmartHomeMonitor/bin/config/network.ini"

QUIET=0
TEST=0
UMOUNT=0
for a in "$@"; do
    case "$a" in
        --quiet)  QUIET=1 ;;
        --test)   TEST=1  ;;
        --umount) UMOUNT=1 ;;
    esac
done

log() {
    logger -t smarthome-nas "$*" 2>/dev/null
    [ "$QUIET" = "1" ] || echo "[nas] $*"
}

# ---------- ini 取值（没有就用默认）----------
ini_get() {
    [ -f "$INI" ] || { echo "$2"; return; }
    v=$(sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$INI" | head -1 | tr -d '\r')
    [ -n "$v" ] && echo "$v" || echo "$2"
}

NAS_ROOT=$(ini_get nasRoot  /mnt/nas)
PC_SHARE=$(ini_get pcShare  /nas)
PC_HOST_CFG=$(ini_get pcHost 192.168.14.51)
FORCE=$(ini_get force none)

# ---------- 卸载 ----------
if [ "$UMOUNT" = "1" ]; then
    mountpoint -q "$NAS_ROOT" && umount "$NAS_ROOT" && log "已卸载 $NAS_ROOT" || log "本来就没挂载"
    exit 0
fi

# ---------- 已经挂了就退出 ----------
if mountpoint -q "$NAS_ROOT"; then
    cur=$(awk -v p="$NAS_ROOT" '$2==p {print $1" ("$3")"}' /proc/mounts)
    [ "$TEST" = "1" ] && log "已在挂载状态：$cur"
    exit 0
fi

# force=local 表示演示时故意不挂（走本机），听配置的
if [ "$FORCE" = "local" ]; then
    log "配置 force=local，跳过挂载"
    exit 0
fi

# ---------- 解析 PC 地址 ----------
PC_IP=""
[ -n "$PC_IP_HINT" ] && PC_IP="$PC_IP_HINT"
if [ -z "$PC_IP" ] && [ -f /run/smarthome/pc.ip ]; then
    PC_IP=$(tr -d '\r\n' < /run/smarthome/pc.ip)
fi
[ -z "$PC_IP" ] && PC_IP="$PC_HOST_CFG"

# 主程序写进来的是 socket 里取的地址，IPv4 客户端可能长成 ::ffff:192.168.14.51，
# ping 和 mount 都不认；这里统一剥掉前缀
case "$PC_IP" in
    ::ffff:*) PC_IP=${PC_IP#::ffff:} ;;
esac

[ "$TEST" = "1" ] && log "解析：pc=$PC_IP share=$PC_SHARE mount=$NAS_ROOT ini=$INI"

# 先 ping 一下：PC 没开机时直接 mount 会等满 6 秒 × 3 次，开机流程会被拖慢
if ! ping -c 1 -W 2 "$PC_IP" >/dev/null 2>&1; then
    log "PC $PC_IP 不通（没开机/断网），本次不挂载，录像落 U 盘或本机"
    exit 1
fi

mkdir -p "$NAS_ROOT"

# ---------- 挂载（3 次重试）----------
#   soft,timeo=100,retrans=2 ：服务端掉线时约 2.5 秒内返回 EIO，而不是把调用线程
#                              永久卡在内核里（hard 挂载会让界面直接冻住）
#   nolock                   ：WinNFSd 不带 NLM 锁服务，不加会报 "lockd not responding"
#   rsize/wsize=32768        ：板子 100M 网口，32K 已是甜点（实测 4.8MB/s 写）
i=1
RC=1
while [ $i -le 3 ]; do
    mount -t nfs -o "vers=3,proto=tcp,nolock,soft,timeo=100,retrans=2,rsize=32768,wsize=32768" \
          "$PC_IP:$PC_SHARE" "$NAS_ROOT" 2>/tmp/nas-mount.err
    RC=$?
    if [ $RC -eq 0 ]; then
        break
    fi
    log "第 $i 次挂载失败(rc=$RC)：$(cat /tmp/nas-mount.err 2>/dev/null | tr '\n' ' ')"
    # 失败的半挂载可能留下残留，先清掉再重试
    mountpoint -q "$NAS_ROOT" && umount -l "$NAS_ROOT" 2>/dev/null
    i=$((i + 1))
    [ $i -le 3 ] && sleep 2
done

if [ $RC -ne 0 ]; then
    log "挂载 $PC_IP:$PC_SHARE → $NAS_ROOT 失败，录像将落 U 盘/本机"
    exit 1
fi

# ---------- 建目录 + 写探针 ----------
mkdir -p "$NAS_ROOT/record" "$NAS_ROOT/snapshot" 2>/dev/null
if echo "smarthome-probe $(date '+%Y-%m-%d %H:%M:%S')" > "$NAS_ROOT/record/.probe" 2>/dev/null; then
    rm -f "$NAS_ROOT/record/.probe"
    log "挂载成功：$PC_IP:$PC_SHARE → $NAS_ROOT（录像直写 PC，不占 eMMC）"
else
    log "挂上了但写不进去（共享权限？），录像仍会回退本机"
    exit 1
fi

# ---------- 自检：写 4MB 测速 ----------
if [ "$TEST" = "1" ]; then
    t0=$(date +%s%N)
    dd if=/dev/zero of="$NAS_ROOT/record/_speed.bin" bs=64k count=64 2>/dev/null
    t1=$(date +%s%N)
    rm -f "$NAS_ROOT/record/_speed.bin"
    ms=$(( (t1 - t0) / 1000000 ))
    [ "$ms" -gt 0 ] && log "写入 4MB 用时 ${ms}ms ≈ $((4096 / ms))MB/s"
    df -h "$NAS_ROOT" | tail -1 | while read -r l; do log "容量：$l"; done
fi

exit 0
