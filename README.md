# Feather

Feather is a native C++ port of the [Microsoft FreeHand](https://github.com/microsoft/FreeHand) agent harness
for **Windows XP SP3**.

It keeps FreeHand's central idea: give the model a small runtime description, one `bash` tool, its own editable
transcript, and a meter for context, cost and time. The web/Electron frontend is not part of Feather. The desktop
experience is a single Win32 program built with GDI+ and the classic Windows controls, so it runs on a machine
that has no Node.js, Electron or modern browser.

```
Feather.exe  ── one agent loop ──▶  model API (Responses / Chat Completions / Messages)
     │                 │
     │                 └── cmd.exe (the "bash" tool) + transcript.json the model can edit
     └── native Win32 window: sessions, conversation, composer, meter, settings
```

![Feather running on Windows](docs/assets/feather-window.png)

## What is here

- **Native core, no frontend layer.** No HTML, JavaScript, Electron or local web server.
- **One tool: `bash`.** On POSIX FreeHand runs `bash -lc`; Feather runs `cmd.exe /d /s /c` on Windows XP while keeping
  the same transcript format and tool name. The command may set `timeout_s`.
- **Editable context.** `transcript.json` is written after every turn. If the model edits it, Feather adopts the
  edit before the next call, with a last-good copy for recovery.
- **Providers.** OpenAI Responses API (default), OpenAI-compatible Chat Completions, and Anthropic Messages, all
  streamed over HTTPS (or HTTP for a local gateway).
- **A meter.** Context tokens, cache hits, cost, elapsed time and turn number, using a built-in price table with an
  override in `config.json`.
- **Native GUI.** Sessions, streaming text, reasoning display, tool activity, stop, model/settings dialog, project
  folder picker, encrypted credential storage, and a Windows XP visual style.
- **Offline tests.** JSON, SSE, pricing and path handling run without any network access.

## Quick start

1. Build with the Visual Studio XP toolset as described in [docs/BUILD_XP.md](docs/BUILD_XP.md).
2. Run `Feather.exe`. On first launch it creates `%APPDATA%\Feather`.
3. Open **Settings** (`Ctrl+,`), choose a provider, model, API base and working folder, and enter an API key.
   Feather encrypts the key with DPAPI and stores it in `auth.json`; `api_key_env` is also supported.
4. Type a message and press **Enter**. **Shift+Enter** inserts a newline; **Esc** stops the turn.

If the machine can only speak TLS 1.0 (stock Windows XP), point `api_base` at a local gateway such as LiteLLM over
HTTP. Feather speaks the same OpenAI/Anthropic HTTP formats, so a loopback gateway is enough. See
[docs/BUILD_XP.md](docs/BUILD_XP.md#tls-on-windows-xp).

## Layout

```
src/common/    JSON, UTF-8, SHA-256, base64, files
src/core/      config, session, providers, HTTP/SSE, shell, pricing, agent loop
src/ui/        Win32 window, GDI+ conversation view, settings dialog, resources
tests/         offline tests
docs/          architecture, XP build notes, configuration, differences from FreeHand
```

## Upstream and license

Feather is an independent reimplementation inspired by FreeHand (MIT, Microsoft). It is not affiliated with or
endorsed by Microsoft. The MIT license and the upstream notice are in [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Feather has **no sandbox**. The model's commands run with your permissions, exactly as in FreeHand. Use a VM or a
restricted account for untrusted work.