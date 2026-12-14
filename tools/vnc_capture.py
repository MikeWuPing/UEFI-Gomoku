"""Minimal VNC framebuffer capture via RFB protocol (no external deps).

Usage: vnc_capture.py --host 127.0.0.1 --port 5901 --out shot.png [--wait 2]
Connects, negotiates RFB 3.8, requests framebuffer update, saves PNG.
"""
import argparse, socket, struct, sys, time

def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("VNC connection closed")
        buf += chunk
    return buf

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5901)
    ap.add_argument("--out", required=True)
    ap.add_argument("--wait", type=float, default=2.0)
    a = ap.parse_args()

    sock = socket.create_connection((a.host, a.port), timeout=10)
    # RFB version handshake
    server_ver = recv_exact(sock, 12)
    if not server_ver.startswith(b"RFB "):
        sys.exit("bad VNC greeting: %r" % server_ver)
    sock.sendall(b"RFB 003.008\n")

    # Security handshake: QEMU sends 1 byte count then that many type bytes.
    # For :1 with no auth, count=1, type=1 (None).
    count = sock.recv(1)[0]
    types = sock.recv(count)
    # Pick None (1) if available, else first
    chosen = 1 if 1 in types else types[0]
    sock.sendall(struct.pack("!B", chosen))
    # SecurityResult
    result = struct.unpack("!I", recv_exact(sock, 4))[0]
    if result != 0:
        sys.exit("VNC security failure: %d" % result)

    # ClientInit: shared flag = 1
    sock.sendall(struct.pack("!B", 1))
    # ServerInit: framebuffer width, height, pixel format, name
    hdr = recv_exact(sock, 4)  # width, height
    w, h = struct.unpack("!HH", hdr)
    # pixel format: 16 bytes (bpp, depth, big_endian, true_bits, r/g/b max/shift)
    pf = recv_exact(sock, 16)
    bpp = pf[0]
    depth = pf[1]
    big_endian = pf[2]
    # name length
    name_len = struct.unpack("!I", recv_exact(sock, 4))[0]
    name = recv_exact(sock, name_len)
    print(f"[vnc] {w}x{h} bpp={bpp} depth={depth} name={name!r}")

    # Wait for guest to render
    time.sleep(a.wait)

    # FramebufferUpdateRequest: incremental=0, x=0, y=0, w, h
    sock.sendall(struct.pack("!BBHHHH", 0, 0, 0, 0, w, h))

    # Read FramebufferUpdate response
    msg_type = struct.unpack("!B", recv_exact(sock, 1))[0]
    if msg_type != 0:
        sys.exit("expected FramebufferUpdate, got %d" % msg_type)
    padding = recv_exact(sock, 1)
    n_rects = struct.unpack("!H", recv_exact(sock, 2))[0]
    print(f"[vnc] {n_rects} rectangles")

    # Decode rectangles (assume Raw encoding, 32bpp RGB)
    img = bytearray(w * h * 3)
    for i in range(n_rects):
        rx, ry, rw, rh = struct.unpack("!HHHH", recv_exact(sock, 8))
        encoding = struct.unpack("!i", recv_exact(sock, 4))[0]
        if encoding != 0:  # Raw only
            sys.exit("unsupported encoding %d" % encoding)
        data = recv_exact(sock, rw * rh * 4)
        # Convert BGRA (little-endian) or RGBA to RGB
        endian = ">" if big_endian else "<"
        for y in range(rh):
            for x in range(rw):
                off = (y * rw + x) * 4
                if bpp == 32:
                    # Assume 0xAARRGGBB or 0xRRGGBBAA depending on endian
                    px = struct.unpack_from(endian + "I", data, off)[0]
                    r = (px >> 16) & 0xFF
                    g = (px >> 8) & 0xFF
                    b = px & 0xFF
                elif bpp == 16:
                    px = struct.unpack_from(endian + "H", data, off)[0]
                    # 5-6-5
                    r = ((px >> 11) & 0x1F) << 3
                    g = ((px >> 5) & 0x3F) << 2
                    b = (px & 0x1F) << 3
                else:
                    sys.exit("unsupported bpp %d" % bpp)
                dst = ((ry + y) * w + (rx + x)) * 3
                img[dst] = r
                img[dst+1] = g
                img[dst+2] = b

    # Save PNG
    from PIL import Image
    im = Image.frombytes("RGB", (w, h), bytes(img))
    im.save(a.out)
    print(f"[vnc] saved {a.out}")
    sock.close()

if __name__ == "__main__":
    main()