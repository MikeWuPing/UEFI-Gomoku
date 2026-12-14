"""QMP driver for the advmemtest closed loop: screendump frames + sendkey input.

Usage:
  qmp_drive.py --port 4555 --shot-dir snapshots --interval 1 --max-shots 60
               --script "t2 ret t3 up up up t2 screendump main"
  t<N>      sleep N seconds
  <key>     sendkey (QEMU qcode name: up/down/left/right/ret/esc/spc/backspace/f2/f5/ctrl_r/...)
  <key>xN   sendkey N times with 300ms spacing (no typematic on QEMU PS/2)
  screendump NAME   capture framebuffer to <shot-dir>/NAME.ppm (+ .png)
  vnc|HOST|PORT|CMD,...   spawn tools/vnc_wheel.py (VNC pointer/wheel injection)
               with commas as spaces -- e.g.
               vnc|127.0.0.1|5901|move,400,300,wheel,down,8
               (QEMU 10.2 QMP has no wheel axis; RFB button4/5 is the channel.
               Requires the VM to be launched with -vnc, i.e. Run script -VncPort.)
  rel|DX|DY    relative pointer move via QMP input-send-event (rel x/y axes)
               -- the channel for RELATIVE mice (fallback SimplePointer path);
               keep |DX|,|DY| <= 127 (HID boot-mouse report range).
  hover|X|Y    move the pointer to guest screen pixel (X,Y), deterministically:
               bang into the top-left corner with repeated large negative rel
               (driver side clamps -> exact (0,0) reset), then walk there with
               calibrated <=127-unit steps. No -VncPort needed (QMP only).
               Calibration constants below; see HOVER_* comments.
  btn|left     mouse button edge (press+release). Carries NO coordinates: the
               pointer stays exactly where the preceding hover|X|Y left it, so
               "aim" (hover) and "click" (btn) stay decoupled. This is the
               reliable click channel -- a VNC PointerEvent carries absolute
               coords which QEMU converts to a relative delta for usb-mouse and
               the HID boot report clamps at +/-127, so a large jump lands
               off-target (theme_switch_probe.py measured a request of
               (470,390) landing at (645,407)). Idiom: hover|X|Y t1 btn|left.
               Other button names are passed through to QMP's InputButton
               (middle/right/wheel-up/wheel-down/...).
  btndown|left / btnup|left
               Single button edge (no release/move). FB-79 drag idiom:
               hover|X|Y t0.5 btndown|left rel|0|120 ... btnup|left —
               the pointer stays where hover left it, rel| supplies the
               displacement while the button is held.
  serial|<text>      send raw bytes to the QEMU serial channel through
               tools/serial_bridge.py's injection port (--serial-send-port;
               Run script -SerialInteractive). F57 injects the start key.
  serialwait|<sub>   poll the serial log (--serial-log) until <sub> appears;
               60 s timeout, exit non-zero on timeout. The tokenizer splits
               on whitespace, so write spaces in the needle as `_`
               (`serialwait|engine_start` waits for "engine start"); an
               empty or whitespace-only needle is a hard error. The wait is a REAL wait on
               guest output: F57/F58/F63 gate every serial injection on a
               line the app only prints when it is ready.
  devdel|ID    device_del (USB hot-unplug). Guest side = the firmware USB
               stack re-enumerating the port: UsbBusDxe disconnects the driver
               -> UsbMouseAbsolutePointerDxe.Stop -> UninstallInterface +
               FreePool(device) -- the same shape as a BMC KVM / real KVM
               cable drop (advmemtest issue #1, 2026-10-13: the app cached the
               raw protocol pointer and #GP'd 29 min later). ID = the qdev id
               OR a leading-slash QOM path (qmp_device_del resolves '/'-paths
               verbatim; a plain id is looked up under /machine/peripheral
               only).
               **Contract for the Run script's `-device usb-mouse`** (probed
               live via QMP, raw stdout archived under
               .superpowers/sdd/2026-10-13-mouse-uaf-fix/evidence/):
               that device is launched WITHOUT an id and QEMU 10.2 does NOT
               auto-assign one -- `qom-list path=/machine/peripheral` returns
               only the empty root, the mouse lives in the ANONYMOUS tree at
               `/machine/peripheral-anon/device[0]`. So the removal token is
               used as:
                 devdel|/machine/peripheral-anon/device[0]
               (`devdel|usb-mouse` would fail "Device not found" here -- this
               is the form all three 2026-10-13 replug experiments used.)
               Pair with devadd| below to emulate the reconnect.
  devadd|SPEC  device_add. SPEC = driver name ("usb-mouse") or "id=NAME,driver"
               (e.g. "id=m2,usb-mouse") -> {"driver": "...", "id": "..."}
               (id optional; a device added WITHOUT id is anonymous again and
               lands in /machine/peripheral-anon as device[N] -- so a plain
               del/add cycle shifts the QOM index).
               Ordering note: device_del is asynchronous (the qdev unplug is
               queued); allow a few seconds (t tokens) before device_add so the
               guest's USB bus driver has finished the removal, exactly as a
               human would re-plug. JSON for the two (path form -- the one
               actually exercised):
                 {"execute":"device_del","arguments":{"id":"/machine/peripheral-anon/device[0]"}}
                 {"execute":"device_add","arguments":{"driver":"usb-mouse"}}
Exit code 0 on clean completion, 1 on QMP error.
"""
import argparse, json, socket, struct, subprocess, sys, time, os
from PIL import Image  # noqa: E402  (Pillow available on this machine)

