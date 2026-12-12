# Configuration

Feather keeps the provider/model registry in `%APPDATA%\Feather\settings.json` (or
`$FEATHER_HOME/settings.json`). The **Settings** window edits this file through three pages:

- **General** — reasoning visibility, streaming, automatic compaction, shell timeout.
- **Models** — providers and their models. A provider has a name, API protocol, Base URL, API key and optional
  key environment variable. A model has a name, context window and reasoning levels.
- **Workspaces** — the folders that group sessions.

API keys are **not** in `settings.json`. They are encrypted with DPAPI for the current Windows account and
stored per provider in `auth.json`. The Models page shows the saved key in a password field; leaving it
blank removes it, and **Clear** empties the editor.

## settings.json

```json
{
  "version": 2,
  "providers": [
    {
      "id": "p-1",
      "name": "Local gateway",
      "protocol": "openai-chat",
      "base_url": "http://127.0.0.1:4000/v1",
      "api_key_env": "GATEWAY_API_KEY",
      "models": [
        {
          "id": "m-1",
          "name": "model-name",
          "context_window": 128000,
          "reasoning_levels": ["off", "low", "medium", "high"]
        }
      ]
    }
  ],
  "workspaces": [
    { "id": "w-1", "name": "Demo project", "path": "C:\\work\\demo" }
  ],
  "selected_workspace": "w-1",
  "general": {
    "show_reasoning": true,
    "stream": true,
    "compaction": false,
    "cmd_timeout_s": 120,
    "stream_idle_timeout_ms": 300000
  }
}
```

IDs are generated once and referenced by sessions. Renaming a provider or model in Settings updates the
display; existing sessions keep working through the IDs. Do not reuse an ID for a different provider or
workspace.

### Providers

| Key | Meaning |
| --- | --- |
| `name` | Label in the model selector and the conversation header. |
| `protocol` | `openai-chat` (Chat Completions), `openai-responses` (Responses), or `anthropic` (Messages). |
| `base_url` | Base URL. Chat appends `/chat/completions`, Responses appends `/responses`, Anthropic appends `/v1/messages` (or `/messages` when the base already ends in `/v1`). |
| `api_key_env` | Optional environment variable used when no saved key exists. |
| `models` | Ordered list shown in the model selector. |

The model selector beside the composer lists every model as **Provider / model**. Changing it updates the
session's protocol, Base URL, context window and reasoning levels. Changing protocol on a conversation that
already has messages starts a new session, because the three APIs store different transcript formats.
Chat endpoints that return DeepSeek-style DSML tool calls as text are recognised and converted to normal
tool calls; the markup is kept out of the transcript.

### Models

| Key | Meaning |
| --- | --- |
| `name` | The model ID sent to the API. |
| `context_window` | Shown by the context meter and used to estimate compaction. |
| `reasoning_levels` | The values offered by the effort menu, e.g. `off`, `low`, `high`, `max`. The selected value is sent to the provider as `reasoning_effort`; Chat maps `off` to `none` for compatibility, and Anthropic turns thinking off. |

The effort menu is repopulated from the selected model. A value is stored in the session's `config.json` as
`reasoning_effort`, so sessions keep their choice when reopened.

### Workspaces and sessions

A workspace is a folder. The left sidebar is a tree: each workspace is a root, and its sessions are
children. **New session** uses the active workspace. Selecting a workspace root opens its most recent
session, or creates one if it has none. Sessions whose workspace was removed are grouped under **Other**;
their files are untouched.

Adding a workspace uses the system folder picker. Removing one only removes it from the registry; it never
deletes the folder, its sessions or its logs.

## Per-session files

Each session still owns `sessions/<id>/config.json` and `transcript.json`. That config is a resolved
snapshot plus references:

```json
{
  "provider_id": "p-1",
  "model_id": "m-1",
  "workspace_id": "w-1",
  "provider": "openai-chat",
  "api_base": "http://127.0.0.1:4000/v1",
  "model": "model-name",
  "context_window": 128000,
  "reasoning_levels": ["off", "low", "medium", "high"],
  "reasoning_effort": "high",
  "workdir": "C:\\work\\demo",
  ...
}
```

Editing it with the model's shell tool is allowed, but the normal path is the model selector, effort menu
and Settings. The transcript format remains the provider-native format documented in
[ARCHITECTURE.md](ARCHITECTURE.md).

## General settings

| Key | Meaning |
| --- | --- |
| `show_reasoning` | Show reasoning/thinking blocks in the conversation. |
| `stream` | Use streaming SSE. Anthropic always streams in Feather. |
| `compaction` | Opt-in automatic compaction near the limit. |
| `cmd_timeout_s` | Default command timeout. `bash_timeout_s` is still read for old files. |
| `stream_idle_timeout_ms` | Reconnect when no reply data arrives for this long. |

Advanced session keys (`max_output_tokens`, `max_turns`, `max_cost_usd`, `request_max_retries`,
`tool_output_max_chars`, `keep_reasoning_items`, `service_tier`, …) retain their defaults unless edited in a
session's `config.json`. See the resolved example above and the earlier FreeHand config documentation.

## Credentials

- Saved key: DPAPI, per provider, in `auth.json`:

  ```json
  { "scheme": "dpapi-user", "keys": { "p-1": "<base64 DPAPI blob>" } }
  ```

- No saved key: the process environment variable named by `api_key_env`.
- No key at all: no `Authorization` header (useful for a local gateway). Anthropic requires one and reports
  a 401 otherwise.
- Clearing a provider removes its key; removing a provider removes its key at the next Settings save.

## Migration from Feather 0.1

If `settings.json` is absent but the old single-provider `config.json` exists, Feather creates one
provider and one workspace from it, links the legacy credential to that provider, and leaves the old files
in place. The first session loaded is matched to the migrated provider/model by protocol and Base URL and
gets the new IDs written to its session config.

## TLS on Windows XP

Stock XP Schannel supports TLS 1.0. Modern provider endpoints need TLS 1.2, so use a local gateway over HTTP
(or an updated TLS stack). See [BUILD_XP.md](BUILD_XP.md#tls-on-windows-xp).