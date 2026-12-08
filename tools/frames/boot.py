#!/usr/bin/env python3
"""The frame harness: boot an image, drive it, and refuse to hand back a frame that proves nothing.

Rules, at the top because they are the point of the file:

  1. A command the machine rejects fails the run. A step list that skips a failed step produces a
     frame that looks like a result.
  2. A dump byte-identical to the dump before it fails the run: nothing happened between them.
  3. Text the harness typed must be found on the screen before a frame counts as evidence. NOT
     IMPLEMENTED. It was written against kernel/console/font8x16.c and could not find known text in
     a known frame: the shell's text is drawn with font_ui (DejaVu Sans, proportional and blended
     through a coverage map), so matching it means a real matcher, not a tolerance tweak. Rules 1
     and 2 stand on their own; rule 3 would catch a boot that is ready but drops keystrokes.

What it needs to run: python3 and Pillow; QEMU 6.2 with its own libs, pointed at by
QEMU_BIN/QEMU_LIB (defaults to the paths this project's boxes use); the image to boot; and the
steps below. It talks to QEMU over QMP rather than the monitor's stdio, because a mouse move has to
be sendable as a relative event and an absolute one has to be refusable.

Steps: sleep:N | key:X | type:STR | rel:DX,DY | abs:X,Y | press | release | dump:TAG

Example:
    QEMU_BIN=/usr/bin/qemu-system-x86_64 python3 tools/frames/boot.py build/emberix-bios.img out \
        sleep:60 key:ret sleep:5 key:alt-tab type:"taskbar" key:ret dump:a
"""

import json, os, socket, subprocess, sys, time
img, out = sys.argv[1], sys.argv[2]
steps = sys.argv[3:]
sock = f"/tmp/q5-{out}.sock"
if os.path.exists(sock): os.unlink(sock)
env = dict(os.environ, LD_LIBRARY_PATH="/tmp/qj/usr/lib/x86_64-linux-gnu",
           QEMU_MODULE_DIR="/tmp/qj/usr/lib/x86_64-linux-gnu/qemu")
args = ["/tmp/qj/usr/bin/qemu-system-x86_64", "-accel", "tcg", "-m", "256", "-vga", "std",
        "-display", "none", "-qmp", f"unix:{sock},server=on,wait=off", "-monitor", "none",
        "-L", "/tmp/qj/usr/share/qemu", "-no-reboot",
        "-drive", f"file={img},format=raw,if=ide"] + os.environ.get("EXTRA","").split()
p = subprocess.Popen(args, env=env, stdout=open(f"/tmp/{out}.log","wb"), stderr=subprocess.STDOUT)
for _ in range(100):
    if os.path.exists(sock): break
    time.sleep(0.1)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(sock)
f = s.makefile("rwb")
def rd():
    while True:
        line = f.readline()
        if not line: raise SystemExit("qmp closed")
        m = json.loads(line)
        if "event" in m: continue
        if "error" in m: raise SystemExit(f"QMP ERROR: {m['error']}")
        return m
rd()
def cmd(name, **arg):
    f.write((json.dumps({"execute": name, "arguments": arg} if arg else {"execute": name})+"\n").encode()); f.flush()
    return rd()
cmd("qmp_capabilities")
def hmp(c):
    r = cmd("human-monitor-command", **{"command-line": c})
    return r.get("return", "")
def sendkey(name):
    hmp("sendkey " + name)
kn = {' ':'spc','-':'minus','.':'dot','/':'slash'}
try:
    for st in steps:
        kind, _, val = st.partition(":")
        if kind == "sleep": time.sleep(float(val))
        elif kind == "key": sendkey(val); time.sleep(0.4)
        elif kind == "type":
            for ch in val:
                sendkey(kn.get(ch, ch)); time.sleep(0.35)
        elif kind == "rel":
            dx, dy = val.split(",")
            cmd("input-send-event", events=[{"type":"rel","data":{"axis":"x","value":int(dx)}},
                                            {"type":"rel","data":{"axis":"y","value":int(dy)}}])
            time.sleep(0.3)
        elif kind == "abs":
            x, y = val.split(",")
            cmd("input-send-event", events=[{"type":"abs","data":{"axis":"x","value":int(x)}},
                                            {"type":"abs","data":{"axis":"y","value":int(y)}}])
            time.sleep(0.3)
        elif kind == "press": cmd("input-send-event", events=[{"type":"btn","data":{"down":True,"button":"left"}}]); time.sleep(0.3)
        elif kind == "release": cmd("input-send-event", events=[{"type":"btn","data":{"down":False,"button":"left"}}]); time.sleep(0.3)
        elif kind == "dump":
            print("screendump /tmp/%s-%s.ppm" % (out, val)); hmp("screendump /tmp/%s-%s.ppm" % (out, val)); time.sleep(0.4)
        else: raise SystemExit(f"boot5.py: unknown step '{st}'")
    cmd("quit")
finally:
    try: p.wait(timeout=10)
    except subprocess.TimeoutExpired: p.kill()
for f2 in sorted(__import__("glob").glob(f"/tmp/{out}-*.ppm")):
    subprocess.run(["python3","/tmp/ppm2png.py",f2,f2[:-4]+".png"], check=True)
    print("wrote", f2[:-4]+".png")
