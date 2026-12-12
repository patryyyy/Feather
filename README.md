# Feather

Feather is a native C++ port of the [Microsoft FreeHand](https://github.com/microsoft/FreeHand) agent harness
for **Windows XP SP3**.

It keeps FreeHand's central idea: give the model a small runtime description, one `cmd` tool, its own editable
transcript, and a meter for context, cost and time. The web/Electron frontend is not part of Feather. The desktop
experience is a single Win32 program built with GDI+ and the classic Windows controls, so it runs on a machine
that has no Node.js, Electron or modern browser.

```
Feather.exe  ── one agent loop ──▶  model API (Responses / Chat Completions / Messages)
     │                 │
     │                 └── cmd.exe (the "cmd" tool) + transcript.json the model can edit
     └── native Win32 window: workspaces, sessions, conversation, composer, meter, settings
```

![Feather running on Windows](docs/assets/feather-window.png)

## What is here

- **Native core, no frontend layer.** No HTML, JavaScript, Electron or local web server.
- **One tool: `cmd`.** It runs `cmd.exe /d /s /c` on Windows XP, and the tool name, description and prompt all say
  so, so the model writes Windows syntax instead of POSIX shell. The command may set `timeout_s`.
- **Editable context.** `transcript.json` is written after every turn. If the model edits it, Feather adopts the
  edit before the next call, with a last-good copy for recovery.
- **Providers and models.** Add any number of providers (OpenAI Chat Completions, OpenAI Responses or Anthropic
  Messages) and any number of models per provider. Each model has its own context window and reasoning levels.
  The composer has a model selector and a reasoning-effort selector.
- **Workspaces.** The left sidebar is a workspace tree; each workspace groups its sessions and provides the shell's
  working folder. Workspaces are added or removed in Settings without deleting files.
- **A meter.** Context tokens, cache hits, cost, elapsed time and turn number, using a built-in price table.
- **Native GUI.** Streaming text, reasoning display, tool activity, stop, encrypted per-provider credentials, and a
  Windows XP visual style.
- **Offline tests.** JSON, SSE, pricing, sessions, settings, DPAPI credentials and the shell run without a model.

## Quick start

1. Build with the Visual Studio XP toolset as described in [docs/BUILD_XP.md](docs/BUILD_XP.md).
2. Run `Feather.exe`. On first launch it creates `%APPDATA%\Feather` and one workspace.
3. Open **Settings** (`Ctrl+,`). On **Models**, add a provider (name, protocol, Base URL, API key) and at least one
   model (name, context window, reasoning levels). On **Workspaces**, add the folder(s) Feather should work in.
   Keys are encrypted per provider with DPAPI; `api_key_env` is also supported.
4. Select the model and reasoning effort beside the message box, type a message and press **Enter**.
   **Shift+Enter** inserts a newline; **Esc** stops the turn.

If the machine can only speak TLS 1.0 (stock Windows XP), point `api_base` at a local gateway such as LiteLLM over
HTTP. Feather speaks the same OpenAI/Anthropic HTTP formats, so a loopback gateway is enough. See
[docs/BUILD_XP.md](docs/BUILD_XP.md#tls-on-windows-xp).

## Layout

```
src/common/    JSON, UTF-8, SHA-256, base64, files
src/core/      app settings, registry, sessions, providers, HTTP/SSE, shell, pricing, agent loop
src/ui/        Win32 window, workspace tree, GDI+ conversation view, settings window, resources
tests/         offline tests
docs/          architecture, XP build notes, configuration, differences from FreeHand
```

## Upstream and license

Feather is an independent reimplementation inspired by FreeHand (MIT, Microsoft). It is not affiliated with or
endorsed by Microsoft. The MIT license and the upstream notice are in [LICENSE](LICENSE) and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Feather has **no sandbox**. The model's commands run with your permissions, exactly as in FreeHand. Use a VM or a
restricted account for untrusted work.