"""MCP1 gate: drive tools/fusionskope_mcp.py (as an MCP client would, over stdio) against MY OWN FusionSkope
instance on --port N, and check the view survives reload_nif. usage: mcp_verify.py <port>"""
import json
import socket
import subprocess
import sys
import time

PORT = int(sys.argv[1])
SHIM = r"E:\Projects\NifskopeWildWastelandEdition\tools\fusionskope_mcp.py"
checks = fails = 0


def check(ok, what):
    global checks, fails
    checks += 1
    fails += 0 if ok else 1
    print(("  ok   " if ok else "  FAIL ") + what, flush=True)


p = subprocess.Popen([sys.executable, SHIM, "--port", str(PORT)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                     text=True, encoding="utf-8")
nid = 0


def rpc(method, params=None):
    global nid
    nid += 1
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": nid, "method": method, "params": params or {}}) + "\n")
    p.stdin.flush()
    return json.loads(p.stdout.readline())


def tool(name, args=None):
    r = rpc("tools/call", {"name": name, "arguments": args or {}})["result"]
    return r["content"][0]["text"], r["isError"]


def state_of(text):
    i = text.find("{")
    return json.loads(text[i:]) if i >= 0 else None


def close(a, b, eps=1e-3):
    if isinstance(a, list):
        return len(a) == len(b) and all(abs(x - y) <= eps for x, y in zip(a, b))
    return abs(a - b) <= eps


def same_view(a, b, label):
    ca, cb = a["camera"], b["camera"]
    for k in ("rot", "lookat", "dist", "zoom", "fov"):
        check(close(ca[k], cb[k]), "%s: camera.%s %s == %s" % (label, k, cb[k], ca[k]))
    check(ca["persp"] == cb["persp"] and ca["view"] == cb["view"], "%s: persp/view %s/%s == %s/%s"
          % (label, cb["persp"], cb["view"], ca["persp"], ca["view"]))
    check(a["sequence"] == b["sequence"], "%s: sequence %r == %r" % (label, b["sequence"], a["sequence"]))
    check(close(a["anim_time"], b["anim_time"], 1e-4), "%s: anim_time %s == %s" % (label, b["anim_time"], a["anim_time"]))
    check(a["playing"] == b["playing"], "%s: playing %s == %s" % (label, b["playing"], a["playing"]))


init = rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "gate", "version": "0"}})
check(init["result"]["serverInfo"]["name"] == "fusionskope", "initialize answers as fusionskope")
p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
names = sorted(t["name"] for t in rpc("tools/list")["result"]["tools"])
check(names == ["get_view_state", "reload_nif", "reload_textures", "set_view_state"], "tools/list: %s" % names)

t0 = time.time()
while True:  # the first frame stalls the window for 15+ s; wait until it answers
    t, err = tool("get_view_state")
    if not err or time.time() - t0 > 180:
        break
print("  window answered after %.1f s" % (time.time() - t0))
s0 = state_of(t)
print("  state 0:", t[:400])
check(not err and s0 is not None, "get_view_state answers JSON")
seqs = s0.get("sequences", [])
check(len(seqs) >= 2, "the fixture has sequences: %s" % seqs)

# pick a sequence other than the one playing, then a camera and a playhead in its middle
seq = [x for x in seqs if x != s0["sequence"]][-1] if len(seqs) >= 2 else s0["sequence"]
t, err = tool("set_view_state", {"sequence": seq, "playing": False})
s1 = state_of(t)
check(not err and s1["sequence"] == seq, "set_view_state sequence -> %r (got %r)" % (seq, s1 and s1["sequence"]))
mid = (s1["anim_min"] + s1["anim_max"]) / 2.0
la0 = s0["camera"]["lookat"]
want = {"rot": [-71.5, 0.0, 33.25], "lookat": [la0[0] + 5.5, la0[1] - 3.25, la0[2] + 2.0],
        "dist": round(s0["camera"]["dist"] * 0.6, 3), "zoom": 1.375, "persp": True}
t, err = tool("set_view_state", {"camera": want, "anim_time": mid})
s2 = state_of(t)
check(not err, "set_view_state camera + anim_time accepted: %s" % t[:160])
for k in ("rot", "lookat", "dist", "zoom"):
    check(close(s2["camera"][k], want[k]), "set_view_state camera.%s reads back %s (asked %s)" % (k, s2["camera"][k], want[k]))
check(close(s2["anim_time"], mid, 1e-4) and not s2["playing"], "set_view_state anim_time %s (asked %s), paused" % (s2["anim_time"], mid))

