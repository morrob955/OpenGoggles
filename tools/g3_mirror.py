"""Live screen mirror client for the G3 display-hook mirror server.

The hook (mod_display_hook) listens on 127.0.0.1:5900 inside the goggles.
Forward it over USB first:

    adb forward tcp:5900 tcp:5900

Wire protocol (all little-endian, packed):
  request  (12 B): u32 magic 0x4E334741 ("AG3N"), u16 flags (bit0 = half-res
                   960x540), u16 max_fps (1..60), u16 quality (30..95), u16 rsvd
  frame    (32 B hdr + JPEG): u32 magic, u32 seq, u32 width, u32 height,
                   u32 jpeg_len, u32 encode_us, u32 push_count, u32 flags

Usage:
    python -I tools/g3_mirror.py <out.jpg> [--frames N] [--half] [--fps F] [--q Q]

Writes each received frame to <out> (overwritten; the LAST frame is kept on
disk after --frames, so mid-blit tears from earlier frames do not matter).
"""
import socket
import struct
import sys
import time

MAGIC = 0x4E334741
REQ_FMT = "<IHHHH"
HDR_FMT = "<IIIIIIII"


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("mirror closed after %d/%d bytes" % (len(buf), n))
        buf += chunk
    return buf


def main():
    out = sys.argv[1]
    frames_wanted = 1
    flags = 0
    fps = 30
    quality = 95
    i = 2
    while i < len(sys.argv):
        a = sys.argv[i]
        if a == "--frames":
            frames_wanted = int(sys.argv[i + 1]); i += 2
        elif a == "--half":
            flags |= 1; i += 1
        elif a == "--fps":
            fps = int(sys.argv[i + 1]); i += 2
        elif a == "--q":
            quality = int(sys.argv[i + 1]); i += 2
        else:
            raise SystemExit("unknown arg " + a)

    s = socket.create_connection(("127.0.0.1", 5900), timeout=10)
    s.settimeout(10)
    s.sendall(struct.pack(REQ_FMT, MAGIC, flags, fps, quality, 0))
    got = 0
    last = None
    t0 = time.time()
    while got < frames_wanted and time.time() - t0 < 15:
        hdr = recv_exact(s, struct.calcsize(HDR_FMT))
        magic, seq, w, h, jlen, enc_us, pushes, fflags = struct.unpack(HDR_FMT, hdr)
        if magic != MAGIC:
            raise SystemExit("bad mirror magic %08x" % magic)
        jpeg = recv_exact(s, jlen)
        got += 1
        print("frame seq=%d %dx%d jpeg=%dB enc=%dus pushes=%d flags=%d"
              % (seq, w, h, jlen, enc_us, pushes, fflags))
        if jlen > 0:
            last = jpeg
        if got < frames_wanted:
            time.sleep(0.4)
    s.close()
    if last is None:
        raise SystemExit("no JPEG frame received")
    with open(out, "wb") as f:
        f.write(last)
    print("wrote %s (%d bytes)" % (out, len(last)))


if __name__ == "__main__":
    main()