# ---- 悬停注入标定（Task B，2026-09-13）--------------------------------
# 通道：QMP input-send-event 的 rel 轴 → QEMU usb-mouse（boot 协议相对鼠标）
# → 固件 UsbMouseAbsolutePointerDxe 把每份 HID 报告的位移累加进
#   0..AbsoluteMax 的绝对窗口 → LvglUefiPort 的 AbsolutePointer 分支再按
#   screen = Current * 屏宽 / AbsoluteMax 线性映射成像素
#   （LvglPkg/Library/LvglUefiPort/InputMouse.c，MouseReadCb）。
#
# 实测（本机 QEMU 10.2 + firmware/OVMF_CODE.fd + -vga std 1280x800）：
#   * 驱动量程 AbsoluteMax X/Y = 1024（EDK2 UsbMouseAbsolutePointer.c:672-673）；
#   * **1 个 rel 单位 = 1 个设备单位** —— 串口 `[LvglPort] ptr raw=X,Y`
#     回读：rel|100|0 后 raw 恰好 +100（merge 掉的话会是 127 的整数倍）；
#   * 故 1 个 rel 单位 = 1280/1024 = 1.25 px（X）、800/1024 = 0.78125 px（Y）；
#   * 撞角：连续负位移后 raw 恒为 0,0（驱动钳位），是确定性的复位动作。
# 用例只写屏幕像素；换固件/换分辨率/换映射公式时动这里（constants + CLI）。
HOVER_HID_MAX   = 127    # HID boot 鼠标单份报告的位移上限（QEMU 超出截断）
HOVER_STEP      = 120    # 走位步长：< 上限，留出合并余量（>127 会丢余量）
HOVER_SETTLE    = 0.06   # 每步静默：> usb-mouse 10ms 中断间隔 + 固件处理
HOVER_BANG_N    = 16     # 撞角事件数（512 单位即触底；16×127 留 4 倍余量）
HOVER_EDGE_WAIT = 0.3    # 撞角→走位的静默：防最后一批负位移与新步并成一份报告

def qmp_call(sock, rf, cmd, args=None):
    payload = json.dumps({"execute": cmd, "arguments": args or {}})
    sock.sendall(payload.encode() + b"\n")
    while True:
        line = rf.readline()
        if not line:
            raise ConnectionError("QMP connection closed")
        msg = json.loads(line)
        if msg.get("event"):
            continue
        if msg.get("error"):
            raise RuntimeError(f"QMP {cmd} error: {msg['error']}")
        return msg.get("return")

def sendkey(sock, rf, name, n=1):
    # name may be a chord "ctrl_r+c": a SINGLE send-key call with a key
    # array presses all keys down together, waits hold_time, then releases
    # them together - the guest sees a true chord (Ctrl held while 'c'
    # arrives). Sequential single-key calls would press+release ctrl_r
    # before 'c' arrives, losing the modifier (Task 7 closed loop).
    keys = [{"type": "qcode", "data": k} for k in name.split("+")]
    for i in range(n):
        qmp_call(sock, rf, "send-key", {"keys": keys, "hold-time": 80})
        if i < n - 1:
            time.sleep(0.3)

def rel_move(sock, rf, dx, dy):
    """一份 QMP rel 事件（X/Y 轴各自可选）。|DX|,|DY| <= HOVER_HID_MAX
    才不会被 QEMU 的 HID 报告钳位丢掉余量。"""
    evs = []
    if dx:
        evs.append({"type": "rel", "data": {"axis": "x", "value": int(dx)}})
    if dy:
        evs.append({"type": "rel", "data": {"axis": "y", "value": int(dy)}})
    if evs:
        qmp_call(sock, rf, "input-send-event", {"events": evs})

