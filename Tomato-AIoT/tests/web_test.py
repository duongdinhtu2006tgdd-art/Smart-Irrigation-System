"""Use local loopback with a synthetic ESP32, an operator and an in-memory SQLite DB."""
import asyncio
import json
import sys
import os
import time
from pathlib import Path
from aiohttp import ClientSession, WSMsgType
from aiohttp.test_utils import TestServer
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "server"))
from app import Hub, application, pack, unpack

KEY = "device-for-local-integration-test-only"
TOKEN = "fake-operator"
link = 4294967295

def state(ms, **changes):
    data = dict(type="state",link=link, ms=ms, phase="IDLE",soil=28.2,raw=2650,span=37,
                temperature=30.2,rh=63.4,stage=2,ai_valid=True,green=2,ripe=1,ripe_pct=33.3,
                mode="AUTO",threshold=35,dose_ml=100,limit_ml=250,wait_s=0,relay=False,
                flow_confirmed=False,target_ml=0,actual_ml=0,lpm=0,offline_pending=0,
                lost_records=0, sample=ms//2000,fault="NONE")
    data.update(changes)
    return data

async def until(sock,test):
    for _ in range(20):
        packet = await asyncio.wait_for(sock.receive_json(),3)
        if test(packet):
            return packet
    raise AssertionError("No matching message")

async def main(ui_test):
    hub = Hub(dict(device=KEY,operator=TOKEN),":memory:")
    server = TestServer(application(hub))
    await server.start_server()
    addr = str(server.make_url("/")).rstrip("/")
    try:
        Path("tests/bin").mkdir(exist_ok=True)
        async with ClientSession() as client:
            async def connect():
                board=await client.ws_connect(addr+"/device")
                nonce=(await board.receive_json())["challenge"]
                await board.send_json(pack(state(10000),KEY,nonce))
                return board,nonce
            async def operator():
                ws = await client.ws_connect(addr+"/ui")
                await ws.send_json({"token":TOKEN})
                return ws
            bad=await client.ws_connect(addr+"/ui")
            await bad.send_json(dict(token="wrong"))
            assert (await bad.receive()).type==WSMsgType.CLOSE
            assert (await client.get(addr+"/runs.csv")).status==401
            bad_board=await client.ws_connect(addr+"/device")
            hello=await bad_board.receive_json()
            await bad_board.send_json(pack(state(1),"wrong",hello["challenge"]))
            assert (await bad_board.receive()).type==WSMsgType.CLOSE
            ws=await operator()
            assert not (await ws.receive_json())["online"]
            await ws.send_json({"op":"water","ml":90})
            await until(ws,lambda p:p.get("result")=="OFFLINE")
            board,nonce=await connect()
            await until(ws,lambda p:p.get("online"))
            for invalid in [0, 251, True, 1.5, "50"]:
                await ws.send_json(dict(op="water",ml=invalid))
                await until(ws,lambda p:p.get("result")=="VOLUME")
            await ws.send_json(dict(op="water",ml=50))
            cmd=unpack(await board.receive_json(),KEY,nonce)
            assert cmd==dict(op="water",ml=50,id=1,link=link,until_ms=18000)
            await ws.send_json(dict(op="water",ml=50))
            await until(ws,lambda p:p.get("result")=="PENDING")
            await board.send_json(pack(dict(type="ack",id="ffffffff-1",link=link,result="ACCEPTED"),KEY,nonce))
            await until(ws,lambda p:(p.get("ack") or {}).get("result")=="ACCEPTED")
            await board.send_json(pack(state(12000,phase="RUN",flow_confirmed=True,relay=True),KEY,nonce))
            await until(ws,lambda p:(p.get("state") or {}).get("flow_confirmed"))
            await ws.send_json(dict(op="stop"))
            stop=unpack(await board.receive_json(),KEY,nonce)
            assert stop["op"]=="stop" and stop["id"]==2
            await board.close()
            await until(ws,lambda p:p.get("online") is False)
            board,n2=await connect()
            assert n2!=nonce
            await until(ws,lambda p:p.get("online"))
            assert not hub.wait
            row=dict(type="run",id="abcdef01234567891234",revision=1,before=28.2,after=None,
                     link=link,target_ml=50,actual_ml=49,source="MANUAL",reason="USER",stage=2,age_ms=0)
            await board.send_json(pack(row,KEY,n2))
            await until(ws,lambda p:p.get("today_ml")==49)
            row.update(revision=2,after=51.5)
            for _ in range(2):
                await board.send_json(pack(row,KEY,n2))
                reply=unpack(await board.receive_json(),KEY,n2)
                assert reply["op"]=="stored" and reply["id"]==row["id"]
            stale=dict(row,revision=1,after=None)
            await board.send_json(pack(stale,KEY,n2))
            await board.send_json(pack(dict(row,id="00000000000000000005",source="AUTO",reason="TARGET",target_ml=100,actual_ml=100,age_ms=3600000),KEY,n2))
            assert unpack(await board.receive_json(),KEY,n2)["op"]=="stored"
            await board.send_json(pack(dict(row,id="00000000000000000006",age_ms=None,actual_ml=41,partial=True,reason="REBOOT"),KEY,n2))
            assert unpack(await board.receive_json(),KEY,n2)["op"]=="stored"
            history=hub.history()
            assert history["today_ml"]==149 and len(history["runs"])==3
            assert all(r["after"]==51.5 for r in history["runs"])
            for file in ["samples","runs"]:
                result=await client.get(f"{addr}/{file}.csv",headers={"Authorization":"Bearer "+TOKEN})
                assert result.status==200 and "time_vn" in await result.text()
            print("PASS: authentication, offline rejection, volume validation, manual ACK, stop, reconnect")
            print("PASS: SQLite preview/final, no duplicate replay, both modes, unknown date, two CSV files")
            if ui_test:
                from playwright.async_api import async_playwright
                async def stream():
                    counter=12000
                    while True:
                        await board.send_json(pack(state(counter),KEY,n2))
                        counter += 1000
                        await asyncio.sleep(.8)
                task=asyncio.create_task(stream())
                async with async_playwright() as pw:
                    browser=await pw.chromium.launch(executable_path=os.getenv("CHROMIUM"),args=["--disable-gpu","--disable-software-rasterizer","--no-zygote","--disable-dev-shm-usage","--single-process"])
                    page=await browser.new_page(viewport={"width":1240,"height":900})
                    page.set_default_timeout(4500)
                    errors=[];page.on("pageerror",lambda x:errors.append(str(x)))
                    await page.goto(addr)
                    await page.fill("#key",TOKEN)
                    await page.click("form#login button")
                    await page.wait_for_selector("#rows tr")
                    assert await page.locator("#rows tr").count()==3
                    assert "149" in await page.inner_text("#total")
                    await page.screenshot(path="tests/bin/web-desktop.png")
                    await page.set_viewport_size({"width":390,"height":850})
                    await page.screenshot(path="tests/bin/web-phone.png",full_page=True)
                    assert await page.evaluate("document.body.scrollWidth<=390")
                    await page.fill("#ml","55")
                    await page.click("#start")
                    msg=unpack(await asyncio.wait_for(board.receive_json(),2),KEY,n2)
                    assert msg["ml"]==55
                    task.cancel()
                    await board.send_json(pack(state(50000,phase="RUN",relay=True),KEY,n2))
                    await page.get_by_text("Đang chờ xung nước",exact=True).wait_for()
                    await board.send_json(pack(state(51000,phase="RUN",relay=True,flow_confirmed=True),KEY,n2))
                    await page.get_by_text("Đang tưới",exact=True).wait_for()
                    await page.click("#stop")
                    assert unpack(await asyncio.wait_for(board.receive_json(),2),KEY,n2)["op"]=="stop"
                    assert not errors,errors
                    await browser.close()
                task.cancel()
                await asyncio.gather(task,return_exceptions=True)
                print("PASS: Chromium desktop + mobile, UI command and flow confirmation, stop button")
            await ws.close()
            await board.close()
    finally:
        await server.close()

if __name__=="__main__":
    asyncio.run(main("--browser" in sys.argv))
