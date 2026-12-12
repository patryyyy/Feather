# Building Feather for Windows XP

Feather targets **Windows XP SP3, 32-bit**, and uses only APIs available there: Win32, GDI+, WinINet,
CryptoAPI, Common Controls v6, Shell and the C++ standard library. No Node.js, Electron, Python or browser is
required to run it.

## Toolchain

The executable must be built with the **Visual Studio 2017/2019/2022 C++ Windows XP support** toolset
(`v141_xp`). A normal `v143` build can be used for development on Windows 10/11, but its runtime is not
guaranteed to load on XP.

Install the toolset from the Visual Studio Installer:

1. **Desktop development with C++**
2. **Individual components** → **C++ Windows XP Support for VS 2017 (v141) tools** (deprecated but still
   available in the installer).

Then use the CMake preset:

```powershell
cmake --preset xp
cmake --build --preset xp
```

or explicitly:

```powershell
cmake -S . -B build-xp -G "Visual Studio 17 2022" -A Win32 -T v141_xp -DFEATHER_XP=ON
cmake --build build-xp --config Release
```

The result is `build-xp/Release/Feather.exe`.

The CMake build links the C/C++ runtime statically by default (`FEATHER_STATIC_RUNTIME=ON`), so the target
machine does not need a Visual C++ redistributable. It also emits `/SUBSYSTEM:WINDOWS,5.01` and embeds the
manifest from `src/ui/app.manifest` (Common Controls v6 and `asInvoker`).

## Development build

On a modern Windows machine, a normal MSVC build is fine for testing the GUI and the agent loop:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release --target feather
.\build\Release\Feather.exe
```

Run the offline tests:

```powershell
cmake --build build --config Release --target feather_tests
.\build\Release\feather_tests.exe
```

The test runner needs no network and does not call a real model.

## TLS on Windows XP

Feather talks to the model over WinINet, so both `http://` and `https://` API bases are supported; there is no
`winhttp.dll` dependency. `https` is negotiated by the system Schannel, and **the reachable TLS versions are the
ones the operating system supports**: a stock Windows XP SP3 machine stops at **TLS 1.0**.

The practical arrangement is a gateway on the same machine or LAN that accepts HTTP (or an
XP-supported TLS connection) and forwards to the provider over modern TLS:

- [LiteLLM](https://docs.litellm.ai/) exposes an OpenAI-compatible endpoint. Point Feather at
  `http://127.0.0.1:4000/v1` and set the provider to **OpenAI Chat Completions** or **OpenAI Responses**,
  depending on the route you expose.
- Ollama and vLLM expose OpenAI-compatible local endpoints.
- A small reverse proxy on a modern machine can terminate HTTPS in both directions and expose an HTTP
  listener only on the LAN. Never expose that listener to the internet.

Feather is not able to add TLS 1.2 to XP; it uses whatever Schannel offers. On Vista or later the same binary
negotiates TLS 1.2, so `https://…` API bases work there directly. If the handshake fails, Feather reports it as
an HTTPS handshake error and says so, instead of a generic network failure.

## XP runtime notes

- GDI+ is part of Windows XP SP3 (`gdiplus.dll`); WinINet (`wininet.dll`) is part of Windows itself.
- The manifest requests Common Controls 6, which gives themed standard controls.
- The process is 32-bit only. XP x64 is not a target.
- The app stores data in `%APPDATA%\Feather`; set `FEATHER_HOME` to use another folder. On XP this is
  normally `C:\Documents and Settings\<user>\Application Data\Feather`.
- Feather uses `GetTickCount`-safe arithmetic and avoids `GetTickCount64`, `SetProcessDPIAware`,
  `std::filesystem`, `PathCch*` and other Vista+ APIs.
- The C++ runtime itself calls `EncodePointer` and `DecodePointer`, which Windows gained in **XP SP2**; on an
  earlier XP the executable reports "the procedure entry point DecodePointer could not be located". The XP build
  therefore links `src/common/xpcompat.asm`, which defines those two import slots as identity functions, and is
  linked with `/SAFESEH:NO` because the assembler module has no handler table. Plain XP SP3 is the supported
  target; this only keeps the loader quiet on older service packs.
- The shell tool invokes `cmd.exe /d /s /c` through a temporary `.cmd` file, waits with a timeout, and owns
  the process tree through a job object, so a stopped turn also stops the command and its children.
- No sandbox: commands run with the user's permissions. Use a restricted XP account or a VM for work you do
  not trust.

## Verifying an XP build

On the XP machine:

1. Copy `Feather.exe` and nothing else; the CRT is static.
2. If GDI+ is missing the app reports a startup error; `wininet.dll` is part of XP itself.
3. Open **Settings → Models**, add a provider with a local HTTP gateway and a model with a context window and
   reasoning levels.
4. Open **Settings → Workspaces**, add the folder Feather should work in.
5. Select the model and effort beside the input, then send a message such as
   `Create a hello.txt file and show its contents.` The conversation displays the
   tool command and output, and the status bar shows context, cost (when the model price is known) and
   elapsed time.