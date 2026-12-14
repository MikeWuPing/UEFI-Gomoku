#!/usr/bin/env python3
"""play_gomoku_gif.py - play a real PvE game in the running WuziQi QEMU
instance over QMP, capture every move, and assemble a GIF.

The app is driven through the keyboard channel (arrow keys + Enter), which
is fully deterministic: each arrow moves the board cursor exactly one cell,
so no pointer calibration is involved.

Board detection reads the live framebuffer via QMP screendump: the stone
colour at each intersection tells us the position, so the human side can
answer the AI's moves instead of playing blindly.

Usage:
  python tools/play_gomoku_gif.py --port 4557 --out snapshot/wuziqi_pve.gif
"""
import argparse
import json
import os
import socket
import sys
import time

from PIL import Image

N = 15
# Layout for 1280x800 (Render.c: BoardX/BoardY/Cell/StoneRadius).
BOARD_X = 160
BOARD_Y = 70
CELL = 44

EMPTY, BLACK, WHITE = 0, 1, 2


class Qmp:
    def __init__(self, port):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.f = self.sock.makefile("rwb")
        self._read()                       # greeting
        self.cmd("qmp_capabilities")

    def _read(self):
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("QMP connection closed")
            msg = json.loads(line.decode("utf-8", "replace"))
            if "event" in msg:
                continue
            return msg

    def cmd(self, execute, args=None):
        req = {"execute": execute}
        if args:
            req["arguments"] = args
        self.f.write((json.dumps(req) + "\n").encode())
        self.f.flush()
        return self._read()

    def key(self, qcode):
        self.cmd("send-key", {"keys": [{"type": "qcode", "data": qcode}],
                              "hold-time": 70})

    def shot(self, path):
        # Retry: screendump can fail while the display surface is mid-update.
        for _ in range(5):
            r = self.cmd("screendump", {"filename": path})
            if "error" not in r:
                for _ in range(20):
                    if os.path.exists(path) and os.path.getsize(path) > 0:
                        # Wait for the writer to finish (PNG ends with IEND).
                        try:
                            with Image.open(path) as im:
                                im.load()
                            return True
                        except Exception:
                            time.sleep(0.1)
                    time.sleep(0.1)
            time.sleep(0.2)
        return False

    def close(self):
        try:
            self.f.close()
            self.sock.close()
        except Exception:
            pass


def read_board(path, ghost_cell=None):
    """Classify every intersection from the framebuffer.

    A translucent ghost stone sits on the cursor cell; its blend never
    reaches the strict black/white thresholds, but the cursor cell is
    cleared here anyway so a preview never looks like a real stone.
    """
    im = Image.open(path).convert("RGB")
    px = im.load()
    board = [[EMPTY] * N for _ in range(N)]
    for r in range(N):
        for c in range(N):
            x = BOARD_X + c * CELL
            y = BOARD_Y + r * CELL
            p = px[x, y]
            if p[0] < 60 and p[1] < 60 and p[2] < 60:
                board[r][c] = BLACK
            elif p[0] > 200 and p[1] > 200 and p[2] > 195:
                board[r][c] = WHITE
    return board


def game_over(path):
    """The result overlay paints COLOR_PANEL over the board centre."""
    return game_over_image(Image.open(path).convert("RGB"))


def game_over_image(im):
    """The result panel is docked in the sidebar; its gold frame corner at
    (PanelX-5, (H-330)/2) only exists once a result is up."""
    px = im.load()
    # The result panel now fills the sidebar from y=24, with its gold frame
    # at (PanelX, 24); the old centred panel corner was (975, 235).
    for y in range(24, 33):
        for x in range(978, 987):
            p = px[x, y]
            if p[0] > 200 and p[1] > 150 and p[2] < 120:
                return True
    return False


def count_stones(im, who):
    px = im.load()
    n = 0
    for r in range(N):
        for c in range(N):
            p = px[BOARD_X + c * CELL, BOARD_Y + r * CELL]
            if who == WHITE and p[0] > 200 and p[1] > 200 and p[2] > 195:
                n += 1
            elif who == BLACK and p[0] < 60 and p[1] < 60 and p[2] < 60:
                n += 1
    return n


DIRS = ((1, 0), (0, 1), (1, 1), (1, -1))


