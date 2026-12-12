"""Fake Responses/Chat/Anthropic endpoints for Feather integration checks.

One scripted turn: first call asks for `bash`, the call with that tool result replies.
Usage: python tools/fake_model_server.py [port]
"""
from __future__ import annotations

import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

LOG = Path(__file__).resolve().parent.parent / "build" / "fake-model-requests.jsonl"


def sse(payload, event=None) -> bytes:
    head = b""
    if event:
        head = b"event: " + event.encode() + b"\n"
    return head + b"data: " + json.dumps(payload).encode("utf-8") + b"\n\n"


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        body = json.loads(raw or b"{}")
        with LOG.open("a", encoding="utf-8") as f:
            f.write(json.dumps({"path": self.path, "body": body}) + "\n")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Connection", "close")
        self.end_headers()
        if self.path.endswith("/responses"):
            self.handle_responses(body)
        elif self.path.endswith("/chat/completions"):
            self.handle_chat(body)
        elif self.path.endswith("/messages"):
            self.handle_anthropic(body)
        else:
            self.wfile.write(b"data: {}\n\n")

    def handle_responses(self, body):
        has_output = any(
            isinstance(item, dict) and item.get("type") == "function_call_output"
            for item in body.get("input", [])
        )
        if not has_output:
            text = "I'll check the folder."
            command = ("ping -n 30 127.0.0.1 >nul" if body.get("model") == "fake-slow"
                       else "echo responses-ok")
            output = [
                {"type": "message", "id": "msg_1", "role": "assistant",
                 "content": [{"type": "output_text", "text": text}]},
                {"type": "function_call", "id": "fc_1", "call_id": "call_1", "name": "bash",
                 "arguments": json.dumps({"command": command, "description": "Run responses test",
                                          "timeout_s": 120})},
            ]
        else:
            text = "Done. The command printed `responses-ok`."
            output = [{"type": "message", "id": "msg_2", "role": "assistant",
                       "content": [{"type": "output_text", "text": text}]}]
        for piece in [text[i:i + 9] for i in range(0, len(text), 9)]:
            self.wfile.write(sse({"type": "response.output_text.delta", "delta": piece}))
        for index, item in enumerate(output):
            self.wfile.write(sse({"type": "response.output_item.done", "output_index": index, "item": item}))
        self.wfile.write(sse({"type": "response.completed", "response": {
            "id": "resp_fake", "status": "completed", "model": "fake-responses", "output": output,
            "usage": {"input_tokens": 123, "input_tokens_details": {"cached_tokens": 0},
                      "output_tokens": 42}}}))
        self.wfile.flush()

    def handle_chat(self, body):
        has_output = any(m.get("role") == "tool" for m in body.get("messages", []))
        if not has_output:
            chunks = [
                {"choices": [{"index": 0, "delta": {"role": "assistant", "content": "I'll check. "}}]},
                {"choices": [{"index": 0, "delta": {"content": "Running the test now."}}]},
                {"choices": [{"index": 0, "delta": {"tool_calls": [{
                    "index": 0, "id": "call_chat_1", "type": "function",
                    "function": {"name": "bash", "arguments": json.dumps(
                        {"command": "echo chat-ok", "description": "Run chat test", "timeout_s": 15})}}]}}]},
                {"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}],
                 "usage": {"prompt_tokens": 111, "completion_tokens": 33,
                           "prompt_tokens_details": {"cached_tokens": 0},
                           "completion_tokens_details": {"reasoning_tokens": 0}}},
            ]
        else:
            chunks = [
                {"choices": [{"index": 0, "delta": {"content": "Done. The command printed "}}]},
                {"choices": [{"index": 0, "delta": {"content": "`chat-ok`."},
                              "finish_reason": "stop"}],
                 "usage": {"prompt_tokens": 222, "completion_tokens": 14}},
            ]
        for chunk in chunks:
            self.wfile.write(sse(chunk))
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def handle_anthropic(self, body):
        has_output = any(
            isinstance(m, dict) and m.get("role") == "user" and isinstance(m.get("content"), list)
            and any(isinstance(b, dict) and b.get("type") == "tool_result" for b in m["content"])
            for m in body.get("messages", [])
        )
        self.wfile.write(sse({"type": "message_start", "message": {
            "id": "msg_fake", "model": "fake-claude",
            "usage": {"input_tokens": 100, "cache_read_input_tokens": 5,
                      "cache_creation_input_tokens": 2, "output_tokens": 0}}}, "message_start"))
        if not has_output:
            self.wfile.write(sse({"type": "content_block_start", "index": 0,
                                  "content_block": {"type": "text", "text": ""}}, "content_block_start"))
            self.wfile.write(sse({"type": "content_block_delta", "index": 0,
                                  "delta": {"type": "text_delta", "text": "I'll check. "}}, "content_block_delta"))
            self.wfile.write(sse({"type": "content_block_stop", "index": 0}, "content_block_stop"))
            self.wfile.write(sse({"type": "content_block_start", "index": 1,
                                  "content_block": {"type": "tool_use", "id": "toolu_1", "name": "bash",
                                                    "input": {}}}, "content_block_start"))
            args = json.dumps({"command": "echo anthropic-ok", "description": "Run Anthropic test",
                               "timeout_s": 15})
            self.wfile.write(sse({"type": "content_block_delta", "index": 1,
                                  "delta": {"type": "input_json_delta", "partial_json": args}},
                                 "content_block_delta"))
            self.wfile.write(sse({"type": "content_block_stop", "index": 1}, "content_block_stop"))
            self.wfile.write(sse({"type": "message_delta",
                                  "delta": {"stop_reason": "tool_use"},
                                  "usage": {"output_tokens": 21}}, "message_delta"))
        else:
            text = "Done. The command printed `anthropic-ok`."
            self.wfile.write(sse({"type": "content_block_start", "index": 0,
                                  "content_block": {"type": "text", "text": ""}}, "content_block_start"))
            for piece in [text[i:i + 8] for i in range(0, len(text), 8)]:
                self.wfile.write(sse({"type": "content_block_delta", "index": 0,
                                      "delta": {"type": "text_delta", "text": piece}}, "content_block_delta"))
            self.wfile.write(sse({"type": "content_block_stop", "index": 0}, "content_block_stop"))
            self.wfile.write(sse({"type": "message_delta", "delta": {"stop_reason": "end_turn"},
                                  "usage": {"output_tokens": 17}}, "message_delta"))
        self.wfile.write(sse({"type": "message_stop"}, "message_stop"))
        self.wfile.flush()


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8766
    LOG.parent.mkdir(parents=True, exist_ok=True)
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    print(f"fake model server listening on http://127.0.0.1:{port}", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()