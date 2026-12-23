"""Test the AI region against a disposable editor and a running Blender MCP.
Usage: agent_editor_smoke.py CDP_PORT EDITOR_PID.
Set BLENDER_PORT and ZL_BLENDER_MCP_COMMAND if using a separate QA instance.
"""
import json
import sys
import time
from pathlib import Path
from playwright.sync_api import expect, sync_playwright

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "app" / "blender"))
from zl_editor_mcp import call, discover, dispatch

port, pid = map(int, sys.argv[1:3])

def tool(name, **arguments):
    reply = dispatch({"method":"tools/call","params":{"name":name,"arguments":arguments}}, pid)
    assert not reply.get("isError"), reply
    return json.loads(reply["content"][0]["text"])

with sync_playwright() as pw:
    browser = pw.chromium.connect_over_cdp(f"http://127.0.0.1:{port}")
    page = browser.contexts[0].pages[0]
    page.on("dialog",lambda dialog:dialog.accept())
    errors = []
    page.on("pageerror",lambda error:errors.append(str(error)))
    tab = lambda key:page.locator(f'[data-tab="{key}"]').click()
    btn = lambda name:page.get_by_role("button",name=name,exact=True)
    tab("settings")
    btn("新規").click()
    expect(page.locator("#stats")).to_contain_text("道路 0")
    page.locator("#top-view").click()
    tab("agent")
    btn("ローカル API を開始").click()
    expect(btn("ローカル API を停止")).to_be_visible()
    assert not call(discover(pid),"/v1/context")
    btn("範囲を指定").click()
    area = page.locator("#viewport").bounding_box()
    page.mouse.click(area["width"]*.27,area["height"]*.22)
    page.mouse.click(area["width"]*.73,area["height"]*.62)
    context = None
    for _ in range(20):
        context = tool("get_generation_region")
        if context["scope"]:
            break
        time.sleep(.15)
    assert context["scope"],context
    region = context["region"]
    x,z = ((region[k+"0"]+region[k+"1"])/2 for k in ("x","z"))
    y = region["height"]+.6
    tags = {k:context[k] for k in ("scope","revision")}
    area_height = region["z1"]-region["z0"]
    area_width = region["x1"]-region["x0"]
    span = min(area_height,area_width)*.25
    assert span>5, region
    geometry = tool("generate_road_terrain",**tags,
        roads=[{"control":[[x-span,y,z],[x+span,y,z]]},{"control":[[x,y,z],[x,y,z+span]]}],
        terrain=[[[x-span,y-.12,z-span],[x+span,y-.12,z-span],
            [x+span,y-.3,z+span],[x,y-.2,z+span*.5],[x-span,y-.12,z+span]]])
    assert geometry["state"]=="applied" and geometry["roads"]==2 and geometry["terrain"]==1,geometry
    expect(page.locator("#stats")).to_contain_text("道路 3")
    invalid = dispatch({"method":"tools/call","params":{"name":"generate_buildings","arguments":tags}},pid)
    assert invalid.get("isError"), invalid
    tags["revision"] = tool("get_generation_region")["revision"]
    png = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+kz1cAAAAASUVORK5CYII="
    build = tool("generate_buildings",**tags,count=1,prompt="レンガの小さな店",width=5,depth=4,floors=2,seed=318,
        positions=[[x-span,y-.12,z-span*.8]],image="data:image/png;base64,"+png)
    assert len(build["buildings"])==1,build
    expect(page.locator("#stats")).to_contain_text("配置物 1")
    tab("junctions")
    screen_x=area["width"]*.5
    screen_y=area["height"]*.42
    page.mouse.click(screen_x,screen_y)
    expect(page.get_by_label("横断歩道を標準表示")).to_be_visible()
    page.get_by_label("横断歩道を標準表示").check()
    page.get_by_label("既定の交通制御").select_option("signal")
    expect(page.get_by_label("既定の交通制御")).to_have_value("signal")
    page.screenshot(path=str(Path(__import__("tempfile").gettempdir())/"zl-mcp-junction.png"))
    page.keyboard.press("v")
    tab("terrain")
    page.locator('[data-asset="groundPatch"]').click()
    page.get_by_label("輪郭の指定").select_option("line")
    page.mouse.click(area["width"]*.11,area["height"]*.12)
    page.mouse.click(area["width"]*.21,area["height"]*.15)
    page.mouse.click(area["width"]*.18,area["height"]*.28)
    btn("輪郭を閉じて造成").click()
    expect(page.locator("#floating-properties h2")).to_have_text("造成地形メッシュ")
    xyz = page.get_by_label("高さ",exact=True)
    xyz.fill("13")
    xyz.press("Enter")
    expect(xyz).to_have_value("13.00")
    turn = page.get_by_label("回転 Y °",exact=True)
    turn.fill("45")
    turn.press("Enter")
    btn("地面を削除").click()
    expect(page.locator("#floating-properties h2")).to_have_count(0)
    tab("agent")
    btn("ローカル API を停止").click()
    assert not errors,errors
    print("Blender MCP region import, stale revision rejection, reference-image building, junction settings and terrain edit passed.")
