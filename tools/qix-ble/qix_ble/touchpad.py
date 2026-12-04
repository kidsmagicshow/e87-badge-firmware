"""Touch pad for the Display screen: receive finger strokes and recognise digits.

The badge (firmware with BD_EV_TOUCH) sends every finger point while the
Display screen is open. This client groups strokes into one character (a pause
ends it) and recognises it with the $P point-cloud recogniser against templates
written by the user. Templates are personal data: they live outside the repo.

Run:  python -m qix_ble.touchpad ADDRESS train            # write each digit 3 times
      python -m qix_ble.touchpad ADDRESS run [--show]     # print recognised digits
"""
from __future__ import annotations
import argparse
import json
import math
import queue
import struct
import sys
import time
from pathlib import Path

from qix_ble.errors import QixError

REPLY, EV_TOUCH = 0x91, 0x20
DOWN, MOVE, UP = 0, 1, 2
N_POINTS = 32
DEFAULT_TEMPLATES = Path.home() / ".e87-touch-templates.json"


# ---------- $P point-cloud recogniser (Vatavu, Anthony, Wobbrock 2012) ----------

def _path_length(points):
    return sum(math.dist(a[:2], b[:2]) for a, b in zip(points, points[1:]) if a[2] == b[2])


def _resample(points, n=N_POINTS):
    """Points (x, y, stroke) -> n points evenly spaced along the strokes."""
    interval = _path_length(points) / (n - 1)
    if interval == 0:
        return [(points[0][0], points[0][1], 0)] * n
    pts = list(points)
    out = [pts[0]]
    acc = 0.0
    i = 1
    while i < len(pts):
        a, b = pts[i - 1], pts[i]
        if a[2] == b[2]:
            d = math.dist(a[:2], b[:2])
            if acc + d >= interval and d > 0:
                t = (interval - acc) / d
                q = (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]), a[2])
                out.append(q)
                pts.insert(i, q)
                acc = 0.0
            else:
                acc += d
        i += 1
    while len(out) < n:
        out.append(pts[-1])
    return out[:n]


def normalize(points):
    """Resample, scale to a unit box (keeping aspect) and move the centroid to 0,0."""
    pts = _resample(points)
    xs, ys = [p[0] for p in pts], [p[1] for p in pts]
    size = max(max(xs) - min(xs), max(ys) - min(ys)) or 1.0
    pts = [((p[0] - min(xs)) / size, (p[1] - min(ys)) / size) for p in pts]
    cx, cy = sum(p[0] for p in pts) / len(pts), sum(p[1] for p in pts) / len(pts)
    return [(x - cx, y - cy) for x, y in pts]


def _cloud_distance(a, b, start):
    n = len(a)
    matched = [False] * n
    total, i = 0.0, start
    weight = n
    while True:
        best, index = math.inf, -1
        for j in range(n):
            if not matched[j]:
                d = math.dist(a[i], b[j])
                if d < best:
                    best, index = d, j
        matched[index] = True
        total += (weight / n) * best
        weight -= 1
        i = (i + 1) % n
        if i == start:
            return total


def match(a, b):
    n = len(a)
    step = max(1, int(n ** 0.5))
    return min(min(_cloud_distance(a, b, i), _cloud_distance(b, a, i)) for i in range(0, n, step))


def recognise(points, templates):
    """-> (label, score) of the closest template, or (None, inf)."""
    if len(points) < 2 or not templates:
        return None, math.inf
    cloud = normalize(points)
    best = (None, math.inf)
    for label, cloud_t in templates:
        d = match(cloud, cloud_t)
        if d < best[1]:
            best = (label, d)
    return best


# ---------- badge events ----------

def parse_touch(payload):
    """Badge event payload -> (seq, kind, x, y) or None for other frames."""
    if len(payload) != 11 or payload[:2] != b"BD" or payload[3] != EV_TOUCH:
        return None
    seq, kind, x, y = struct.unpack("<HBHH", payload[4:11])
    return seq, kind, x, y


