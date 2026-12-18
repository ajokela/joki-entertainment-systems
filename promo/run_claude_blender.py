#!/usr/bin/env python3
"""Run Claude CLI against the local Blender MCP server with live streamed progress."""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) < 2:
        print("Usage: run_claude_blender.py <prompt_file> [extra_text]", file=sys.stderr)
        return 2

    root = Path(__file__).resolve().parent.parent
    prompt_path = Path(sys.argv[1])
    prompt = prompt_path.read_text(encoding="utf-8")
    if len(sys.argv) > 2:
        prompt += "\n\n" + " ".join(sys.argv[2:])

    cmd = [
        "claude",
        "-p",
        "--model",
        "sonnet",
        "--mcp-config",
        str(root / ".mcp.json"),
        "--strict-mcp-config",
        "--effort",
        "medium",
        "--allowedTools",
        "mcp__blender__*,Write,Edit,Read",
        "--disallowedTools",
        "Bash,Glob,Grep",
        "--permission-mode",
        "acceptEdits",
        "--output-format",
        "stream-json",
        "--verbose",
        "--",
        prompt,
    ]

    proc = subprocess.Popen(
        cmd,
        cwd=str(root),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    assert proc.stdout is not None
    final_ok = True
    for raw in proc.stdout:
        line = raw.strip()
        if not line:
            continue
        try:
            d = json.loads(line)
        except Exception:
            print(line, flush=True)
            continue
        t = d.get("type")
        if t == "assistant":
            for c in d.get("message", {}).get("content", []):
                ct = c.get("type")
                if ct == "tool_use":
                    name = c.get("name")
                    inp = c.get("input", {})
                    extra = ""
                    if isinstance(inp, dict) and inp.get("file_path"):
                        extra = f" ({inp.get('file_path')})"
                    print(f"[CLAUDE->TOOL] {name}{extra}", flush=True)
                elif ct == "text" and c.get("text"):
                    txt = c.get("text", "").strip().replace("\n", " ")[:260]
                    print(f"[CLAUDE] {txt}", flush=True)
        elif t == "user":
            for c in d.get("message", {}).get("content", []):
                if c.get("type") == "tool_result":
                    err = c.get("is_error")
                    txt = str(c.get("content", ""))[:260].replace("\n", " | ")
                    print(f"[TOOL->CLAUDE] err={err} {txt}", flush=True)
        elif t == "result":
            final_ok = not bool(d.get("is_error"))
            dur = d.get("duration_ms")
            print(f"[RESULT] ok={final_ok} dur={dur}ms", flush=True)
            res = d.get("result", "")
            if res:
                print(res, flush=True)

    rc = proc.wait()
    return 0 if (rc == 0 and final_ok) else (rc if rc != 0 else 1)


if __name__ == "__main__":
    raise SystemExit(main())
