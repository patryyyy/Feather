# What Feather keeps, and what it leaves out

Feather follows FreeHand's model-facing design: one `cmd` tool, a short descriptive prompt, a transcript
the model owns, and a meter. It is not a line-by-line port of the Python and JavaScript repositories.

## Kept

- The `prompt.md` shape, with the transcript path and image-part placeholder substituted at runtime.
- Our own system prompt describes the Windows shell accurately; the model still sees only one `cmd` tool, and it
  also names the workspace that is the default read/write folder.
- Transcript as the source of truth, editable by the model, with `last_good` recovery and crash pairing.
- No plan mode, todo tool, subagent tool, approval prompt or automatic compaction by default.
- The provider wire formats for Responses, Chat Completions and Anthropic Messages, including SSE, retry
  handling, usage accounting, cache tokens and reasoning items where the API exposes them.
- Session directories with `config.json`, `transcript.json`, `prompt.md`, `log/`, `.state/`.
- Per-turn meter: context, total in/cached/out tokens, cost, elapsed time.

## Changed for Windows XP

- **Shell.** FreeHand runs `bash -lc`; Feather executes a temporary `.cmd` through `cmd.exe /d /s /c` and names
  the tool `cmd`, so the model is not led towards POSIX syntax. Tool descriptions and the prompt say so. The
  command's process tree is owned by a job object, so Stop kills children too. Transcripts written by 0.1 sessions
  keep their `bash` calls; only new calls use `cmd`.
- **GUI.** Electron and `freehand web` are replaced by a single Win32 window with a GDI+-painted
  conversation. There is no local HTTP server, HTML, JavaScript or browser.
- **Proxy/TLS.** WinINet is used directly, so the executable imports only `wininet.dll`, which every Windows
  install has; `winhttp.dll` is not needed. `https://` works through the system Schannel, which on XP stops at
  TLS 1.0, so a local gateway over HTTP remains the supported way to reach modern APIs. See `BUILD_XP.md`.
- **Credentials.** A key can be encrypted with DPAPI, in addition to `api_key_env`.
- **Settings.** A native General / Models / Workspaces window replaces the single-provider dialog. Any number
  of providers and models can be registered, each model with a context window and reasoning levels; the
  composer exposes model and effort selectors. A session still uses one protocol at a time, so changing
  protocol on a non-empty session starts a new one instead of converting the transcript (reasoning
  signatures, tool IDs and system-message rules differ).
- **Workspaces.** The sidebar is a workspace tree rather than a flat session list. Workspaces group
  sessions and provide the shell working folder; removing one keeps its files and shows orphaned sessions
  under **Other**.
- **Attachments.** The composer accepts text only. The model can still inspect images with the shell, and a
  transcript edited by the model can contain image parts; provider image conversion is implemented.
- **Compaction.** Optional and basic: a summary request, a recent-item tail, an archive. It is not the
  upstream implementation's full threshold policy.
- **No per-turn undo/snapshots, integrated terminal, Git panel, MCP client, notifications, updater, ACP,
  web export.** Those are frontend/workbench features, or need a richer file-system layer than v0.1 needs.
- **One Feather window.** Feather adopts transcript edits made by another process, but it does not take a
  session-wide advisory lock; avoid running the same session in two windows at once.

## Porting notes

- `src/freehand/runtime` upstream is standard-library Python; Feather's equivalents are
  `src/core/agent.cpp`, `providers.cpp`, `shell.cpp` and `http.cpp`.
- The transcript is provider-native. Feather also keeps the same JSON shape so the files remain readable.
- Some DeepSeek-compatible gateways return tool calls as DSML text instead of `tool_calls`, and StepFun-style
  chat models write them as `<tool_call>` / `<function=>` / `<parameter=>` tags in the message text; the Chat
  provider recognises both, turns them into normal tool calls and keeps the markup out of the transcript.
- Token estimates are used only for display/compaction; exact token counts come from the provider usage.
- The status line's context number is the last request's input token count, as upstream.
- The price table is a snapshot. It will drift; the UI says "cost unknown" rather than inventing a number.