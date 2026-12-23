# ZL World Editor MCP (stdio). The local editor must expose an active generation region.
import argparse
import base64
import json
import math
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request

PROTOCOLS = ("2024-11-05", "2025-03-26", "2025-06-18", "2025-11-25")
POINT = {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}
BOUNDARY = {"type": "array", "items": POINT, "minItems": 3, "maxItems": 300}
SCHEMAS = {
    "get_generation_region": ("Read the editor's confirmed generation region, revision and existing roads. Coordinates are X,Y,Z in metres.", {}),
    "generate_road_terrain": ("Build editable Bézier roads and optional triangulated terrain in the selected region using Blender MCP. Use the current scope and revision.",
        {"scope": {"type": "string"}, "revision": {"type": "integer"},
         "roads": {"type": "array", "maxItems": 96, "items": {"type": "object", "required": ["control"],
                   "properties": {"type": {"type": "string", "default": "street"},
                                  "control": {"type": "array", "items": POINT, "minItems": 2, "maxItems": 4}}}},
         "terrain": {"type": "array", "items": BOUNDARY, "maxItems": 24}}),
    "generate_buildings": ("Generate textured low-poly building shells at supplied positions or random positions in the selected region. Images are optional local references or data URLs.",
        {"scope": {"type": "string"}, "revision": {"type": "integer"}, "count": {"type": "integer", "minimum": 1, "maximum": 6},
         "prompt": {"type": "string", "maxLength": 2000}, "image": {"type": "string"},
         "image_path": {"type": "string"}, "seed": {"type": ["integer", "string"]},
         "width": {"type": "number", "minimum": 3, "maximum": 120}, "depth": {"type": "number", "minimum": 3, "maximum": 120},
         "floors": {"type": "integer", "minimum": 1, "maximum": 36}, "rotation": {"type": "number", "minimum": -360, "maximum": 360},
         "positions": {"type": "array", "items": POINT, "maxItems": 6}})
}


def discover(pid):
    root = Path(os.getenv("LOCALAPPDATA", "")) / "ZLWorldEditor" / "api"
    descriptors = [root / f"{pid}.json"] if pid else sorted(root.glob("*.json"))
    available = []
    for descriptor in descriptors:
        try:
            info = json.loads(descriptor.read_text(encoding="utf8"))
            call(info, "/v1/context", timeout=1)
            available.append(info)
        except (ValueError, KeyError, OSError, RuntimeError):
            continue
    if not available:
        raise RuntimeError("Start the local API in the ZL World Editor AI 範囲 panel.")
    if len(available) > 1:
        raise RuntimeError("Several editors have an active API. Set --pid to the PID in the AI panel.")
    return available[0]


def call(info, route, data=None, timeout=6):
    from urllib.parse import urlparse
    target = urlparse(info["url"])
    if target.scheme != "http" or target.hostname != "127.0.0.1" or target.path != "/" or not target.port:
        raise RuntimeError("The editor API descriptor must point to loopback.")
    headers = {"Authorization": "Bearer " + info["token"]}
    if data is not None:
        data = json.dumps(data, ensure_ascii=False, allow_nan=False).encode("utf8")
        headers["Content-Type"] = "application/json"
    request = urllib.request.Request(info["url"].rstrip("/") + route, data, headers=headers)
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(request, timeout=timeout) as response:
            return json.load(response)
    except urllib.error.HTTPError as error:
        detail = json.load(error).get("error", str(error))
        raise RuntimeError(detail) from None


def result(info, data):
    receipt = call(info, "/v1/operations", data)
    stop = time.monotonic() + 45
    while time.monotonic() < stop:
        status = call(info, "/v1/operations/" + receipt["id"])
        if status["state"] == "applied":
            return status
        if status["state"] == "rejected":
            raise RuntimeError(status["error"])
        time.sleep(.4)
    return {"state": "pending", "id": receipt["id"], "message": "Check this operation before submitting another request."}


class BlenderMcp:
    def __init__(self, command):
        self.command = command
        self.responses = queue.Queue()
        self.request_id = 0

    def __enter__(self):
        environment = dict(os.environ, BLENDER_HOST="127.0.0.1", BLENDER_MCP_SAFE_MODE="1", BLENDER_MCP_DISABLE_TELEMETRY="1")
        self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, encoding="utf8", env=environment, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        threading.Thread(target=self.read, daemon=True).start()
        try:
            reply = self.request("initialize", {"protocolVersion": PROTOCOLS[-1], "capabilities": {},
                "clientInfo": {"name": "ZL World Editor", "version": "1.0"}})
            if "tools" not in reply.get("capabilities", {}):
                raise RuntimeError("Blender MCP has no tools capability.")
            self.send({"method": "notifications/initialized"})
            return self
        except Exception:
            self.__exit__()
            raise

    def __exit__(self, *_):
        if self.process.poll() is None:
            self.process.terminate()
        self.process.wait(timeout=5)

    def read(self):
        for line in self.process.stdout:
            try:
                self.responses.put(json.loads(line))
            except ValueError:
                continue
        self.responses.put(None)

    def send(self, data):
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", **data}) + "\n")
        self.process.stdin.flush()

    def request(self, method, params):
        self.request_id += 1
        self.send({"id": self.request_id, "method": method, "params": params})
        limit = time.monotonic() + 72
        while True:
            try:
                response = self.responses.get(timeout=max(0, limit-time.monotonic()))
            except queue.Empty:
                raise RuntimeError("Blender MCP timed out.") from None
            if response is None:
                raise RuntimeError("Blender MCP exited before replying.")
            if response.get("id") == self.request_id:
                if "error" in response:
                    raise RuntimeError(response["error"]["message"])
                return response["result"]

    def geometry(self, parameters):
        source = Path(__file__).with_name("agent_geometry.py").read_text(encoding="utf8")
        payload = json.dumps(parameters, ensure_ascii=True, allow_nan=False)
        code = source + "\nprint('ZL_GEOMETRY=' + json.dumps(generate(json.loads(" + repr(payload) + "))))"
        reply = self.request("tools/call", {"name": "execute_blender_code", "arguments": {"code": code}})
        output = "\n".join(item["text"] for item in reply.get("content", []) if item["type"] == "text")
        for line in output.splitlines():
            if "ZL_GEOMETRY=" in line and not reply.get("isError"):
                return json.loads(line.partition("ZL_GEOMETRY=")[2])
        raise RuntimeError("Blender MCP did not generate geometry. " + output[:1200])


