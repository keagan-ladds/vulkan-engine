"""A small MCP client for the editor's tools (docs/30-ai-agents.md): the checks in test_editor.py use it, and it
calls a tool from the command line:

    python3 tools/mcp_client.py <vemcp> <project> editor_status
    python3 tools/mcp_client.py <vemcp> <project> scene_read '{"depth": 2}'
"""
import base64
import json
import os
import queue
import subprocess
import sys
import threading


class ToolError(Exception):
    """A tool said that it didn't work."""


class Client:
    """Starts vemcp for a project and calls its tools. modern: the protocol's 2026-07-28 revision, else the older handshake."""

    def __init__(self, vemcp, project, env=None, modern=False, log=None):
        """log: a file that gets what vemcp and an editor it starts print."""
        self.process = subprocess.Popen([str(vemcp), str(project)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log or subprocess.DEVNULL, env=env)
        self.modern = modern
        self.next = 0
        self.lines = queue.Queue()
        self.pictures = []  # of the last call: (type, bytes)
        self.progress = []  # of the last call
        threading.Thread(target=self._read, daemon=True).start()
        if modern:
            self.server = self.request("server/discover")
        else:
            self.server = self.request("initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "mcp_client.py", "version": "1"}})
            self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        self.tools = {t["name"]: t for t in self.request("tools/list")["tools"]}

    def _read(self):
        for line in self.process.stdout:
            self.lines.put(json.loads(line))
        self.lines.put(None)

    def send(self, message):
        self.process.stdin.write(json.dumps(message).encode() + b"\n")
        self.process.stdin.flush()

    def begin(self, method, params=None):
        """Sends a request and returns its id."""
        self.next += 1
        params = dict(params or {})
        if self.modern:
            params["_meta"] = {"io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {},
                               "io.modelcontextprotocol/clientInfo": {"name": "mcp_client.py", "version": "1"}}
        if method == "tools/call":
            params.setdefault("_meta", {})["progressToken"] = self.next
        self.send({"jsonrpc": "2.0", "id": self.next, "method": method, "params": params})
        return self.next

    def answer(self, id, timeout=300):
        """Waits for the answer to a request (the whole message)."""
        self.progress = []
        while True:
            message = self.lines.get(timeout=timeout)
            if message is None:
                raise RuntimeError("vemcp ended")
            if message.get("method") == "notifications/progress":
                self.progress.append(message["params"])
            elif message.get("id") == id:
                return message

    def request(self, method, params=None, timeout=300):
        message = self.answer(self.begin(method, params), timeout)
        if "error" in message:
            raise ToolError(json.dumps(message["error"]))
        return message["result"]

    def call(self, tool, timeout=300, **arguments):
        """Calls a tool and returns its data; its pictures are in self.pictures. Raises ToolError if it didn't work."""
        result = self.request("tools/call", {"name": tool, "arguments": arguments}, timeout)
        texts = [c["text"] for c in result["content"] if c["type"] == "text"]
        self.pictures = [(c["mimeType"], base64.b64decode(c["data"])) for c in result["content"] if c["type"] == "image"]
        if result.get("isError"):
            raise ToolError(texts[0] if texts else "?")
        return json.loads(texts[0]) if texts else None

    def close(self):
        self.process.stdin.close()
        self.process.wait(10)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


if __name__ == "__main__":
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    with Client(sys.argv[1], sys.argv[2], dict(os.environ)) as client:
        print(json.dumps(client.call(sys.argv[3], **json.loads(sys.argv[4] if len(sys.argv) > 4 else "{}")), indent=2, ensure_ascii=False))
        for i, (kind, data) in enumerate(client.pictures):
            name = f"{sys.argv[3]}-{i}.{kind.split('/')[-1].replace('jpeg', 'jpg')}"
            with open(name, "wb") as f:
                f.write(data)
            print("wrote", name)
