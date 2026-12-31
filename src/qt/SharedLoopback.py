"""Local two-port fixture for qt_session_list_test (websockets >= 14)."""
import asyncio
import base64
import json
from websockets.exceptions import ConnectionClosed
from websockets.asyncio.server import serve

# Cross-connect the two transfer channels, including the initial modem handshake.
wires = {}
pending = {"COM17": [], "COM18": []}

async def deliver(com, data):
    peer, token = wires[com]
    await peer.send(json.dumps(dict(type="xfer_data", resource=com, token=token, data=data)))


async def gateway(socket):
    try:
        await session(socket)
    except ConnectionClosed:
        # The native gateway closes the TCP socket directly after discovery.
        pass
    finally:
        for name, (peer, _) in list(wires.items()):
            if peer is socket:
                del wires[name]
                pending[name].clear()

async def session(socket):
    await socket.send(json.dumps(dict(type="hello", version=1, instance="qt-loopback")))
    resources = [dict(kind="serial", connected=True, xfer=True, com=com, id=com, friendlyName="模拟设备")
                 for com in ("COM17", "COM18")]
    async for message in socket:
        request = json.loads(message)
        op = request["op"]
        assert request["instance"] == "qt-loopback"
        if op in ("input", "subscribe"):
            assert request["resource"] in ("COM17", "COM18")
        if op == "subscribe" and request["resource"] == "COM18" and request["params"]["after"] == 0:
            await socket.send(json.dumps(dict(type="response", requestId=request["requestId"],
                                              ok=False, error={"code": "HISTORY_GAP"})))
            continue
        if op == "subscribe" and request["resource"] == "COM18":
            assert request["params"]["after"] == 42
        result = {"resources": resources} if op == "resources" else {}
        if op == "events":
            result = {"cursor": 42}
        if op.startswith("transfer."):
            name = request["resource"]
            other = "COM18" if name == "COM17" else "COM17"
            token = request["params"]["token"]
            if op == "transfer.begin":
                wires[name] = (socket, token)
            else:
                assert wires[name] == (socket, token)
                if op == "transfer.write":
                    data = request["params"]["data"]
                    if other in wires:
                        await deliver(other, data)
                    else:
                        pending[other].append(data)
                    result = {"written": len(base64.b64decode(data))}
                elif op == "transfer.end":
                    del wires[name]
                    if not wires:
                        for queue in pending.values():
                            queue.clear()
        print(op, request.get("resource", ""), flush=True)
        await socket.send(json.dumps(dict(type="response", requestId=request["requestId"],
                                          ok=True, result=result)))
        if op == "transfer.begin":
            for data in pending[name]:
                await deliver(name, data)
            pending[name].clear()
        if op == "input":
            assert request["resource"] not in wires
            await socket.send(json.dumps(dict(type="event", kind="output", resource=request["resource"],
                                              data=request["params"]["data"])))

async def main():
    async with serve(gateway, "127.0.0.1", 7000, subprotocols=["serialctl.v1"], compression=None):
        print("READY", flush=True)
        await asyncio.Future()

if __name__ == "__main__":
    asyncio.run(main())
