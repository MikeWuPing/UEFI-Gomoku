"""Drive a full PvE gomoku match via QMP (input) + VNC (screendump).

Launches QEMU with -vnc :1, plays a scripted opening, captures frames.
Board geometry for 1280x800: Cell=44, BoardX=360, BoardY=120.
Cell center (r,c) = (360 + 44*c + 22, 120 + 44*r + 22).
"""
import argparse, json, os, socket, struct, subprocess, sys, time

QMP_PORT = 4557
VNC_PORT = 5901  # :1
SCREEN_W, SCREEN_H = 1280, 800
CELL, BOARD_X, BOARD_Y = 44, 360, 120

def cell_center(r, c):
    return BOARD_X + CELL * c + CELL // 2, BOARD_Y + CELL * r + CELL // 2

def qmp_call(sock, rf, cmd, args=None):
    payload = json.dumps({"execute": cmd, "arguments": args or {}})
    sock.sendall(payload.encode() + b"\n")
    while True:
        line = rf.readline()
        if not line:
            raise ConnectionError("QMP closed")
        msg = json.loads(line)
        if msg.get("event"):
            continue
        if msg.get("error"):
            raise RuntimeError(f"QMP {cmd} error: {msg['error']}")
        return msg.get("return")

def rel_move(sock, rf, dx, dy):
    evs = []
    if dx:
        evs.append({"type": "rel", "data": {"axis": "x", "value": int(dx)}})
    if dy:
        evs.append({"type": "rel", "data": {"axis": "y", "value": int(dy)}})
    if evs:
        qmp_call(sock, rf, "input-send-event", {"events": evs})

def hover(sock, rf, x, y, screen_w=SCREEN_W, screen_h=SCREEN_H, abs_max=1024):
    # Bang to (0,0)
    for _ in range(16):
        rel_move(sock, rf, -127, -127)
        time.sleep(0.06)
    time.sleep(0.3)
    dx = int(round(x * abs_max / screen_w))
    dy = int(round(y * abs_max / screen_h))
    while dx != 0 or dy != 0:
        sx = max(-120, min(120, dx))
        sy = max(-120, min(120, dy))
        rel_move(sock, rf, sx, sy)
        dx -= sx
        dy -= sy
        time.sleep(0.06)

def click(sock, rf):
    qmp_call(sock, rf, "input-send-event",
             {"events": [{"type": "btn", "data": {"down": True, "button": "left"}}]})
    time.sleep(0.05)
    qmp_call(sock, rf, "input-send-event",
             {"events": [{"type": "btn", "data": {"down": False, "button": "left"}}]})

def sendkey(sock, rf, name):
    qmp_call(sock, rf, "send-key", {"keys": [{"type": "qcode", "data": name}], "hold-time": 80})

def vnc_capture(out_path, wait=1.5):
    """Capture framebuffer via VNC RFB."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from vnc_capture import main as vnc_main
    # Build argv
    argv = ["--host", "127.0.0.1", "--port", str(VNC_PORT), "--out", out_path, "--wait", str(wait)]
    old = sys.argv
    sys.argv = ["vnc_capture"] + argv
    try:
        vnc_main()
    finally:
        sys.argv = old

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", default=r"C:\Program Files\qemu\qemu-system-x86_64.exe")
    ap.add_argument("--ovmf", default=r"D:\Work\Code\BIOS_wuziqi\firmware\OVMF_CODE.fd")
    ap.add_argument("--disk", default=r"D:\Work\Code\BIOS_wuziqi\qemu_disk.img")
    ap.add_argument("--shots", default=r"D:\Work\Code\BIOS_wuziqi\snapshot")
    ap.add_argument("--log", default=r"D:\Work\Code\BIOS_wuziqi\run_logs")
    a = ap.parse_args()
    os.makedirs(a.shots, exist_ok=True)
    os.makedirs(a.log, exist_ok=True)

    stamp = time.strftime("%Y%m%d_%H%M%S")
    serial_log = os.path.join(a.log, f"{stamp}_serial.log")
    temp_disk = os.path.join(os.environ["TEMP"], f"wuziqi_vnc_{stamp}.img")
    subprocess.run(["cmd", "/c", "copy", "/y", a.disk, temp_disk], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    qemu_args = [
        a.qemu, "-m", "4G", "-vga", "std", "-net", "none",
        "-display", "none", "-vnc", f":{VNC_PORT-5900}",
        "-usb", "-device", "usb-mouse",
        "-serial", f"file:{serial_log}",
        "-qmp", f"tcp:127.0.0.1:{QMP_PORT},server,nowait",
        "-drive", f"if=pflash,format=raw,readonly=on,file={a.ovmf}",
        "-drive", f"format=raw,file={temp_disk},cache=directsync",
    ]
    print("[play] launching QEMU:", " ".join(qemu_args[:12]), "...")
    proc = subprocess.Popen(qemu_args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    # Wait for QMP
    time.sleep(2)
    for _ in range(30):
        try:
            sock = socket.create_connection(("127.0.0.1", QMP_PORT), timeout=1)
            break
        except OSError:
            time.sleep(1)
    else:
        proc.kill()
        sys.exit("cannot connect to QMP")
    rf = sock.makefile("r", encoding="utf-8", newline="\n")
    greeting = json.loads(rf.readline())
    qmp_call(sock, rf, "qmp_capabilities")
    print("[play] QMP connected")

    # Wait for guest boot + app start (serial log shows APP_VERSION)
    deadline = time.time() + 60
    while time.time() < deadline:
        try:
            with open(serial_log, "r", encoding="utf-8", errors="replace") as f:
                if "APP_VERSION=" in f.read():
                    break
        except OSError:
            pass
        time.sleep(0.5)
    else:
        proc.kill()
        sys.exit("app did not start (no APP_VERSION in serial)")
    print("[play] app started, waiting for title render...")
    time.sleep(3)

    frames = []
    def snap(name):
        path = os.path.join(a.shots, f"{stamp}_{name}.png")
        vnc_capture(path, wait=1.0)
        frames.append(path)
        print(f"[play] captured {name}")

    # Title screen
    snap("01_title")
    # Enter -> start PvE (TitleSel=0 default)
    sendkey(sock, rf, "ret")
    time.sleep(2)
    snap("02_game_empty")

    # Play moves: (row, col) pairs. AI responds automatically.
    moves = [
        (7, 7),   # center
        (5, 5),
        (9, 9),
        (5, 9),
        (9, 5),
        (6, 6),
        (8, 8),
        (7, 8),
        (8, 7),
        (6, 8),
    ]
    for i, (r, c) in enumerate(moves):
        x, y = cell_center(r, c)
        hover(sock, rf, x, y)
        time.sleep(0.3)
        click(sock, rf)
        time.sleep(1.5)  # let AI think + render
        snap(f"{i+3:02d}_move_{r}_{c}")

    # Final state
    time.sleep(2)
    snap("99_final")

    # Cleanup
    if not proc.poll():
        proc.kill()
        proc.wait()
    print(f"[play] done, {len(frames)} frames")
    print("[play] frames:", frames)

if __name__ == "__main__":
    main()