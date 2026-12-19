"""Single-pot LAN server. Never makes an automatic irrigation decision."""
import asyncio
import csv
from datetime import datetime, timedelta, timezone
import hashlib
import hmac
import io
import json
import math
from pathlib import Path
import secrets
import sqlite3
import time
from aiohttp import web, WSMsgType

BASE = Path(__file__).resolve().parent
VN = timezone(timedelta(hours=7))


def pack(data, key, nonce):
    body = json.dumps(data, separators=(",", ":"), ensure_ascii=True, allow_nan=False)
    mac = hmac.new(key.encode(), (nonce + body).encode(), hashlib.sha256).hexdigest()
    return {"payload": body, "mac": mac}


def unpack(envelope, key, nonce):
    body = envelope["payload"]
    tag = hmac.new(key.encode(), (nonce + body).encode(), hashlib.sha256).hexdigest()
    if not hmac.compare_digest(tag, envelope["mac"]):
        raise ValueError("bad signature")
    data = json.loads(body)
    if not isinstance(data, dict):
        raise ValueError("invalid document")
    return data


def date_vn(ts):
    return datetime.fromtimestamp(ts, VN).isoformat(timespec="seconds") if ts else ""


class Hub:
    def __init__(self, keys, filename):
        self.keys = keys
        self.db = sqlite3.connect(filename)
        self.db.executescript("""
        PRAGMA journal_mode=WAL;
        CREATE TABLE IF NOT EXISTS samples(at REAL, data TEXT);
        CREATE TABLE IF NOT EXISTS runs(
            id TEXT PRIMARY KEY, rev INTEGER, started REAL, received REAL, data TEXT);
        CREATE INDEX IF NOT EXISTS by_start ON runs(started);
        """)
        self.clients = set()
        self.board = self.last = None
        self.nonce = ""
        self.seen = self.serial = 0
        self.ready = False
        self.wait = None
        self.ack = None

    def live(self):
        return (self.board is not None and not self.board.closed and self.last is not None
                and time.monotonic() - self.seen < 4)

    def record(self, data):
        ident, rev = data["id"], data["revision"]
        assert_valid = (isinstance(ident, str) and len(ident) == 20 and
                        all(c in "0123456789abcdef" for c in ident)
                        and rev in (1, 2) and data["source"] in ("MANUAL", "AUTO")
                        and math.isfinite(data["actual_ml"]) and data["actual_ml"] >= 0)
        if not assert_valid:
            raise ValueError("invalid record")
        now = time.time()
        # If a previous boot has no trustworthy wall clock, retain unknown time.
        age = data.get("age_ms")
        started = now - age / 1000 if age is not None else None
        with self.db:
            self.db.execute("""
              INSERT INTO runs VALUES (?,?,?,?,?)
              ON CONFLICT(id) DO UPDATE SET rev=excluded.rev,
                started=COALESCE(runs.started,excluded.started),
                data=excluded.data
              WHERE excluded.rev > runs.rev""",
              (ident, rev, started, now, json.dumps(data)))

    def history(self):
        midnight = datetime.now(VN).replace(hour=0, minute=0, second=0, microsecond=0).timestamp()
        total = sum(json.loads(row[0])["actual_ml"] for row in self.db.execute(
            "SELECT data FROM runs WHERE started >= ? AND started < ?",
            (midnight, midnight + 86400)))
        rows = [dict(json.loads(body), started=date_vn(start), received=date_vn(receipt))
                for start, receipt, body in self.db.execute(
                    "SELECT started,received,data FROM runs ORDER BY COALESCE(started,received) DESC LIMIT 50")]
        return {"type": "history", "runs": rows, "today_ml": total}

    def current(self):
        return {"type": "view", "online": self.live(),
                "state": self.last if self.live() else None, "ack": self.ack}

    async def broadcast(self, obj):
        for sock in list(self.clients):
            try:
                await asyncio.wait_for(sock.send_json(obj), 0.4)
            except (asyncio.TimeoutError, ConnectionError, RuntimeError):
                self.clients.discard(sock)

    async def monitor(self, _app):
        day = datetime.now(VN).date()
        while True:
            await asyncio.sleep(1)
            if self.wait and self.wait[1] < time.monotonic():
                self.ack = {"id": self.wait[0], "result": "UNKNOWN"}
                self.wait = None
            if self.live() != self.ready or not self.wait:
                self.ready = self.live()
                if self.clients:
                    await self.broadcast(self.current())
            if datetime.now(VN).date() != day:
                day = datetime.now(VN).date()
                await self.broadcast(self.history())

    async def device(self, req):
        sock = web.WebSocketResponse(heartbeat=12, max_msg_size=4096)
        await sock.prepare(req)
        nonce = secrets.token_hex(16)
        await sock.send_json({"challenge": nonce})
        new = True
        try:
            async for packet in sock:
                if packet.type != WSMsgType.TEXT:
                    break
                data = unpack(packet.json(), self.keys["device"], nonce)
                if new:
                    if data.get("type") != "state" or not data.get("link"):
                        break
                    old = self.board
                    self.board, self.nonce, self.serial, self.wait = sock, nonce, 0, None
                    self.last, self.ack = None, None
                    new = False
                    if old is not None:
                        await old.close()
                if self.board is not sock or (self.last and data["link"] != self.last["link"]):
                    break
                if data["type"] == "state":
                    if self.last and data["ms"] < self.last["ms"]:
                        break
                    if not self.last or data.get("sample") != self.last.get("sample"):
                        with self.db:
                            self.db.execute("INSERT INTO samples VALUES (?,?)", (time.time(), json.dumps(data)))
                    self.last = data
                    self.seen = time.monotonic()
                    await self.broadcast(self.current())
                elif data["type"] == "run":
                    self.record(data)
                    if data["revision"] == 2:
                        got = {"op": "stored", "id": data["id"], "revision": 2, "link": data["link"]}
                        await sock.send_json(pack(got, self.keys["device"], nonce))
                    await self.broadcast(self.history())
                elif data["type"] == "ack" and self.wait and self.wait[0] == data["id"]:
                    self.wait, self.ack = None, data
                    await self.broadcast(self.current())
        except (KeyError, TypeError, ValueError, ConnectionError, OverflowError):
            pass
        finally:
            if self.board is sock:
                self.board = self.last = None
                if self.wait:
                    self.ack = {"id": self.wait[0], "result": "UNKNOWN"}
                    self.wait = None
                await self.broadcast(self.current())
            await sock.close()
        return sock

    async def issue(self, message):
        if not self.live():
            return "OFFLINE"
        op = message.get("op")
        if op not in ("water", "stop"):
            return "INVALID"
        ml = message.get("ml", 0)
        if op == "water":
            if self.wait:
                return "PENDING"
            if type(ml) is not int or not 0 < ml <= self.last["limit_ml"]:
                return "VOLUME"
            if self.last["phase"] != "IDLE" or self.last["mode"] == "OFF" or self.last["wait_s"]:
                return "BUSY"
        self.serial += 1
        data = {"op": op, "ml": ml, "id": self.serial, "link": self.last["link"],
                "until_ms": self.last["ms"] + 8000}
        ident = f'{data["link"]:08x}-{self.serial}'
        self.wait = (ident, time.monotonic() + 9)
        self.ack = {"id": ident, "result": "WAIT"}
        try:
            await self.board.send_json(pack(data, self.keys["device"], self.nonce))
        except (ConnectionError, RuntimeError):
            self.wait = None
            self.ack = {"id": ident, "result": "UNKNOWN"}
            return "UNKNOWN"
        await self.broadcast(self.current())
        return None

    async def ui(self, req):
        sock = web.WebSocketResponse(heartbeat=12, max_msg_size=512)
        await sock.prepare(req)
        try:
            auth = await sock.receive_json(timeout=10)
            if not isinstance(auth, dict) or not hmac.compare_digest(auth.get("token", ""), self.keys["operator"]):
                await sock.close(code=4003)
                return sock
            self.clients.add(sock)
            await sock.send_json(self.current())
            await sock.send_json(self.history())
            async for packet in sock:
                if packet.type != WSMsgType.TEXT:
                    break
                obj = packet.json()
                if not isinstance(obj, dict):
                    break
                result = await self.issue(obj)
                if result:
                    await sock.send_json({"type":"rejected", "result":result})
        except (TypeError, ValueError, KeyError, ConnectionError, asyncio.TimeoutError):
            pass
        finally:
            self.clients.discard(sock)
            await sock.close()
        return sock

    async def export(self, req):
        if not hmac.compare_digest(req.headers.get("Authorization",""), "Bearer "+self.keys["operator"]):
            raise web.HTTPUnauthorized()
        kind = req.match_info["kind"]
        if kind == "runs":
            cols = "id source cmd target_ml actual_ml pulses k before after raw_before raw_after duration_ms reason partial revision".split()
            q = "SELECT started,received,data FROM runs ORDER BY received"
        elif kind == "samples":
            cols = "soil raw span lpm relay phase mode fault run_id".split()
            q = "SELECT at,at,data FROM samples ORDER BY at"
        else:
            raise web.HTTPNotFound()
        cols += "temperature rh ai_valid stage green ripe ripe_pct ai_seq ai_age_ms".split()
        stream = io.StringIO()
        writer = csv.writer(stream)
        writer.writerow(["time_vn","received_vn",*cols])
        for begin, receipt, raw in self.db.execute(q):
            v = json.loads(raw)
            writer.writerow([date_vn(begin), date_vn(receipt), *[v.get(k) for k in cols]])
        return web.Response(body=stream.getvalue().encode("utf-8-sig"), content_type="text/csv")


async def home(_req):
    return web.FileResponse(BASE / "index.html")


def application(hub):
    app = web.Application()
    app.add_routes([web.get("/", home), web.get("/device", hub.device),
                    web.get("/ui", hub.ui), web.get("/{kind}.csv",hub.export)])

    async def background(app):
        job = asyncio.create_task(hub.monitor(app))
        yield
        job.cancel()
        await asyncio.gather(job, return_exceptions=True)
        hub.db.close()
    app.cleanup_ctx.append(background)
    return app


if __name__ == "__main__":
    path = BASE / "keys.json"
    if not path.exists():
        raise SystemExit("Chạy python tools/configure.py từ thư mục gốc trước.")
    service = Hub(json.loads(path.read_text(encoding="utf-8")), BASE / "tomato.db")
    web.run_app(application(service), host="0.0.0.0", port=8080)