def button_edge(sock, rf, button, down):
    """单个鼠标键沿（不释放/不移动）。FB-79：与 rel| 组合做拖拽
    （滚动条拖动验证）。指针位置仍由 hover| 标定，rel| 负责位移。"""
    qmp_call(sock, rf, "input-send-event",
             {"events": [{"type": "btn",
                          "data": {"down": bool(down), "button": button}}]})

def click_btn(sock, rf, button="left"):
    """鼠标键沿（默认左键，press+release）。

    **不带坐标**：QMP input-send-event 的 btn 事件只管按键，指针停在
    hover|X|Y 刚标定的位置——这正是它比 VNC 指针事件可靠的原因。
    usb-mouse 是相对设备，QEMU 把 VNC 的绝对坐标换算成相对位移
    （ui/input.c 的 abs->rel），大跳变的位移会被 HID 启动协议报告的
    ±127 上限钳断，落点与请求值不符（theme_switch_probe.py 实测
    请求 (470,390) 落到 (645,407)）。故"定位"走 hover（分步走位，
    每步 <127），"点击"走本事件，两者解耦。
    用例写法：hover|X|Y t1 btn|left。"""
    qmp_call(sock, rf, "input-send-event",
             {"events": [{"type": "btn",
                          "data": {"down": True, "button": button}}]})
    time.sleep(0.06)
    qmp_call(sock, rf, "input-send-event",
             {"events": [{"type": "btn",
                          "data": {"down": False, "button": button}}]})

def hover(sock, rf, x, y, screen_w, screen_h, abs_max):
    """把指针移到 guest 屏幕像素 (x, y)（Task B）。

    两步走：① 撞左上角——反复发大负向 rel，驱动侧的 [Min,Max] 钳位保证
    终态恒为设备 (0,0)，于是屏幕 (0,0)，与注入前的指针历史无关（开机初值
    是量程中点 512,512，不能假设）；② 从 (0,0) 按标定系数分步走到目标——
    每步 <=HOVER_STEP 且间隔 HOVER_SETTLE，使每步各成一份 HID 报告
    （并成一份会被钳到 ±127 而丢余量，这是"dead reckoning 不可靠"的根因）。

    用例侧只关心屏幕像素；rel↔像素的换算封在这里。"""
    for _ in range(HOVER_BANG_N):
        rel_move(sock, rf, -HOVER_HID_MAX, -HOVER_HID_MAX)
        time.sleep(HOVER_SETTLE)
    time.sleep(HOVER_EDGE_WAIT)
    dx = int(round(x * abs_max / screen_w))
    dy = int(round(y * abs_max / screen_h))
    while dx != 0 or dy != 0:
        sx = max(-HOVER_STEP, min(HOVER_STEP, dx))
        sy = max(-HOVER_STEP, min(HOVER_STEP, dy))
        rel_move(sock, rf, sx, sy)
        dx -= sx
        dy -= sy
        time.sleep(HOVER_SETTLE)
    print(f"[qmp] hover -> screen ({x},{y}) = device ({int(round(x*abs_max/screen_w))},"
          f"{int(round(y*abs_max/screen_h))})")

def dev_del(sock, rf, dev_id):
    """device_del：从 guest 里热拔掉一个设备（USB 拔插实验，见文件头 devdel）。
    异步：qdev 把 unplug 排进队列，guest 侧 USB 栈处理完才真正销毁——
    实验脚本里紧随其后的 `tN` 等待即为此（同真实拔线的时间尺度）。"""
    qmp_call(sock, rf, "device_del", {"id": dev_id})

def dev_add(sock, rf, spec):
    """device_add：热插设备。spec = `usb-mouse` 或 `id=m2,usb-mouse`
    （逗号分隔的 key=value 片段；裸片段 = driver；id 可选）。"""
    args = {}
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        if part.startswith("id="):
            args["id"] = part[3:]
        else:
            args["driver"] = part
    qmp_call(sock, rf, "device_add", args)