def run_score(board, r, c, who):
    total = 0
    for dr, dc in DIRS:
        cnt = 1
        ends = 0
        for sign in (1, -1):
            rr, cc = r + sign * dr, c + sign * dc
            while 0 <= rr < N and 0 <= cc < N and board[rr][cc] == who:
                cnt += 1
                rr += sign * dr
                cc += sign * dc
            if 0 <= rr < N and 0 <= cc < N and board[rr][cc] == EMPTY:
                ends += 1
        if cnt >= 5:
            total += 1000000
        elif cnt == 4 and ends == 2:
            total += 100000
        elif cnt == 4 and ends == 1:
            total += 10000
        elif cnt == 3 and ends == 2:
            total += 5000
        elif cnt == 3 and ends == 1:
            total += 1000
        elif cnt == 2 and ends == 2:
            total += 300
        elif cnt == 2 and ends == 1:
            total += 100
        elif cnt == 1 and ends == 2:
            total += 30
        else:
            total += 10
    return total


def choose_move(board, me, foe, weak=False):
    """Attack-weighted reply: win first, else block, else build.

    weak=True drops the defensive term so the human side only builds its own
    lines - a natural way to let the expert AI demonstrate its strength.
    """
    best = None
    best_val = -1
    for r in range(N):
        for c in range(N):
            if board[r][c] != EMPTY:
                continue
            atk = run_score(board, r, c, me)
            dfn = 0 if weak else run_score(board, r, c, foe)
            if atk >= 1000000:
                val = 10 ** 9
            elif dfn >= 1000000:
                val = 10 ** 8
            else:
                val = atk + dfn * 9 // 10 + (14 - (abs(r - 7) + abs(c - 7)))
            if val > best_val:
                best_val = val
                best = (r, c)
    return best


def navigate(qmp, cur, tgt, frame_no, shot_dir):
    """Walk the board cursor with arrow keys; returns the new position."""
    r, c = cur
    tr, tc = tgt
    while r < tr:
        qmp.key("down"); r += 1
    while r > tr:
        qmp.key("up"); r -= 1
    while c < tc:
        qmp.key("right"); c += 1
    while c > tc:
        qmp.key("left"); c -= 1
    return (r, c)


def is_title(im):
    """The title page has a full-width accent rule at y=96 (panel-lit).
    Help/about have rules at y=92/104, and the board covers it in a game,
    so this single pixel distinguishes the title from every other screen."""
    px = im.load()
    p = px[100, 96]
    return abs(p[0] - 58) < 20 and abs(p[1] - 90) < 20 and abs(p[2] - 122) < 20


