#!/usr/bin/env python3
"""FusionSkope MCP server (stdio): drive a RUNNING FusionSkope window through its live port.

MCP1 (bungo 2026-12-19, "FusionSkope MCP Upgrade Handoff"). No dependencies beyond the standard library.

FusionSkope listens on a loopback-only UDP port (--port, default 12583 for a release build). A datagram
"NifSkope::live <step>" (UTF-16-LE) runs one live step in the visible window, and the window answers the
sender with "<step> -> <reply>" (UTF-16-LE). This server turns MCP tool calls into those steps:

  get_view_state()                         -> live `viewstate`
  set_view_state(camera?, sequence?, anim_time?, playing?, animate?)
                                           -> live `viewstate set {json}`
  reload_nif(path?, reload_textures=true, preserve_view=true)
                                           -> live `reload textures=.. preserve=.. [path]`
  reload_textures()                        -> live `reloadtex` (View > Update View)

Port: --port N, or the FUSIONSKOPE_PORT environment variable, else 12583.
Register it in an MCP client as:  python <repo>/tools/fusionskope_mcp.py [--port N]
"""

import json
import os
import socket
import sys

PROTOCOL = "2025-06-18"
DEFAULT_PORT = 12583


def _port():
    args = sys.argv[1:]
    for i, a in enumerate(args):
        if a == "--port" and i + 1 < len(args):
            return int(args[i + 1])
        if a.startswith("--port="):
            return int(a.split("=", 1)[1])
    env = os.environ.get("FUSIONSKOPE_PORT", "").strip()
    return int(env) if env else DEFAULT_PORT


PORT = _port()


def live(step, timeout):
    """Send one live step, return the window's reply text (the part after ' -> ')."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.bind(("127.0.0.1", 0))
        sock.settimeout(timeout)
        sock.sendto(("NifSkope::live " + step).encode("utf-16-le"), ("127.0.0.1", PORT))
        while True:
            data, _ = sock.recvfrom(65535)
            text = data.decode("utf-16-le", errors="replace")
            prefix = step + " -> "
            if text.startswith(prefix):
                return text[len(prefix):]
            if " -> " in text:     # a reply to the same socket for another step: never expected, but say it
                return text.split(" -> ", 1)[1]
            return text
    except socket.timeout:
        raise RuntimeError(
            "no answer from FusionSkope on 127.0.0.1:%d within %d s (is it running with that --port, "
            "and is a document window visible?)" % (PORT, timeout))
    finally:
        sock.close()


TOOLS = [
    {
        "name": "get_view_state",
        "description": "Read the open FusionSkope window's view: camera {rot, lookat, dist, zoom, fov, persp, view, eye}, "
                       "the selected animation sequence, anim_time, playing, animate, the sequence list and time range, "
                       "and the open file.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "set_view_state",
        "description": "Set any part of the view; fields left out stay as they are. camera.rot is degrees (x pitch, y roll, "
                       "z yaw), camera.lookat the orbit centre in world units, camera.zoom (or camera.fov in degrees) the "
                       "lens, camera.persp perspective vs orthographic. Setting a sequence moves the playhead to its "
                       "start unless anim_time is given too. Returns the view state after the change.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "camera": {
                    "type": "object",
                    "properties": {
                        "rot": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                        "lookat": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                        "dist": {"type": "number"},
                        "zoom": {"type": "number"},
                        "fov": {"type": "number"},
                        "persp": {"type": "boolean"},
                        "view": {"type": "integer", "description": "0 default, 1-6 top/bottom/left/right/front/back, 7 walk, 8 user"},
                    },
                },
                "sequence": {"type": "string", "description": "a name from get_view_state's sequences; \"\" plays none"},
                "anim_time": {"type": "number"},
                "playing": {"type": "boolean"},
                "animate": {"type": "boolean"},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "reload_nif",
        "description": "Reload the open NIF from disk (or open `path` in its place) and keep the exact camera, sequence, "
                       "playhead and play state. reload_textures re-reads the loose folders and archives so a texture "
                       "created since the window opened is found (a same-file reload always does). Refused while the "
                       "document has unsaved changes. Returns the view state after the reload.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "reload_textures": {"type": "boolean", "default": True},
                "preserve_view": {"type": "boolean", "default": True},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "reload_textures",
        "description": "Re-read every texture without reloading the NIF (View > Update View): the loose-file and archive "
                       "indices are rebuilt and the texture caches flushed.",
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
]


def call_tool(name, args):
    if name == "get_view_state":
        return live("viewstate", 15)
    if name == "set_view_state":
        body = {k: args[k] for k in ("camera", "sequence", "anim_time", "playing", "animate") if k in args}
        return live("viewstate set " + json.dumps(body, separators=(",", ":")), 15)
    if name == "reload_nif":
        step = "reload textures=%d preserve=%d" % (int(args.get("reload_textures", True)), int(args.get("preserve_view", True)))
        if args.get("path"):
            step += " " + str(args["path"])
        return live(step, 150)
    if name == "reload_textures":
        return live("reloadtex", 60)
    raise KeyError(name)


def reply(msg_id, result=None, error=None):
    out = {"jsonrpc": "2.0", "id": msg_id}
    if error is not None:
        out["error"] = error
    else:
        out["result"] = result
    sys.stdout.write(json.dumps(out) + "\n")
    sys.stdout.flush()


def handle(msg):
    method = msg.get("method")
    msg_id = msg.get("id")
    if msg_id is None:          # a notification (notifications/initialized, cancelled): nothing to answer
        return
    if method == "initialize":
        requested = (msg.get("params") or {}).get("protocolVersion") or PROTOCOL
        reply(msg_id, {
            "protocolVersion": requested,
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "fusionskope", "version": "1.0.0"},
            "instructions": "Drives a running FusionSkope window on 127.0.0.1:%d. Read get_view_state before "
                            "set_view_state; reload_nif keeps the view." % PORT,
        })
    elif method == "ping":
        reply(msg_id, {})
    elif method == "tools/list":
        reply(msg_id, {"tools": TOOLS})
    elif method == "tools/call":
        params = msg.get("params") or {}
        name = params.get("name", "")
        try:
            text = call_tool(name, params.get("arguments") or {})
            failed = text.startswith("refused") or text.startswith("partial")
        except KeyError:
            reply(msg_id, error={"code": -32602, "message": "unknown tool: %s" % name})
            return
        except Exception as e:  # noqa: BLE001 -- the reason goes back to the caller as the tool's error text
            text, failed = str(e), True
        reply(msg_id, {"content": [{"type": "text", "text": text}], "isError": failed})
    else:
        reply(msg_id, error={"code": -32601, "message": "method not found: %s" % method})


def main():
    # JSON-RPC is UTF-8 on the wire; Windows would read and write the ANSI codepage (a non-ASCII path breaks)
    sys.stdin.reconfigure(encoding="utf-8")
    sys.stdout.reconfigure(encoding="utf-8")
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except ValueError:
            reply(None, error={"code": -32700, "message": "parse error"})
            continue
        for m in (msg if isinstance(msg, list) else [msg]):
            handle(m)


if __name__ == "__main__":
    main()
