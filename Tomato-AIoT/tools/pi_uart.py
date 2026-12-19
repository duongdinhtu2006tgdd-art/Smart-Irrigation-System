"""UART bridge after classification. No image/model dependency for testing."""
import argparse
import json
import time


def frame(seq, green=0, ripe=0, *, good=True, no_fruit_confirmed=False):
    if any(type(v) is not int or not 0 <= v <= 10000 for v in (green, ripe)):
        raise ValueError("Invalid counts")
    count = green + ripe
    row = dict(seq=seq & 0xffffffff, valid=False, stage=None)
    if good and (count or no_fruit_confirmed):
        stage = 2 if ripe else 1 if green else 0
        row.update(valid=True, stage=stage, green=green, ripe=ripe,
                   ripe_pct=round(100 * ripe / count, 1) if count else None)
    return (json.dumps(row, separators=(",", ":")) + "\n").encode("ascii")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Send test frames using a Pi or a USB UART adapter.")
    parser.add_argument("--port", help="Leave empty to print without sending")
    args = parser.parse_args()
    port = None
    if args.port:
        import serial
        port = serial.Serial(args.port, 115200, timeout=1)
    try:
        for i, kw in enumerate([{}, {"no_fruit_confirmed": True}, {"green": 3},
                                {"green": 2, "ripe": 1}, {"good": False}]):
            data = frame(i+1, **kw)
            print(data.decode().strip())
            if port:
                port.write(data)
                time.sleep(4)
    finally:
        if port:
            port.close()
