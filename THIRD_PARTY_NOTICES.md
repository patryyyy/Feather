# Third-party notices

## FreeHand

Feather is a C++ reimplementation of the agent harness described and published by Microsoft in
[microsoft/FreeHand](https://github.com/microsoft/FreeHand), used under the MIT License.

```
MIT License

Copyright (c) Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

Feather does not include FreeHand's Python, JavaScript, HTML or CSS source. The system prompt and wire formats
follow the upstream design so that sessions remain understandable to someone familiar with FreeHand.

## Runtime dependencies

Feather links only libraries that ship with Windows XP and the Visual C++ runtime: Win32, GDI+, WinINet,
CryptoAPI, Common Controls, Shell, COM and the C++ standard library. No third-party source is vendored.