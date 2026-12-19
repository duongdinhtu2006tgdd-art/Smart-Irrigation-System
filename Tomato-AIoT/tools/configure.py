"""Local-only setup. Do not commit generated Wi-Fi credentials or keys."""
import getpass
import json
import ipaddress
import os
import secrets
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def configure(ssid, password, host):
    ip = ipaddress.IPv4Address(host)
    if ip.is_multicast or ip.is_loopback or ip.is_unspecified:
        raise ValueError("Dùng IP LAN của máy chạy web.")
    if not 1 <= len(ssid.encode()) <= 32 or len(password.encode()) > 63:
        raise ValueError("Kiểm tra tên mạng và mật khẩu.")
    os.umask(0o077)
    keyfile = ROOT / "server" / "keys.json"
    if keyfile.exists():
        keys = json.loads(keyfile.read_text(encoding="utf-8"))
    else:
        keys = dict(device=secrets.token_hex(32), operator=secrets.token_urlsafe(18))
        keyfile.write_text(json.dumps(keys, indent=2), encoding="utf-8")
    path = ROOT / "include" / "local.h"
    values = dict(WIFI_NAME=ssid, WIFI_PASSWORD=password,
                  WS_URI=f"ws://{ip}:8080/device", DEVICE_SECRET=keys["device"])
    path.write_text("#pragma once\n" + "".join(
        f"#define {k} {json.dumps(v, ensure_ascii=False)}\n" for k, v in values.items()
    ), encoding="utf-8")
    print(f"Đã tạo local.h. Web tại http://{ip}:8080")
    print("Mã đăng nhập nằm trong server/keys.json, trường operator.")


if __name__ == "__main__":
    configure(input("Tên Wi-Fi 2.4 GHz > "), getpass.getpass("Mật khẩu > "),
              input("IPv4 của máy chủ trong mạng LAN > ").strip())
