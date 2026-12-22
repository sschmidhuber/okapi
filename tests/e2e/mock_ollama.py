#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2025 okapi Contributors
#
# Minimal mock of an Ollama server (https://github.com/ollama/ollama): enough
# of the API for okapi's "Test connection", chat streaming and tool calling to
# work.
#
#   GET  /api/tags        -> {"models": [{"name": "mock-model"}, ...]}
#   POST /api/chat        -> newline-delimited JSON (Ollama's actual stream
#                            format, one JSON object per line):
#                            {"message": {"role": "assistant", "content": ...}}
#                            ... final chunk with "done": true
#
# Tool calling: when tools were offered in the request and the last user
# message contains the word "tool", the mock answers with a tool_calls
# chunk (Ollama format) requesting the "echo" tool of the seeded "Mock MCP"
# server; the next round (with the tool result in the conversation) streams
# a plain text reply again.
#
# Reasoning simulation: when the last user message contains the word
# "reasoning", the mock answers the way reasoning-capable models stream
# through OpenAI-compatible surfaces (as observed from Z.ai's GLM models):
# first "thinking" content parts, then the first visible token as a
# {"type":"text"} content part array, and the rest as plain string content.
# okapi must keep the visible text and drop the reasoning.
#
# Anything else returns 404. No dependencies beyond the Python standard
# library; used only for local tests and CI end-to-end runs.

import json
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MODEL_NAME = "mock-model"
SECOND_MODEL_NAME = "mock-model-2"
REPLY_TEXT = "Hello from the mock backend!"
REASONING_REPLY_TEXT = "Hello from the reasoning mock! I thought about it first."
THINKING_TEXT = "The user greets me, so I should greet back."
TOOL_REPLY_TEXT = "The tool says: echo: Hello from the MCP tool!"
DOUBLE_TOOL_REPLY_TEXT = "The tool says: echo: Hello from the MCP tool! And twice!"
BROWSER_REPLY_TEXT = "Browser flow completed: Ada, Clicked, e2e-download.txt"
BROWSER_FAILURE_TEXT = "Browser flow failed"
BROWSER_OPEN_TOOL = "builtin__browser_open"
BROWSER_ENTER_TOOL = "builtin__browser_enter_data"
BROWSER_CLICK_TOOL = "builtin__browser_click"
BROWSER_DOWNLOAD_TOOL = "builtin__browser_download"
BROWSER_SHOW_TOOL = "builtin__browser_show"
BROWSER_TRIGGER = "use the browser"
TOOL_NAME = "Mock MCP__echo"
TOOL_TRIGGER = "use the tool"
DOUBLE_TOOL_TRIGGER = "use two tools"
REASONING_TRIGGER = "reasoning"
ATTACHMENT_MARKERS = {
    "das-alte-buch.odt": "Margarete",
    "der-letzte-bahnhof.docx": "Der letzte Bahnhof",
    "Zeitungsartikel.odt": "Dobrindt",
    "EU AI Act.pdf": "REGULATION (EU) 2024/1689",
}


class OllamaMockHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("[mock-ollama] " + fmt % args + "\n")

    def _send_json(self, payload, status=200):
        body = json.dumps(payload).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _send_bytes(self, body, content_type, disposition=None):
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        if disposition:
            self.send_header("Content-Disposition", disposition)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/api/tags":
            self._send_json({"models": [{"name": MODEL_NAME}, {"name": SECOND_MODEL_NAME}]})
        elif self.path == "/browser":
            body = b"""<!doctype html><html><head><meta charset="utf-8">
<title>Browser fixture</title><script>console.warn("okapi-browser-console");</script></head><body>
<h1>Browser fixture</h1><p>Visible browser text</p>
<label for="browserInput">Name</label><input id="browserInput" name="username">
<script>
function runBrowserAction() {
  document.querySelector('#browserResult').textContent =
    'Clicked ' + document.querySelector('#browserInput').value;
}
</script>
<button id="browserButton" onclick="runBrowserAction()">Run browser action</button>
<div id="browserResult"></div>
</body></html>"""
            self._send_bytes(body, "text/html; charset=utf-8")
        elif self.path == "/browser-file.txt":
            self._send_bytes(
                b"browser download payload",
                "text/plain",
                'attachment; filename="e2e-download.txt"',
            )
        else:
            self._send_json({"error": "not found"}, 404)

    def do_POST(self):
        if self.path != "/api/chat":
            self._send_json({"error": "not found"}, 404)
            return

        length = int(self.headers.get("Content-Length", 0))
        request = json.loads(self.rfile.read(length) or b"{}")

        self.send_response(200)
        self.send_header("Content-Type", "application/x-ndjson")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()

        def send_event(payload):
            event = json.dumps(payload) + "\n"
            self._write_chunk(event.encode())

        browser_state = self._browser_state(request)
        attachment_reply = self._attachment_reply(request)
        if browser_state == "final":
            reply = BROWSER_REPLY_TEXT
        elif browser_state == "failed":
            reply = BROWSER_FAILURE_TEXT
        elif browser_state is not None:
            name, arguments = browser_state
            send_event(
                {
                    "model": MODEL_NAME,
                    "message": {
                        "role": "assistant",
                        "content": "",
                        "tool_calls": [{"function": {"name": name, "arguments": arguments}}],
                    },
                    "done": False,
                }
            )
            send_event(
                {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": True}
            )
            self.wfile.write(b"0\r\n\r\n")
            return
        elif self._in_tool_round(request):
            reply = self._tool_round_reply(request)
        elif attachment_reply is not None:
            reply = attachment_reply
        elif self._wants_double_tool(request):
            # One round requesting the same tool twice: okapi must run both
            # calls, wait for BOTH results and only then continue the
            # conversation (regression: the second result was never counted
            # and the loop hung without a final assistant answer).
            send_event(
                {
                    "model": MODEL_NAME,
                    "message": {
                        "role": "assistant",
                        "content": "",
                        "tool_calls": [
                            {
                                "function": {
                                    "name": TOOL_NAME,
                                    "arguments": {"text": "Hello from the MCP tool!"},
                                }
                            },
                            {
                                "function": {
                                    "name": TOOL_NAME,
                                    "arguments": {"text": "Hello again from the MCP tool!"},
                                }
                            },
                        ],
                    },
                    "done": False,
                }
            )
            send_event(
                {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": True}
            )
            self.wfile.write(b"0\r\n\r\n")
            return
        elif self._wants_tool(request):
            send_event(
                {
                    "model": MODEL_NAME,
                    "message": {
                        "role": "assistant",
                        "content": "",
                        "tool_calls": [
                            {
                                "function": {
                                    "name": TOOL_NAME,
                                    "arguments": {"text": "Hello from the MCP tool!"},
                                }
                            }
                        ],
                    },
                    "done": False,
                }
            )
            send_event(
                {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": True}
            )
            self.wfile.write(b"0\r\n\r\n")
            return
        elif self._wants_reasoning(request):
            self._stream_reasoning_reply(send_event)
            return
        else:
            reply = REPLY_TEXT
        for token in reply.split(" "):
            send_event(
                {"model": MODEL_NAME, "message": {"role": "assistant", "content": token + " "}}
            )
            time.sleep(0.05)

        send_event(
            {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": True}
        )
        self.wfile.write(b"0\r\n\r\n")

    def _stream_reasoning_reply(self, send_event):
        # Wire shape of a reasoning model: thinking parts first, then the
        # first visible token as a content-parts array, then plain strings.
        send_event(
            {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": False}
        )
        for segment in THINKING_TEXT.split(" "):
            send_event(
                {
                    "model": MODEL_NAME,
                    "message": {
                        "role": "assistant",
                        "content": [
                            {
                                "type": "thinking",
                                "thinking": [{"type": "text", "text": segment + " "}],
                                "closed": True,
                            }
                        ],
                    },
                    "done": False,
                }
            )
            time.sleep(0.05)
        tokens = REASONING_REPLY_TEXT.split(" ")
        # First visible token as a typed content-part array.
        send_event(
            {
                "model": MODEL_NAME,
                "message": {"role": "assistant", "content": [{"type": "text", "text": tokens[0]}]},
                "done": False,
            }
        )
        time.sleep(0.05)
        # Remaining tokens as plain string content.
        for token in tokens[1:]:
            send_event(
                {
                    "model": MODEL_NAME,
                    "message": {"role": "assistant", "content": " " + token},
                    "done": False,
                }
            )
            time.sleep(0.05)
        send_event(
            {"model": MODEL_NAME, "message": {"role": "assistant", "content": ""}, "done": True}
        )
        self.wfile.write(b"0\r\n\r\n")

    @classmethod
    def _attachment_reply(cls, request):
        message = cls._last_user_message(request)
        received = []
        for filename, marker in ATTACHMENT_MARKERS.items():
            if f"[Attached file: {filename}]" not in message:
                continue
            if marker not in message:
                return f"Attachment extraction failed: {filename}"
            received.append(filename)
        if received:
            return "Attachments received: " + ", ".join(received)
        return None

    @staticmethod
    def _wants_reasoning(request):
        return REASONING_TRIGGER in OllamaMockHandler._last_user_message(request).lower()

    @staticmethod
    def _last_user_message(request):
        for message in reversed(request.get("messages") or []):
            if message.get("role") == "user":
                return message.get("content") or ""
        return ""

    def _wants_tool(self, request):
        # Offered tools plus the trigger word in the last user message make
        # the mock act like a model deciding to call a tool.
        tools = request.get("tools") or []
        if not tools:
            return False
        return TOOL_TRIGGER in self._last_user_message(request).lower()

    def _wants_double_tool(self, request):
        tools = request.get("tools") or []
        if not tools:
            return False
        return DOUBLE_TOOL_TRIGGER in self._last_user_message(request).lower()

    @classmethod
    def _tool_round_reply(cls, request):
        # Distinguish the double round's final answer from the single round's
        # so the E2E test can wait for a text that is not already on screen.
        if len(cls._tool_results_since_last_user(request)) >= 2:
            return DOUBLE_TOOL_REPLY_TEXT
        return TOOL_REPLY_TEXT

    @staticmethod
    def _tool_results_since_last_user(request):
        # Tool results appended after the last user message belong to the
        # tool round that message started. The E2E chat is one continuous
        # session, so older rounds' results must not count.
        results = []
        for message in request.get("messages") or []:
            if message.get("role") == "user":
                results = []
            elif message.get("role") == "tool":
                results.append(message)
        return results

    @classmethod
    def _in_tool_round(cls, request):
        # A tool result after the last user message means the tool round is
        # done; answer with text summarizing it.
        return bool(cls._tool_results_since_last_user(request))

    def _wants_browser(self, request):
        if BROWSER_TRIGGER not in self._last_user_message(request).lower():
            return False
        return any(
            (tool.get("function") or {}).get("name") == BROWSER_OPEN_TOOL
            for tool in request.get("tools") or []
        )

    def _browser_state(self, request):
        results = self._tool_results_since_last_user(request)
        if not results:
            if not self._wants_browser(request):
                return None
            url = f"http://127.0.0.1:{self.server.server_address[1]}/browser"
            return BROWSER_OPEN_TOOL, {"url": url}
        if not self._wants_browser(request):
            return None
        if "Browser fixture" not in (results[0].get("content") or ""):
            return "failed"

        count = len(results)
        latest = results[-1].get("content") or ""
        if count == 1:
            return BROWSER_ENTER_TOOL, {"selector": "#browserInput", "value": "Ada"}
        if count == 2:
            if "Entered data into input" not in latest:
                return "failed"
            return BROWSER_CLICK_TOOL, {"selector": "#browserButton"}
        if count == 3:
            if "Clicked button" not in latest:
                return "failed"
            url = f"http://127.0.0.1:{self.server.server_address[1]}/browser-file.txt"
            return BROWSER_DOWNLOAD_TOOL, {"url": url, "filename": "e2e-download.txt"}
        if count == 4:
            if "Downloaded to" in latest and "e2e-download.txt" in latest:
                show_offered = any(
                    (tool.get("function") or {}).get("name") == BROWSER_SHOW_TOOL
                    for tool in request.get("tools") or []
                )
                return (BROWSER_SHOW_TOOL, {}) if show_offered else "final"
            return "failed"
        if count == 5 and "Browser is visible for user input" in latest:
            return "final"
        return "failed"

    def _write_chunk(self, data):
        self.wfile.write(f"{len(data):x}\r\n".encode() + data + b"\r\n")
        self.wfile.flush()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 11434
    server = ThreadingHTTPServer(("127.0.0.1", port), OllamaMockHandler)
    print(f"[mock-ollama] listening on http://127.0.0.1:{port}", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
