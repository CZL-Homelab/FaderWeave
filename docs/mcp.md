# Inspect a mix over MCP

[English home](../README.md) · [中文首页](../README.zh-CN.md)

MCP 默认关闭。`--demo` 提供一份独立的模拟混音。连接本机 Hydra 时，只有明确带上 `--allow-mcp` 才会开放只读查询。客户端能看到通道编号、设置、路由和电平，仍可能由此推测活动时间。只连接你信任的客户端，避免分享启动链接、访问码或会话文件。

The server speaks [MCP 2025-06-18 over stdio](https://modelcontextprotocol.io/specification/2025-06-18/basic/transports). The client starts a Node process. Only JSON-RPC replies go to stdout. No MCP listener is exposed over the network.

## Start with synthetic data

In a client that uses `mcpServers`, replace the example script path with the absolute path to this checkout. Clients with other configuration formats can use the same command and arguments.

```json
{
  "mcpServers": {
    "faderweave": {
      "command": "node",
      "args": ["C:/dev/FaderWeave/services/mcp.mjs", "--demo"]
    }
  }
}
```

Ask the client “Which sends are open to bus.B1?” The demo is a separate instance of **Share music**. Browser edits stay in the browser. Expect `in2` and `in5` on `bus.B1`. The numbers identify slots in the current snapshot.

## Read a running Hydra session

1. Follow the [Hydra setup](../README.md#observe-a-local-hydra-mix). Use `node start.mjs --hydra --allow-mcp --open` for this launch. Enter the Hydra code at the terminal only.
2. Change the last argument in the client configuration to `--live`. Use the **same checkout**. Start or reload the client. The observer shares its existing upstream connection.
3. Call `get_mix` and check that `mode` is `hydra`. `audio` can be null while awaiting status, or false when the master device is off. A live reader never substitutes demo data.
4. Stop the console with **Ctrl+C**. Future tool calls fail until a new opted-in console in that checkout is available. Remove the client entry to stop launching the stdio process.

## Tools

Each tool takes an empty object. Results contain JSON in text content. Extra arguments and unknown tools are rejected.

| Tool | Fields and meaning |
| --- | --- |
| `get_mix` | Mode, master-device state, sample rate, block size, DSP load, strip and bus settings and warnings. Input pan ranges from −100 to +100. |
| `trace_routes` | Configured sends, including gated sends. `from` and `to` are slot IDs. `sendDb` is the send fader. `gate` gives the first applicable gate or `open`. |
| `get_levels` | Latest left and right peak values in dBFS, limited to the Remote meter range of −60 to +6, and the reported mute flag. Missing or expired frames return a tool error. |

`soloConflict` warns that a muted strip is soloed. `monitorOverride` flags selected-bus monitoring. `feedsChanged` names a bus whose configured source set changed between the most recent two complete snapshots. Slot IDs can point to a different source later. Check Hydra before interpreting a result as evidence of sound at a physical output.

## Access and recovery

The reader accepts one JSON request per line, up to 128 KiB in UTF-8 before the newline. A longer request receives a single error and the next line is handled normally. Read replies as you send requests. A slow client pauses further reads until it drains the output.

The console creates a fresh reader key in `.private/mcp-session.json`. The reader uses a local named pipe on Windows and a Unix domain socket on other systems. Each request sends a random challenge. The console returns one redacted snapshot encrypted with AES-256-GCM and bound to that challenge. The reader key stays off the wire. The browser has no HTTP inspection endpoint. The upstream code, browser key, source descriptions, channel and scene names, machine names, media, device paths and audio samples are excluded from tool results.

Keep the checkout private to your OS account. A process that can read the session file can query these values. Your MCP client can store or forward results. No user profile or client settings are changed by the project.

Only one console per checkout can opt in at a time. Normal shutdown removes its own session file. If a crash leaves a stale file, first confirm that no opted-in console is running in that checkout. Then delete just `.private/mcp-session.json` and restart. Avoid printing its contents in diagnostics.
