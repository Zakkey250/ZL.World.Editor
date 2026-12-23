"""Exercise the running editor via its WebView2 CDP endpoint and native Windows dialogs.

Usage: desktop_smoke.py PORT APP_PID EMPTY_OUTPUT_DIR [W2C_INDEX]
Requires playwright in the test interpreter. Uses a disposable editor window.
"""
import ctypes
from ctypes import wintypes as W
import json
from pathlib import Path
import sys
import time
import zipfile
from playwright.sync_api import sync_playwright, expect

port, app_pid, out = int(sys.argv[1]), int(sys.argv[2]), Path(sys.argv[3]).resolve()
out.mkdir(parents=True,exist_ok=True)
user=ctypes.windll.user32
callback=ctypes.WINFUNCTYPE(W.BOOL,W.HWND,W.LPARAM)
user.SendMessageW.argtypes=[W.HWND,W.UINT,W.WPARAM,W.LPARAM]
def file_dialog(file):
    for _ in range(100):
        found=[]
        def inspect(hwnd,param):
            pid=W.DWORD()
            user.GetWindowThreadProcessId(hwnd,ctypes.byref(pid))
            name=ctypes.create_unicode_buffer(128)
            user.GetClassNameW(hwnd,name,len(name))
            if pid.value==app_pid and name.value=="#32770" and user.IsWindowVisible(hwnd):
                found.append(hwnd)
            return True
        user.EnumWindows(callback(inspect),0)
        for hwnd in found:
            title=ctypes.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd,title,len(title))
            saving=not Path(file).exists()
            if saving != ("保存" in title.value or "save" in title.value.lower()):
                continue
            edit=[]
            def child(h,param):
                name=ctypes.create_unicode_buffer(128)
                user.GetClassNameW(h,name,len(name))
                if name.value=="Edit" and user.IsWindowVisible(h):edit.append(h)
                return True
            user.EnumChildWindows(hwnd,callback(child),0)
            if edit:
                buf=ctypes.create_unicode_buffer(str(file))
                user.SendMessageW(edit[0],0x000c,0,ctypes.addressof(buf))
                user.PostMessageW(hwnd,0x0111,1,0)
                for _ in range(100):
                    if not user.IsWindowVisible(hwnd):break
                    time.sleep(.04)
                return
        time.sleep(.12)
    raise AssertionError("File dialog did not appear: "+str(file))

def wait_file(p):
    for _ in range(300):
        if p.exists() and p.stat().st_size: return
        time.sleep(.15)
    raise AssertionError("Missing "+str(p))

with sync_playwright() as driver:
    browser=driver.chromium.connect_over_cdp(f"http://127.0.0.1:{port}")
    page=browser.contexts[0].pages[0]
    page.set_default_timeout(6000)
    errors=[]
    page.on("pageerror",lambda e:errors.append(str(e)))
    page.on("dialog",lambda d:d.accept())
    page.wait_for_selector('[data-tab="roads"]')
    tab=lambda t:page.locator('[data-tab="'+t+'"]').click()
    click=lambda x,y:page.mouse.click(x,y)
    page.mouse.move(5,80)
    page.screenshot(path=str(out/"desktop.png"))
    for t in ("bridges","carp","buildings","props","terrain","trees","settings"):
        tab(t)
        assert page.locator(".library").is_visible()
    tab("junctions")
    expect(page.locator(".junction-settings h2")).to_have_text("交差分岐点の設定")
    tab("agent")
    expect(page.locator(".agent-settings h2")).to_have_text("AI 生成範囲")
    tab("agent")
    expect(page.locator(".library")).to_have_count(0)
    tab("settings")
    page.get_by_role("button",name="新規",exact=True).click()
    expect(page.locator('#stats')).to_contain_text('道路 0')
    click(400,270);click(740,320);page.keyboard.press("Escape")
    page.get_by_role("button",name="曲線",exact=True).click()
    click(740,320);click(810,235);click(970,255);page.keyboard.press("Escape")
    expect(page.locator('#stats')).to_contain_text('道路 2')
    page.keyboard.press("v");click(570,295)
    expect(page.locator("#floating-properties .options h2")).to_have_text("道路の編集")
    for label,val in [("車線数","4"),("逆方向の車線","1")]:
        f=page.get_by_label(label,exact=True);f.fill(val);f.press("Enter")
    page.get_by_label("中央線",exact=True).select_option("double")
    tab("buildings");page.locator('[data-asset="house"]').click();click(460,390)
    expect(page.locator('#stats')).to_contain_text('配置物 1')
    page.keyboard.press("v");click(460,390)
    expect(page.locator("#floating-properties .options h2")).to_have_text("海辺の住宅")
    for name,value in [('X','12'),('高さ','5'),('Z','-14'),('回転 °','90'),('倍率','1.5')]:
        f=page.get_by_label(name,exact=True)
        f.fill(value);f.press("Enter")
    mesh=out/"placement.glb"
    page.get_by_role("button",name="選択を GLB 出力").click()
    file_dialog(mesh);wait_file(mesh)
    if len(sys.argv)>4:
        page.get_by_role("button",name="W2C 出力…").click()
        page.locator('#page-export button[value="ok"]').click()
        file_dialog(Path(sys.argv[4]).resolve())
        section=out/"section-60000.w2p"
        file_dialog(section);wait_file(section)
        expect(page.locator('#notification')).to_contain_text("を出力しました",timeout=20000)
    tab("terrain");page.locator('[data-asset="raise"]').click()
    page.mouse.move(640,370);page.mouse.down();page.mouse.move(690,390,steps=3);page.mouse.up()
    tab("props");click(700,380)
    expect(page.locator('#stats')).to_contain_text('配置物 2')
    page.keyboard.press("Control+z")
    expect(page.locator('#stats')).to_contain_text('配置物 1')
    page.keyboard.press("Control+y")
    expect(page.locator('#stats')).to_contain_text('配置物 2')
    project=out/"道路と建物.zlworld"
    page.keyboard.press("Control+s");file_dialog(project);wait_file(project)
    with zipfile.ZipFile(project) as z:
        scene=json.loads(z.read("scene.json"))
        assert len(scene["roads"])==2 and len(scene["objects"])==2 and scene["strokes"]
        assert scene["roads"][1]["c1"] is not None
        straight=scene["roads"][0]
        assert (straight["lanes"],straight["backward"],straight["forward"],straight["centerLine"])==(4,1,3,"double")
        house=scene["objects"][0]
        assert house["p"]==[12,5,-14] and house["scale"]==1.5
    page.keyboard.press("Control+o");file_dialog(project)
    expect(page.locator('#notification')).to_contain_text('開きました')
    assert not errors,errors
    print("Desktop drawer toggling, straight/curved road, placed mesh transform, terrain stroke, undo/redo, save and reopen passed",flush=True)
    if len(sys.argv)>4:
        # Load the exported placement as a custom GLB to verify that meshes also survive a save.
        tab("buildings");page.get_by_role("button",name="＋ Blender GLB を追加").click()
        file_dialog(mesh);expect(page.locator('#notification')).to_contain_text('配置できます')
        click(300,220)
        expect(page.locator('#stats')).to_contain_text('配置物 3')
        page.keyboard.press("Control+o");file_dialog(section)
        expect(page.locator('#stats')).to_contain_text('配置物 1')
        page.screenshot(path=str(out/"page.png"))
    assert not errors, errors