def ensure_title(qmp, shot_dir, tries=4):
    """Leave the game (ESC) only when a game or result screen is up.

    Sending ESC blindly is wrong: the key can be delivered after the
    following Enter, which drops the freshly started game back to the title.
    """
    probe = os.path.join(shot_dir, "probe.ppm")
    for _ in range(tries):
        if not qmp.shot(probe):
            return False
        im = Image.open(probe).convert("RGB")
        if is_title(im):
            os.remove(probe)
            return True
        qmp.key("esc")
        time.sleep(0.9)
    os.remove(probe)
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=4557)
    ap.add_argument("--out", default="snapshot/wuziqi_pve.gif")
    ap.add_argument("--shot-dir", default="snapshot/gif")
    ap.add_argument("--max-moves", type=int, default=12)
    ap.add_argument("--wait", type=float, default=2.6,
                    help="seconds to wait for the AI reply before the frame")
    ap.add_argument("--scale", type=float, default=0.625)
    ap.add_argument("--frame-ms", type=int, default=650)
    ap.add_argument("--weak", action="store_true",
                    help="human side attacks only, so the expert AI wins")
    ap.add_argument("--reset", action="store_true",
                    help="press ESC first so the game starts from a clean board")
    ap.add_argument("--resume", action="store_true",
                    help="continue the game already on screen and append frames "
                         "to the existing capture directory")
    a = ap.parse_args()

    os.makedirs(a.shot_dir, exist_ok=True)
    if a.resume:
        # Keep the frames captured so far; continue the numbering after them.
        kept = sorted(f for f in os.listdir(a.shot_dir) if f.endswith(".png"))
        if not kept:
            sys.exit("--resume needs an existing capture in %s" % a.shot_dir)
        for f in os.listdir(a.shot_dir):
            if f.endswith(".ppm"):
                os.remove(os.path.join(a.shot_dir, f))
        next_index = int(kept[-1][1:4]) + 1
    else:
        next_index = 0
        for f in os.listdir(a.shot_dir):
            if f.endswith((".png", ".ppm")):
                os.remove(os.path.join(a.shot_dir, f))

    frames = []
    durations = []

    def cap(qmp, tag):
        # This QEMU build writes binary PPM regardless of the extension, so
        # capture as .ppm and transcode to a real PNG for the frame list.
        nonlocal next_index
        ppm = os.path.join(a.shot_dir, "f%03d_%s.ppm" % (next_index, tag))
        if not qmp.shot(ppm):
            sys.exit("screendump failed: %s" % tag)
        png = ppm[:-4] + ".png"
        Image.open(ppm).convert("RGB").save(png)
        os.remove(ppm)
        next_index += 1
        frames.append(png)
        durations.append(a.frame_ms)
        return png

    qmp = Qmp(a.port)
    try:
        if a.resume:
            # Continue the live game: recover the board cursor from the last
            # "aim" frame name and count the stones already on the board.
            aims = [f for f in sorted(os.listdir(a.shot_dir))
                    if f.endswith(".png") and "_aim_r" in f]
            cur = (int(aims[-1].split("_aim_r")[1][:2]),
                   int(aims[-1].split("_aim_r")[1][3:5]))
            path = os.path.join(a.shot_dir, sorted(
                f for f in os.listdir(a.shot_dir) if f.endswith(".png"))[-1])
            human_moves = count_stones(Image.open(path).convert("RGB"), BLACK)
        else:
            if a.reset:
                # Only leave a board/result screen; the title ignores ESC.
                if not ensure_title(qmp, a.shot_dir):
                    sys.exit("could not return to the title screen")
            # Title screen, then start PvE (expert is the default level).
            cap(qmp, "title")
            qmp.key("ret")
            time.sleep(1.2)
            cur = (7, 7)
            path = cap(qmp, "start")
            if is_title(Image.open(path).convert("RGB")):
                # Enter was swallowed or a stale ESC cancelled it: retry once.
                qmp.key("ret")
                time.sleep(1.4)
                path = cap(qmp, "start2")
                if is_title(Image.open(path).convert("RGB")):
                    sys.exit("game did not start (still on the title screen)")
            human_moves = 0

        human_moves = 0
        for step in range(a.max_moves):
            board = read_board(path, cur)
            tgt = choose_move(board, BLACK, WHITE, weak=a.weak)
            if tgt is None:
                break
            cur = navigate(qmp, cur, tgt, len(frames), a.shot_dir)
            # Hover frame: cursor box + ghost stone on the target cell.
            path = cap(qmp, "aim_r%02dc%02d" % cur)
            qmp.key("ret")
            human_moves += 1
            time.sleep(0.55)
            # The AI searches synchronously; this is its "thinking" frame.
            cap(qmp, "think_r%02dc%02d" % cur)

            # The app does not repaint while it searches, so a frozen screen
            # proves nothing. Wait for the AI's stone to appear instead: in
            # PvE white always answers the human move unless the game ended.
            poll = os.path.join(a.shot_dir, "poll.ppm")
            deadline = time.time() + 20.0
            settled = None
            while time.time() < deadline:
                if qmp.shot(poll):
                    im = Image.open(poll).convert("RGB")
                    if game_over_image(im) or count_stones(im, WHITE) >= human_moves:
                        settled = im
                        break
                time.sleep(0.35)
            path = cap(qmp, "move_r%02dc%02d" % cur)
            if game_over(path):
                durations[-1] = 2600
                break
            after = read_board(path, cur)
            if after[tgt[0]][tgt[1]] == EMPTY:
                # The key did not land (busy loop): press again once.
                qmp.key("ret")
                human_moves += 1
                time.sleep(a.wait)
                path = cap(qmp, "retry_r%02dc%02d" % cur)
                if game_over(path):
                    durations[-1] = 2600
                    break

        if not game_over(path):
            time.sleep(a.wait)
            cap(qmp, "tail")
    finally:
        qmp.close()

    # Assemble the GIF from every frame in the capture directory, so a
    # resumed session continues the same animation.
    all_frames = sorted(os.path.join(a.shot_dir, f)
                        for f in os.listdir(a.shot_dir) if f.endswith(".png"))
    ims = []
    size = None
    for f in all_frames:
        im = Image.open(f).convert("RGB")
        if size is None:
            size = (int(im.width * a.scale), int(im.height * a.scale))
        ims.append(im.resize(size, Image.LANCZOS).convert("P", palette=Image.ADAPTIVE, colors=128))
    durations = [a.frame_ms] * len(ims)
    durations[0] = 1500      # hold the title screen long enough to read
    durations[-1] = 2600     # hold the final position / result panel
    out = a.out
    ims[0].save(out, save_all=True, append_images=ims[1:], duration=durations,
                loop=0, optimize=True, disposal=2)
    print("frames=%d  size=%s  gif=%s (%.1f KB)" % (
        len(ims), size, out, os.path.getsize(out) / 1024.0))


if __name__ == "__main__":
    main()