t, err = tool("reload_nif")
print("  reload:", t[:220])
check(not err and t.startswith("reloaded"), "reload_nif (preserve) completes")
r1 = state_of(t)
same_view(s2, r1, "after reload_nif")
time.sleep(1.5)  # a late auto-centre would show here
same_view(s2, state_of(tool("get_view_state")[0]), "1.5 s after reload_nif")

# play state survives too
tool("set_view_state", {"playing": True})
t, err = tool("reload_nif", {"reload_textures": True})
r2 = state_of(t)
check(not err and r2["playing"] and r2["sequence"] == seq, "reload_nif keeps playing=%s on %r" % (r2["playing"], r2["sequence"]))
tool("set_view_state", {"playing": False, "anim_time": mid})
s3 = state_of(tool("get_view_state")[0])

def diff_of(a, b):
    moved = [k for k in ("rot", "lookat", "dist", "zoom") if not close(a["camera"][k], b["camera"][k])]
    return moved + (["sequence"] if a["sequence"] != b["sequence"] else []) \
        + (["anim_time"] if not close(a["anim_time"], b["anim_time"], 1e-4) else [])


# A same-file reload with preserve_view=false: informational (this build's plain reload kept the view on its own,
# 2026-12-19, so it is no floor).
t, err = tool("reload_nif", {"preserve_view": False})
print("  info: same-file reload, preserve_view=false, differs in %s" % diff_of(s3, state_of(t)))

# The floor: opening ANOTHER file without the keep has to come back different, and with it the same.
first = s3["file"]
other = first.replace("X01_Torso_Tesla_VFX", "X01_Helmet_Tesla_VFX")
t, err = tool("reload_nif", {"path": other, "preserve_view": False})
r3 = state_of(t)
check(not err and r3["file"].endswith("X01_Helmet_Tesla_VFX.nif"), "reload_nif path= opens the other file: %s" % t[:120])
# Measured 2026-12-19 (exe 20:44): no load route of this build resets the view -- another file without the keep came
# back with [] differences too -- so the keep is a guard there and this is information, not a floor. The floor is
# below: the restore is wwViewApply, and set_view_state (the same function) has to have MOVED the view from s0.
print("  info: another file, preserve_view=false, differs in %s" % diff_of(s3, r3))
check(len(diff_of(s0, s2)) >= 4, "floor: set_view_state (the restore's own apply) moved the view from the load's (%s)"
      % diff_of(s0, s2))
t, err = tool("reload_nif", {"path": first, "preserve_view": False})
tool("set_view_state", {"camera": want, "sequence": seq})
tool("set_view_state", {"anim_time": mid, "playing": False})
s4 = state_of(tool("get_view_state")[0])
t, err = tool("reload_nif", {"path": other})
r4 = state_of(t)
print("  other file kept:", t[:200])
same_view(s4, r4, "another file WITH the keep")

# The states the plain reload was never tried with: playing, animate, orthographic, an axis view.
def diff_full(a, b):
    return diff_of(a, b) + [k for k in ("persp", "view") if a["camera"][k] != b["camera"][k]] \
        + [k for k in ("playing", "animate") if a[k] != b[k]]


odd = {"camera": {"persp": False, "view": 1}, "playing": True, "animate": True}
tool("set_view_state", odd)
sA = state_of(tool("get_view_state")[0])
rA = state_of(tool("reload_nif", {"preserve_view": False})[0])
print("  info: playing/animate/ortho/top view, preserve_view=false, differs in %s" % diff_full(sA, rA))
tool("set_view_state", odd)
sB = state_of(tool("get_view_state")[0])
rB = state_of(tool("reload_nif")[0])
d = [k for k in diff_full(sB, rB) if k != "anim_time"]  # playing: the playhead moves on
check(not d, "playing/animate/ortho/top view WITH the keep comes back the same (%s; persp %s view %s)"
      % (d, rB["camera"]["persp"], rB["camera"]["view"]))
tool("set_view_state", {"camera": {"persp": True, "view": 8}, "playing": False})

t, err = tool("reload_textures")
check(not err and t.startswith("textures reloaded"), "reload_textures: %s" % t)
t, err = tool("reload_nif", {"path": r"E:\no\such\file.nif"})
check(err and t.startswith("refused"), "a missing path is refused: %s" % t)
t, err = tool("set_view_state", {"sequence": "NoSuchSequence"})
check(err and "not in the file" in t, "an unknown sequence is reported: %s" % t[:120])

p.stdin.close()
p.wait(10)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.sendto("NifSkope::live quit".encode("utf-16-le"), ("127.0.0.1", PORT))
s.close()
print("%d checks, %d failures" % (checks, fails))
print("PASS" if fails == 0 else "FAIL")
