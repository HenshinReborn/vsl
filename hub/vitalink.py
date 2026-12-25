#!/usr/bin/env python3
"""Passes Steam Remote Play between a PS Vita on Tailscale and a PC at home.

Run it on an always-on computer that is in your tailnet and can reach the PC.

  vitalink.py --tailnet --pc IP       the normal way: only accept Tailscale devices
  vitalink.py --pc IP                 use the first device that searches
  vitalink.py --pc IP VITA_IP         only accept the Vita at this address
  vitalink.py --test IP               ask IP if Steam answers, then exit
"""
import argparse, collections, ipaddress, select, socket, sys, time

ap = argparse.ArgumentParser()
ap.add_argument("vita", nargs="?")
ap.add_argument("--pc", metavar="IP", help="address of the PC that runs Steam")
ap.add_argument("--tailnet", action="store_true")
ap.add_argument("--test", metavar="IP")
args = ap.parse_args()
if not args.pc and not args.test:
    ap.error("--pc is required: the address of the PC that runs Steam")
PC = args.pc
TAILNET = ipaddress.ip_network("100.64.0.0/10")
CONTROL = 27036
MAGIC = b"\xff\xff\xff\xff\x21\x4c\x5f\xa0"
STREAMING_RESPONSE = 6
vita = args.vita

listeners = {}   # port -> socket facing the Vita
port_of = {}     # listener socket -> port
up = {}          # (vita address, port) -> socket facing the PC
back = {}        # PC socket -> (listener, vita address)
used = {}        # PC socket -> last time used

# A full picture arrives as one burst of 100 packets or more, faster than Wi-Fi
# and the Vita can take it. Small frames pass at once, the rest is spread out.
RATE = 25e6 / 8      # bytes per second
BURST = 40000        # bytes that may go out at once
waiting = collections.deque()    # (socket, data, address)
budget, budget_at = float(BURST), time.monotonic()


def flush():
    """Send what the budget allows. Returns seconds until more may go, or None."""
    global budget, budget_at
    while waiting:
        now = time.monotonic()
        budget = min(BURST, budget + (now - budget_at) * RATE)
        budget_at = now
        out, data, who = waiting[0]
        if budget < len(data):
            return (len(data) - budget) / RATE
        waiting.popleft()
        budget -= len(data)
        try:
            out.sendto(data, who)
        except OSError:
            pass
    return None


def fields(b):
    """Yield (number, value) from a protobuf message."""
    i = 0

    def varint():
        nonlocal i
        n = s = 0
        while True:
            c = b[i]
            i += 1
            n |= (c & 127) << s
            s += 7
            if c < 128:
                return n
    while i < len(b):
        key = varint()
        kind = key & 7
        if kind == 0:
            v = varint()
        elif kind == 2:
            size = varint()
            v = b[i:i + size]
            i += size
        elif kind in (1, 5):
            size = 8 if kind == 1 else 4
            v = b[i:i + size]
            i += size
        else:
            return
        yield key >> 3, v


def stream_port(d):
    """Port in a 'stream is ready' reply, or None."""
    try:
        if d[:8] != MAGIC:
            return None
        n = int.from_bytes(d[8:12], "little")
        if dict(fields(d[12:12 + n])).get(2, 0) != STREAMING_RESPONSE:
            return None
        body = d[12 + n:]
        n = int.from_bytes(body[:4], "little")
        p = dict(fields(body[4:4 + n])).get(PORT_FIELD)
        return p if p and 1024 <= p <= 65535 else None
    except (IndexError, ValueError):
        return None


PORT_FIELD = 3


def listen(port):
    if port in listeners:
        return
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
    try:
        s.bind(("0.0.0.0", port))
    except OSError as e:
        s.close()
        sys.exit(f"Port {port} is busy ({e}). Close Steam or any other streaming "
                 "app on this computer, then try again.")
    s.setblocking(False)
    listeners[port] = s
    port_of[s] = port


def to_pc(addr, port):
    key = (addr, port)
    if key not in up:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
        s.connect((PC, port))
        s.setblocking(False)
        up[key] = s
        back[s] = (listeners[port], addr)
    used[up[key]] = time.time()
    return up[key]


def tidy():
    now = time.time()
    for key, s in list(up.items()):
        if now - used[s] > 120:
            del up[key], back[s], used[s]
            s.close()


def test(ip):
    """Send one Steam search packet a second for 5 seconds."""
    head = b"\x08\xb9\xe0\x9a\x31\x10\x00"      # client id, type: search
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(1)
    for n in range(5):
        body = bytes([8, n])
        try:
            s.sendto(MAGIC + len(head).to_bytes(4, "little") + head
                     + len(body).to_bytes(4, "little") + body, (ip, CONTROL))
            data, addr = s.recvfrom(65535)
        except socket.timeout:
            continue
        except OSError as e:
            sys.exit(f"{ip}: can't reach it ({e.strerror})")
        if data[:8] == MAGIC:
            sys.exit(f"{ip}: YES, Steam answered from {addr[0]}")
    sys.exit(f"{ip}: NO answer from Steam")


if args.test:
    test(args.test)

listen(CONTROL)
print(f"Bridge running to {PC}. Open VSL on the Vita now. Ctrl+C stops it.")
seen, answered, total, last, warned = set(), False, 0, time.time(), 0
try:
    while True:
        pause = flush()
        ready, _, _ = select.select(list(port_of) + list(back), [], [],
                                    5 if pause is None else pause)
        for s in ready:
            for _ in range(64):
                if s.fileno() < 0:
                    break
                try:
                    data, addr = s.recvfrom(65535)
                except (BlockingIOError, InterruptedError):
                    break
                except OSError as e:
                    if time.time() - warned > 5:
                        print(f"  The PC isn't answering ({e.strerror}). "
                              "Is it on, with Steam open?")
                        warned = time.time()
                    break
                if s in port_of:
                    if data[:8] != MAGIC and port_of[s] == CONTROL:
                        continue
                    if args.tailnet and \
                            ipaddress.ip_address(addr[0]) not in TAILNET:
                        continue
                    if vita is None:
                        vita = addr[0]
                    if addr[0] not in seen:
                        seen.add(addr[0])
                        ok = "using it" if addr[0] == vita else "ignored"
                        print(f"  Search from {addr[0]}: {ok}")
                    if addr[0] != vita:
                        continue
                    try:
                        to_pc(addr, port_of[s]).send(data)
                    except OSError as e:
                        if time.time() - warned > 5:
                            print(f"  Can't reach the PC ({e.strerror}). "
                                  "Is --pc right?")
                            warned = time.time()
                else:
                    if not answered:
                        answered = True
                        print("  Steam answered. The PC should show on the Vita.")
                    out, who = back[s]
                    used[s] = time.time()
                    if port_of[out] == CONTROL:
                        p = stream_port(data)
                        if p and p not in listeners:
                            listen(p)
                            print(f"  Stream starting on port {p}")
                    else:
                        total += len(data)
                    waiting.append((out, data, who))
        now = time.time()
        if now - last >= 5:
            if total:
                print(f"  Streaming {total * 8 / (now - last) / 1e6:.1f} Mbps")
            total, last = 0, now
            tidy()
except KeyboardInterrupt:
    print("\nStopped.")