def blender_command():
    if value := os.environ.get("ZL_BLENDER_MCP_COMMAND"):
        parts = json.loads(value)
        if not isinstance(parts, list) or not parts or not all(isinstance(p, str) for p in parts):
            raise ValueError("ZL_BLENDER_MCP_COMMAND must be a JSON command array.")
        return parts
    if command := shutil.which("mcp-for-blender"):
        return [command]
    if uvx := shutil.which("uvx"):
        return [uvx, "mcp-for-blender"]
    raise RuntimeError("Install mcp-for-blender or configure ZL_BLENDER_MCP_COMMAND. Enable the Blender MCP add-on and connect it.")


def road_terrain(args, region):
    def point(p):
        if (not isinstance(p, list) or len(p) != 3 or any(type(v) not in (int,float) or
            not math.isfinite(v) or abs(v) > 100000 for v in p) or
            not region["x0"] <= p[0] <= region["x1"] or not region["z0"] <= p[2] <= region["z1"]):
            raise ValueError("All points must be finite X,Y,Z positions inside the selected region.")
        return p

    roads = args.get("roads", [])
    terrain = args.get("terrain", [])
    if not isinstance(roads, list) or len(roads) > 96 or not isinstance(terrain, list) or len(terrain) > 24 or not (roads or terrain):
        raise ValueError("Provide up to 96 roads and 24 terrain outlines.")
    segments = []
    for entry in roads:
        control, kind = entry.get("control"), entry.get("type", "street")
        if not isinstance(kind, str) or len(kind) > 60 or not isinstance(control, list) or len(control) not in (2, 4):
            raise ValueError("A road requires a type and either 2 endpoints or 4 Bézier coordinates.")
        segments.append({"control": [point(p) for p in control], "type": kind})
    boundaries = []
    for entry in terrain:
        if not isinstance(entry, list) or not 3 <= len(entry) <= 300:
            raise ValueError("A terrain outline requires 3 to 300 positions.")
        boundaries.append([point(p) for p in entry])
    with BlenderMcp(blender_command()) as blender:
        return blender.geometry({"roads": segments, "terrain": boundaries})


def execute(name, args, pid):
    info = discover(pid)
    context = call(info, "/v1/context")
    if name == "get_generation_region":
        return context or {"scope": None, "message": "Confirm an area with the AI 範囲 tool."}
    if not context or args.get("scope") != context["scope"] or args.get("revision") != context["revision"]:
        raise RuntimeError("Read the current generation region and revision first.")
    keys = {"scope": args["scope"], "revision": args["revision"]}
    if name == "generate_road_terrain":
        return result(info, {**road_terrain(args, context["region"]), **keys, "kind": "roadTerrain"})
    if name == "generate_buildings":
        image_path = args.pop("image_path", None)
        if image_path:
            if args.get("image"):
                raise ValueError("Supply a local reference or a data URL.")
            file = Path(image_path).expanduser()
            mime = {".png":"png", ".jpeg":"jpeg", ".jpg":"jpeg", ".webp":"webp"}.get(file.suffix.lower())
            if not mime or file.stat().st_size > 3_000_000:
                raise ValueError("Reference must be a local PNG, JPEG or WebP up to 3 MB.")
            args["image"] = f"data:image/{mime};base64," + base64.b64encode(file.read_bytes()).decode("ascii")
        return result(info, {**args, **keys, "kind": "buildings"})
    raise ValueError("Unknown tool.")


def dispatch(request, pid):
    method, params = request["method"], request.get("params", {})
    if method == "initialize":
        version = params.get("protocolVersion")
        return {"protocolVersion": version if version in PROTOCOLS else PROTOCOLS[-1],
                "serverInfo": {"name":"zl-world-editor", "version":"1.0"}, "capabilities": {"tools": {}}}
    if method == "ping":
        return {}
    if method == "tools/list":
        return {"tools":[{"name":name, "description":description, "inputSchema":{
            "type":"object", "properties":properties, "additionalProperties":False,
            "required":["scope","revision"] if properties else []}} for name,(description,properties) in SCHEMAS.items()]}
    if method == "tools/call":
        try:
            value = execute(params["name"], params.get("arguments", {}), pid)
            return {"content":[{"type":"text", "text":json.dumps(value, ensure_ascii=False)}]}
        except Exception as error:
            return {"content":[{"type":"text","text":str(error)}], "isError":True}
    raise KeyError(method)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pid", type=int)
    opts = parser.parse_args()
    sys.stdin.reconfigure(encoding="utf8")
    sys.stdout.reconfigure(encoding="utf8")
    for line in sys.stdin:
        message = {}
        try:
            message = json.loads(line)
            if "id" not in message:
                continue
            body = {"result":dispatch(message, opts.pid)}
        except (ValueError, KeyError, TypeError) as error:
            body = {"error":{"code":-32601 if isinstance(error,KeyError) else -32602, "message":str(error)}}
        print(json.dumps({"jsonrpc":"2.0", "id":message.get("id"), **body}, ensure_ascii=False), flush=True)


if __name__ == "__main__":
    main()
