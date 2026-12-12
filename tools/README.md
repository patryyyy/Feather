# Tools

- `fake_model_server.py` — a scripted local server for integration checks. It implements enough of the
  OpenAI Responses, OpenAI Chat Completions and Anthropic Messages streaming formats to ask for one `bash`
  call and then reply. Point a test `config.json` at `http://127.0.0.1:8766` and launch Feather with
  `FEATHER_HOME` set to the test folder:

  ```powershell
  python tools/fake_model_server.py 8766
  $env:FEATHER_HOME = "$PWD\build\fake-home"
  .\build\Release\Feather.exe
  ```

  `model: "fake-slow"` makes the scripted shell command a 30-second `ping`, for exercising **Stop**.

- `make_icon.py` — regenerates `src/ui/feather.ico` from a small vector-ish description, with 16/24/32/48/64
  sizes and 4x supersampling. It uses only the Python standard library.