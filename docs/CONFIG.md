# Configuration

The global file is `%APPDATA%\Feather\config.json` (or `$FEATHER_HOME/config.json`). It seeds new sessions;
each session also has its own `config.json`, which the Settings dialog edits. Keys not listed here are
ignored so that a config written by a newer Feather does not break an older one.

```json
{
  "model": "gpt-6-astra",
  "provider": "openai-responses",
  "api_base": "https://api.openai.com/v1",
  "api_key_env": "OPENAI_API_KEY",
  "auth": "auto",
  "stream": true,
  "prompt_cache_key": true,
  "reasoning_effort": "high",
  "reasoning_summary": "",
  "service_tier": "",
  "max_output_tokens": 0,
  "parallel_tool_calls": true,
  "keep_reasoning_items": true,
  "workdir": "C:\\work",
  "bash_timeout_s": 120,
  "tool_output_max_chars": 40000,
  "status_line": true,
  "max_turns": 1000,
  "max_cost_usd": 0,
  "context_window": 0,
  "stream_idle_timeout_ms": 300000,
  "request_max_retries": 3,
  "stream_max_retries": 3,
  "unbounded_connection_retries": true,
  "send_reasoning": "auto",
  "show_reasoning": true,
  "compaction": {
    "enabled": false,
    "threshold_tokens": 0,
    "keep_recent_tokens": 8000
  }
}
```

## Model service

| Key | Meaning |
| --- | --- |
| `model` | Model name sent to the API. A gateway prefix is allowed (`gw-gpt-6-astra`, `deepseek/deepseek-reasoner`). |
| `provider` | `openai-responses` (default), `openai-chat`, or `anthropic`. Fixed for the life of a session. |
| `api_base` | Base URL. Responses appends `/responses`, Chat appends `/chat/completions`, Anthropic appends `/v1/messages`. |
| `api_key_env` | Environment variable holding the key. Ignored when a key is saved in the credential store. |
| `auth` | `auto`, `api_key`, `none`, `chatgpt`, `google`. Feather implements `auto`/`api_key`/`none` through a saved key or `api_key_env`; `chatgpt`/`google` are accepted for config compatibility but need an external token helper. |
| `stream` | Stream Responses/Chat replies as SSE. Anthropic always streams in Feather. |
| `prompt_cache_key` | Send the session ID as `prompt_cache_key` and the `session_id` header. |
| `reasoning_effort` | `none`, `low`, `medium`, `high`, `xhigh`. Provider-specific translation is intentionally small. |
| `reasoning_summary` | Responses: `auto`/`concise`/`detailed`; Anthropic: enables thinking summaries. |
| `service_tier` | Responses: passed through unchanged when non-empty. |
| `max_output_tokens` | Per-call cap. `0` means no cap (Anthropic uses 64k). |
| `parallel_tool_calls` | Responses/Anthropic parallel tool-call choice. |
| `keep_reasoning_items` | Keep encrypted reasoning (Responses) or thinking blocks (Anthropic) in the transcript. |
| `send_reasoning` | Chat: `auto`/`true`/`false`. Feather sends vendor reasoning fields when they are present. |

### Credentials

The Settings dialog saves a key encrypted with **DPAPI for the current Windows account** in
`%APPDATA%\Feather\auth.json` (scheme `dpapi-user`). It is never written to the transcript, journal or a
log. `Clear` deletes the file. If no saved key exists, `api_key_env` is read from the environment.

### Examples

Local LiteLLM / Ollama gateway over HTTP:

```json
{
  "provider": "openai-chat",
  "api_base": "http://127.0.0.1:4000/v1",
  "model": "local-model",
  "api_key_env": "LITELLM_MASTER_KEY"
}
```

Anthropic direct:

```json
{
  "provider": "anthropic",
  "api_base": "https://api.anthropic.com",
  "model": "claude-opus-5-5",
  "api_key_env": "ANTHROPIC_API_KEY"
}
```

OpenAI-compatible Chat provider with a gateway that reports usage in `usage.cost`:

```json
{
  "provider": "openai-chat",
  "api_base": "https://openrouter.ai/api/v1",
  "model": "anthropic/claude-sonnet-5-5",
  "api_key_env": "OPENROUTER_API_KEY"
}
```

## Execution and context

| Key | Meaning |
| --- | --- |
| `workdir` | Working folder for the shell and relative paths. Empty means a persistent folder under `%APPDATA%\Feather\workspaces\<session>`. |
| `bash_timeout_s` | Default command timeout, 1–86400. A tool call may pass `timeout_s`. |
| `tool_output_max_chars` | A longer result is truncated in the middle; the full text stays in `log/outputs`. |
| `status_line` | Append the turn/context/tokens/cost/elapsed note after each turn. |
| `max_turns` | Loop iterations per user message. |
| `max_cost_usd` | Stop the loop when the accumulated known cost reaches this. `0` disables it. |
| `context_window` | Display-only window size; used for the `context N / W` status and compaction threshold. |
| `stream_idle_timeout_ms` | Reconnect if no reply data arrives for this long (keep-alive pings do not count as data). |
| `request_max_retries` / `stream_max_retries` | Retry counts for HTTP requests and stream reconnects. |
| `unbounded_connection_retries` | Keep waiting for a lost network (bounded stream retries still apply). |
| `show_reasoning` | UI preference: show reasoning/thinking blocks. |

## Compaction

Off by default, matching FreeHand. Turn it on in Settings or with:

```json
"compaction": { "enabled": true, "threshold_tokens": 120000, "keep_recent_tokens": 12000 }
```

The threshold is used when positive; otherwise 90% of `context_window`, otherwise 100000. Feather also
attempts a last-resort compaction when the API reports that the context no longer fits. A summary replaces
the earlier items with one user message and keeps the most recent items; the original transcript is
archived under `log/compaction-*.json`.

## Pricing

`pricing.cpp` contains standard per-million-token prices for the current model families, including cached
input and cache-write rates and long-context tiers. Unknown model names show `cost unknown`. A gateway can
report its own cost (`usage.cost` for Chat, `usage.cost_usd` for Responses) and Feather uses it when there
is no built-in price.

## Data and privacy

No telemetry. Feather talks only to `api_base` (and whatever the model's commands talk to). Crash
transcripts, credentials and logs stay in the data folder. `log/journal.jsonl` records the commands the
model ran and their output paths; treat it as sensitive if the task handled secrets.