def shot(sock, rf, path_ppm):
    qmp_call(sock, rf, "screendump", {"filename": path_ppm})
    # QEMU (>= 9.x) performs screendump asynchronously: the QMP reply
    # arrives before the PPM file is written. Poll briefly for it.
    for _ in range(100):
        if os.path.exists(path_ppm):
            break
        time.sleep(0.1)
    if not os.path.exists(path_ppm):
        raise FileNotFoundError(f"screendump did not produce {path_ppm}")
    png = path_ppm.replace(".ppm", ".png")
    # 转换容错（2026-09-13 P14 全表 flake 实证）：screendump 的存在性轮询
    # 可能早于写盘完成——PIL 对截断 PPM 抛 OSError。重试 3 次；仍失败则
    # 保留 .ppm 证据并打 stdout WARN（**不打 stderr**——子进程 stderr 在
    # EAP=Stop 的 Run 脚本里会冒充异常）。
    for attempt in range(3):
        try:
            Image.open(path_ppm).convert("RGB").save(png)
            break
        except Exception as e:  # noqa: BLE001
            if attempt == 2:
                print(f"[qmp] WARN: ppm->png failed ({e}); .ppm kept")
            else:
                time.sleep(0.3)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=4555)
    ap.add_argument("--shot-dir", default="snapshot")
    ap.add_argument("--interval", type=float, default=2.0)
    ap.add_argument("--max-shots", type=int, default=40)
    ap.add_argument("--script", default="")
    ap.add_argument("--qemu-pid", type=int, default=0)
    # FB-36 批 3a：串口注入通道（Run 脚本 -SerialInteractive 时透传）。
    ap.add_argument("--serial-send-port", type=int, default=0)
    ap.add_argument("--serial-log", default="")
    # hover|X|Y 的换算输入（缺省 = 本机 QEMU/OVMF 实测值，见文件头 HOVER_* 段）
    ap.add_argument("--screen-w", type=int, default=1280)
    ap.add_argument("--screen-h", type=int, default=800)
    ap.add_argument("--abs-max", type=int, default=1024)
    # 长窗用例早退（2026-11-08）：`t<N>` 等待期间轮询串口日志，出现
    # --until-text 即结束整个脚本（Run 脚本随后正常 kill QEMU 并做
    # Check-Version）。**缺省空 = 既有"睡满窗口"行为逐字不变**；只有
    # F04/P03 这类完成时间远小于安全窗口的用例显式打开。
    ap.add_argument("--until-file", default="")
    ap.add_argument("--until-text", default="")
    a = ap.parse_args()
    os.makedirs(a.shot_dir, exist_ok=True)
    time.sleep(1)
    for _ in range(30):
        try:
            sock = socket.create_connection(("127.0.0.1", a.port), timeout=1)
            break
        except OSError:
            time.sleep(1)
    else:
        sys.exit("cannot connect to QMP")
    rf = sock.makefile("r", encoding="utf-8", newline="\n")
    greeting = json.loads(rf.readline())   # QMP greeting, discard once
    if "QMP" not in greeting:
        sys.exit("bad QMP greeting")
    qmp_call(sock, rf, "qmp_capabilities")
    shots = 0
    tokens = a.script.split() if a.script else []
    i = 0
    stamp = time.strftime("%Y%m%d_%H%M%S")
    while True:
        if tokens and i < len(tokens):
            t = tokens[i]; i += 1
            if t.startswith("t"):
                try:
                    secs = float(t[1:])
                except ValueError:
                    pass
                else:
                    # 睡眠期间轮询完成标志（--until-file/--until-text）；
                    # 一旦命中立即返回，不再空等剩余窗口。
                    deadline = time.time() + secs
                    while True:
                        if a.until_file and a.until_text:
                            try:
                                with open(a.until_file, "r", encoding="utf-8",
                                          errors="replace") as f:
                                    if a.until_text in f.read():
                                        print("until: matched %r - early exit"
                                              % a.until_text)
                                        return 0
                            except OSError:
                                pass
                        left = deadline - time.time()
                        if left <= 0:
                            break
                        time.sleep(min(0.5, left))
                    continue
            if t.startswith("serial|"):
                # 串口注入（FB-36）：经 serial_bridge.py 的注入口把原始字节
                # 转发给 QEMU 串口 —— guest 侧 TerminalDxe → ConIn →
                # LvglUefiPort → 屏幕键回调。重复试连由桥的启动时序保证
                #（桥先于 QEMU 启动，注入口在 QEMU up 后很快 bind）。
                text = t.split("|", 1)[1]
                if not a.serial_send_port:
                    sys.exit("serial| token needs --serial-send-port")
                for _ in range(30):
                    try:
                        s = socket.create_connection(
                            ("127.0.0.1", a.serial_send_port), timeout=1)
                        s.sendall(text.encode())
                        s.close()
                        break
                    except OSError:
                        time.sleep(0.1)
                else:
                    sys.exit("serial send failed")
                continue
            if t.startswith("serialwait|"):
                # 串口日志等待（FB-36）：门控注入时机 + 断言 guest 真跑起来。
                # 令牌按空白分词 ⇒ 子串里的空格写成 `_`（如
                # `serialwait|engine_start` 等 "engine start"）；
                # **映射之后**再判空/纯空白——只写 `_` 或 `_ _` 的令牌会变成
                # 全空格，而 `' ' in text` 恒真 ⇒ 等待立即放行（假绿）。空串
                # 与纯空白都硬拒（fail-closed）。
                needle = t.split("|", 1)[1].replace("_", " ")
                if not needle.strip():
                    sys.exit("serialwait| empty/whitespace needle")
                if not a.serial_log:
                    sys.exit("serialwait| token needs --serial-log")
                deadline = time.time() + 60
                while time.time() < deadline:
                    try:
                        with open(a.serial_log, "r", encoding="utf-8",
                                  errors="replace") as f:
                            if needle in f.read():
                                break
                    except OSError:
                        pass
                    time.sleep(0.25)
                else:
                    sys.exit("serialwait timeout: %s" % needle)
                continue
            if t == "screendump":
                name = tokens[i]; i += 1
                p = os.path.join(a.shot_dir, f"{stamp}_{name}.ppm")
                shot(sock, rf, p); shots += 1; continue
            if t == "vmstop":
                qmp_call(sock, rf, "stop"); continue
            if t == "vmcont":
                qmp_call(sock, rf, "cont"); continue
            if t.startswith("rel|"):
                # 相对移动（QMP input-send-event 的 rel 轴——相对鼠标的唯一
                # 直通通道；VNC 的绝对坐标对相对设备不产生位移）。
                parts = t.split("|")
                if len(parts) >= 3:
                    rel_move(sock, rf, int(parts[1]), int(parts[2]))
                continue
            if t.startswith("hover|"):
                # 悬停到屏幕像素（Task B）：撞角复位 + 标定走位，全程 QMP。
                parts = t.split("|")
                if len(parts) >= 3:
                    hover(sock, rf, int(parts[1]), int(parts[2]),
                          a.screen_w, a.screen_h, a.abs_max)
                continue
            if t.startswith("btn|"):
                # 鼠标键沿（不移指针）：紧接 hover|X|Y 用 = 在标定点点击。
                # 与 vnc| 通道并存：需要"精确落点 + 点击"时用 hover+btn，
                # 需要滚轮/纯 VNC 注入时用 vnc|。
                parts = t.split("|")
                if len(parts) >= 2 and parts[1]:
                    click_btn(sock, rf, parts[1])
                continue
            if t.startswith("btndown|") or t.startswith("btnup|"):
                # FB-79 拖拽：按下/抬起单沿，配合 rel| 分步位移。指针定位
                # 仍走 hover|X|Y（撞角+标定），位移走 rel|（每步 <=127）。
                parts = t.split("|")
                if len(parts) >= 2 and parts[1]:
                    button_edge(sock, rf, parts[1], t.startswith("btndown|"))
                continue
            if t.startswith("devdel|"):
                # USB 热拔（拔插实验）：见文件头 devdel 段（qdev id 契约）。
                parts = t.split("|")
                if len(parts) >= 2 and parts[1]:
                    dev_del(sock, rf, parts[1])
                continue
            if t.startswith("devadd|"):
                # USB 热插（拔插实验）：见文件头 devadd 段。
                parts = t.split("|")
                if len(parts) >= 2 and parts[1]:
                    dev_add(sock, rf, parts[1])
                continue
            if t.startswith("vnc|"):
                # 内联 VNC 指针注入（滚轮验证）：阻塞直到 vnc_wheel 完成。
                parts = t.split("|")
                if len(parts) >= 4:
                    host, port = parts[1], int(parts[2])
                    cmds = parts[3].replace(",", " ")
                    vnc_py = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                          "vnc_wheel.py")
                    subprocess.run([sys.executable, vnc_py, "--host", host,
                                    "--port", str(port), "--script", cmds],
                                   check=False)
                continue
            # key with optional xN ("downx3" = 3 presses); a bare "x" token
            # (e.g. the letter x) must not crash the driver (int("") ValueError
            # or an empty qcode sent to QEMU)
            parts = t.split("x")
            name = parts[0] if parts[0] else t
            n = 1
            if len(parts) > 1 and parts[1].isdigit():
                n = int(parts[1])
            sendkey(sock, rf, name, n)
        else:
            time.sleep(a.interval)
            p = os.path.join(a.shot_dir, f"{stamp}_{(shots+1):03d}.ppm")
            shot(sock, rf, p); shots += 1
        if a.qemu_pid:
            try:
                os.kill(a.qemu_pid, 0)
            except OSError:
                break
        if shots >= a.max_shots:
            break
    return 0

if __name__ == "__main__":
    sys.exit(main())
