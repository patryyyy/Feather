# Architecture

Feather is a native C++ reimplementation of the FreeHand agent harness. It deliberately has no browser
frontend and no embedded web server.

```
src/
  common/
    json.*        dependency-free JSON parser/writer, insertion-ordered objects
    util.*        UTF-8/UTF-16, base64, SHA-256, files, paths, clock helpers
  core/
    paths.*       %APPDATA%\Feather, sessions, workspaces, data files
    appsettings.* provider/model registry, workspaces, general settings
    config.*      resolved session settings, JSON persistence, DPAPI credential store
    session.*     one session directory, transcript, metadata, journal
    pricing.*     built-in model prices and cost arithmetic
    http.*        WinINet transport (http and https) and SSE framing
    providers.*   Responses, Chat Completions, Anthropic Messages
    shell.*       hidden cmd.exe process + job object + timeout
    agent.*       the ReAct loop, transcript adoption, retry policy, meter
  ui/
    theme.*       GDI+ fonts, colours, DPI scaling, Win32 fonts
    chatview.*    custom-painted conversation, markdown-lite blocks, scrolling
    mainwindow.*  sessions sidebar, header, composer, status bar, menus
    settings.*    modal Settings window: General / Models / Workspaces
    resources.rc  icon, manifest, accelerator table, dialog template
    app.manifest  Common Controls v6, asInvoker
  main.cpp        GDI+/COM startup and the Win32 message loop
```

## Session directory

Each session lives in `%APPDATA%\Feather\sessions\<id>` (or `FEATHER_HOME`):

```
session.json                 small record shown in the sidebar
config.json                  resolved provider/model/workspace settings for this session
prompt.md                    the system prompt for this session
transcript.json              {"items": [...]} — the authoritative context
log/journal.jsonl            every user turn, model call, tool call/result, edit
log/harness.log              human-readable log
log/outputs/tNNN_cK.txt      full command output
log/outputs/tNNN_cK.txt.cmd  the temporary command script (kept for inspection)
log/result.md                final status and reply
.state/meta.json             counters, usage, cost, hashes, status
.state/transcript.last_good.json   last transcript the API accepted
```

`transcript.json` is the contract. The model can edit, shorten or reorganise it with the `cmd` tool.
Before every model call Feather hashes the file; if it changed, the edited prefix replaces the in-memory
prefix and the items appended since the last save (this turn's output) stay at the end. A developer/user
note tells the model what was adopted. If the API rejects the edit, Feather puts the transcript back the way
it was before the edit, notes the error and continues. A crash leaves a valid transcript and the next
start pairs any unanswered tool call with an error result.

## The loop

`Agent::RunTurn`:

1. Append the person's message, save the transcript, increment the turn counter.
2. Adopt any transcript edit, optionally compact near the context limit.
3. Call the provider with retries for transport errors, rate limits and failed streams.
4. Account usage/cost, detect refusals, empty replies and incomplete responses.
5. Append assistant items; for each `cmd` call run the command and append its result.
6. Append a one-line harness status note (turn, context, tokens, cost, elapsed) when enabled.
7. Save transcript and metadata; repeat until a reply without tool calls ends the turn.

The loop has no planner, todo tool, subagent tool, approval prompt or automatic compaction by default.
Compaction is opt-in, with a last-resort summarisation only when the context actually overflows.

## Providers

The transcript is stored in the provider's native format:

- **OpenAI Responses** (`openai-responses`): item list with `message`, `function_call`,
  `function_call_output`, `reasoning`; streamed as Responses SSE; reasoning is kept only with
  `encrypted_content`.
- **OpenAI Chat Completions** (`openai-chat`): `messages` with `tool_calls`/`tool`; streamed as
  `choices[].delta`.
- **Anthropic Messages** (`anthropic`): `messages` with text/thinking/tool_use/tool_result blocks;
  streamed as Messages SSE, with prompt-cache breakpoints on the top-level request.

A session uses one provider format at a time. The model selector and Settings start a new session when the
protocol changes on a non-empty conversation, rather than silently mangling the history. Switching between
models of the same protocol keeps the transcript and updates the context window and reasoning levels.

## Shell tool

One tool, `cmd`, with `command`, `description` and optional `timeout_s`. On Windows XP the command is
executed as:

```
cmd.exe /d /s /c ""C:\...\log\outputs\t001_c1.txt.cmd""
```

The command is written to the `.cmd` file in the system OEM code page, the child gets a hidden window, a
single stdout+stderr pipe and a job object. `Stop` terminates the job, so children launched by the model die
with it. Output is decoded back to UTF-8 (UTF-8 is preserved when the output already is UTF-8; otherwise the
OEM code page is used), truncated in the middle for the transcript, and kept in full in `log/outputs`.

## Meter

`Usage` is normalised to Responses-shaped input/cached/cache-write/output token counts. `pricing.cpp` has
the same family of standard prices as FreeHand; unknown models show `cost unknown` rather than a guess.
The status bar shows context tokens, cache hits, cumulative tokens, cost and elapsed time. With a local
gateway that reports usage, the numbers are the gateway's; they are not a provider bill.

## Threading and UI

The Win32 UI owns the main thread. One worker thread runs a turn; synchronization uses Win32 critical
sections and `CreateThread` rather than STL synchronization, so the build does not depend on Vista-only
thread primitives. Deltas are batched under a lock into one posted notification; tool starts/ends, status
snapshots and turn ends are separate posted messages. The conversation view is a custom-painted child that
re-lays out GDI+ text blocks on resize and streams. Workspace/session switching, model switching, settings,
folder changes and new sessions are disabled while a turn is running; Stop is always available.

## Workspaces and sessions

`settings.json` is the provider/model and workspace registry. The left sidebar is a tree: workspace roots
contain their sessions. A session's `config.json` stores `workspace_id`; sessions from before the registry
are grouped by their `workdir` or, if no workspace matches, under **Other**. Removing a workspace never
deletes the folder or its sessions. The composer's model selector writes the chosen provider/model IDs and
resolved endpoint into the current session config; the effort selector writes `reasoning_effort`.

## Security boundary

There is none beyond the user's account. The model's commands run as the user, with the user's files,
network and environment. This matches FreeHand's stated model and is why the README recommends a VM or a
restricted account for untrusted work. Repository content (for example a README with instructions) is
untrusted input to the model.