class CharacterReader:
    """Collects strokes; a pause of `gap` seconds after the finger lifts ends a character."""

    def __init__(self, transport, gap=0.8):
        self.transport, self.gap = transport, gap

    def read(self, timeout=None):
        points, stroke, down = [], 0, False
        deadline = None if timeout is None else time.monotonic() + timeout
        last_up = None
        while True:
            wait = 0.1
            try:
                frame = self.transport.recv_frame(timeout=wait)
            except queue.Empty:
                frame = None
            if frame is not None and frame.cmd == REPLY:
                event = parse_touch(frame.payload)
                if event:
                    _, kind, x, y = event
                    if kind == DOWN:
                        down, last_up = True, None
                        if points:
                            stroke += 1
                    if kind in (DOWN, MOVE) and down:
                        points.append((float(x), float(y), stroke))
                    elif kind == UP:
                        down, last_up = False, time.monotonic()
            now = time.monotonic()
            if points and not down and last_up and now - last_up >= self.gap:
                return points
            if deadline and now > deadline and not points:
                return None


def load_templates(path):
    if not path.exists():
        return []
    data = json.loads(path.read_text(encoding="utf8"))
    return [(t["label"], normalize([tuple(p) for p in t["points"]])) for t in data]


def train(reader, path, labels, repeats, client=None):
    from qix_ble.display import Card
    data = json.loads(path.read_text(encoding="utf8")) if path.exists() else []
    for label in labels:
        for k in range(repeats):
            print(f"Write  {label}  ({k + 1}/{repeats}) ...", flush=True)
            if client:  # prompt on the badge itself
                client.show(Card(title=f"WRITE {label}", body=f"{k + 1} / {repeats}", progress=None))
            points = reader.read()
            data.append({"label": label, "points": points})
            print("  ok")
            path.write_text(json.dumps(data), encoding="utf8")
    print(f"Saved {len(data)} templates to {path}")


def run(reader, client, templates, show):
    from qix_ble.display import Card
    text = ""
    print("Write digits on the badge. Ctrl+C to stop.", flush=True)
    while True:
        points = reader.read()
        label, score = recognise(points, templates)
        if label is None:
            continue
        text = (text + label)[-12:]
        print(f"{label}   (score {score:.2f})   all: {text}", flush=True)
        if show:
            client.show(Card(title=text, body="", progress=None))


def main(argv=None):
    parser = argparse.ArgumentParser(description="Touch pad digits from the badge Display screen")
    parser.add_argument("address", help="badge BLE address; never embedded in source")
    parser.add_argument("command", choices=("train", "run", "raw"))
    parser.add_argument("--templates", type=Path, default=DEFAULT_TEMPLATES)
    parser.add_argument("--labels", default="0123456789")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--gap", type=float, default=0.8, help="pause (s) that ends a character")
    parser.add_argument("--show", action="store_true", help="also show recognised digits on the badge")
    args = parser.parse_args(argv)
    try:
        from qix_ble.transport import QixTransport
        from qix_ble.display import DisplayClient
        with QixTransport(args.address) as transport:
            client = DisplayClient(transport)
            client.hello()  # proves the Display screen is open
            reader = CharacterReader(transport, gap=args.gap)
            if args.command == "raw":
                while True:
                    frame = transport.recv_frame(timeout=1.0)
                    if frame is not None and (event := parse_touch(frame.payload)):
                        print(event, flush=True)
            elif args.command == "train":
                train(reader, args.templates, args.labels, args.repeats, client)
            else:
                templates = load_templates(args.templates)
                if not templates:
                    print("No templates yet: run 'train' first", file=sys.stderr)
                    return 1
                run(reader, client, templates, args.show)
    except KeyboardInterrupt:
        return 0
    except (ValueError, QixError, RuntimeError, TimeoutError) as error:
        print(f"Touch pad: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
