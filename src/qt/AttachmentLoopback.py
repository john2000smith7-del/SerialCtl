"""Offline native CLI transport. Only run with the test-only codex.exe peer."""
import base64
import json
import os
from pathlib import Path
import subprocess
import sys
import shutil
import tempfile

def send(**request):
    child.stdin.write(json.dumps(request).encode()+b'\n')
    child.stdin.flush()

def receive(kind, token=None):
    while True:
        line=child.stdout.readline()
        assert line, child.poll()
        event=json.loads(line)
        assert event["event"] not in ("error","disconnected"),event
        if event["event"]==kind and event.get("token")==token:
            return event

def attachment(name, raw, image=False):
    return dict(name=name,base64=base64.b64encode(raw).decode(),image=image)

helper, fixture = map(lambda s: Path(s).resolve(),sys.argv[1:])
assert fixture.is_file() and helper.is_file()
with tempfile.TemporaryDirectory() as tmp:
    env=os.environ.copy()
    # SearchPathW prefers the executable's own directory. Isolate both binaries.
    shutil.copyfile(fixture,Path(tmp)/"codex.exe")
    shutil.copyfile(helper,Path(tmp)/"serialctl-ai.exe")
    program=[str(Path(tmp)/"serialctl-ai.exe")]
    if os.name=="nt":
        env["LOCALAPPDATA"]=tmp
    else:
        program.insert(0,env["SERIALCTL_WINE"])
    child=subprocess.Popen(program,env=env,stdin=subprocess.PIPE,stdout=subprocess.PIPE)
    try:
        send(op="connect",mode=2,cwd="")
        receive("ready")
        send(op="new",token=1,params=dict(cwd="",defaultModel="fixture"))
        reply=receive("response",1)
        assert reply["result"]["conversationId"]=="fixture-thread",reply
        data=dict(conversationId="fixture-thread",text="Inspect",defaultModel="fixture",effort="",cwd="")
        send(op="send",token=2,params=dict(data,localFiles=[attachment("bad.txt",b"x")]*9))
        assert "error" in receive("response",2)
        send(op="send",token=3,params=dict(data,localFiles=[
            attachment("notes.txt",b"snapshot"),attachment("photo.png",b"pic\x00test",True)]))
        response=receive("response",3)
        assert response["result"]["taskId"]=="fixture-turn",response
        raw=(Path(tmp)/"staged.txt").read_text(encoding="utf-8")
        if os.name=="nt":
            staged=Path(raw)
        else:
            staged=Path(env["WINEPREFIX"])/"dosdevices"/raw[:2].lower()/raw[3:].replace("\\","/")
        assert staged.is_dir()
        send(op="close")
        assert child.wait(timeout=10)==0
        assert not staged.exists()
        print("PASS local CLI attachment limit, file and binary snapshot, image mapping and shutdown")
    finally:
        if child.poll() is None:
            child.kill()
            child.wait()
