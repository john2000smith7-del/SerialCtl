# Third-party notices

## Qt 5.15.2 (qtbase, qtdeclarative, qtquickcontrols2)

SerialCtl V3.0.0 图形界面使用开源版 Qt 5.15.2（`qtbase`、`qtdeclarative`、`qtquickcontrols2` 三个官方源码模块，以 `-opensource -confirm-license -static -static-runtime -no-opengl` 从固定源码包构建，见仓库 `scripts/ensure-qt-static.ps1`）。Qt 5.15 开源版遵循 GNU LGPL v3 / GNU GPL v3 许可协议（<https://www.gnu.org/licenses/lgpl-3.0.html>）。

官方源码来源及校验摘要（SHA-256）：

- `qtbase-everywhere-src-5.15.2.tar.xz` (`909fad2591ee367993a75d7e2ea50ad4db332f05e1c38dd7a5a274e156a4e0f8`): https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz
- `qtdeclarative-everywhere-src-5.15.2.tar.xz` (`c600d09716940f75d684f61c5bdaced797f623a86db1627da599027f6c635651`): https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz
- `qtquickcontrols2-everywhere-src-5.15.2.tar.xz` (`671b6ce5f4b8ecc94db622d5d5fb29ef4ff92819be08e5ea55bfcab579de8919`): https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz

## PuTTY / Plink / PSFTP 0.85

SSH 和 SFTP 功能使用 PuTTY 项目的 `plink.exe` 与 `psftp.exe`。其中 `plink.exe` 应用了项目内保存的终端尺寸同步补丁，`psftp.exe` 应用了精确文件名列表、安全重命名和 UTF-8 本地路径补丁；补丁及可复现构建说明位于 `third_party/putty`。许可证全文随交付包保存为 `PUTTY-LICENCE.txt`。

来源：https://www.chiark.greenend.org.uk/~sgtatham/putty/

## Tftpd32 4.74

TFTP 文件服务功能使用原版未修改的 Tftpd32 4.74 (`tftpd32.exe`，随程序资源内嵌并在运行时以 `tftp32.exe` 托管启动)，许可证为 EUPL v1.1，来源及说明位于 `third_party/tftpd32`。

来源：https://github.com/PJO2/tftpd64/releases/tag/v4.74

## YY-Thunks 1.2.1

用于兼容 Windows 7，MIT License。许可证全文随交付包保存为 `YY-THUNKS-LICENSE.txt`。

来源：https://github.com/Chuyu-Team/YY-Thunks

## nlohmann/json 3.11.3

MIT; `JSON-LICENSE.txt`。来源：https://github.com/nlohmann/json/releases/tag/v3.11.3

## miniz 3.0.2 (tinfl)

ZIP 更新提取使用静态集成的低层 DEFLATE 解码器，MIT License。来源：https://github.com/richgel999/miniz/tree/3.0.2；仅 tinfl 源码，适配说明见 third_party/miniz/README.md，许可证随包保存为 MINIZ-LICENSE.txt。

## NI-VISA 18.0 Runtime

Copyright © 2018 National Instruments Corporation. All Rights Reserved.

USB 电源功能通过原生 VISA C API 访问 PC USB 总线。NI-VISA Runtime 单独安装，安装及使用遵循 NI 随运行时提供的许可证。

- 下载：https://www.ni.com/en/support/downloads/drivers/download/unpackaged.ni-visa.306118.html
- Win7 支持：https://download.ni.com/support/softlib/visa/NI-VISA/18.0/Windows/readme.html
- 部署说明：https://knowledge.ni.com/KnowledgeArticleDetails?id=kA0VU00000043tl0AA&l=en-US

此安装包包含厂商所需的 x86/x64 组件；SerialCtl 与 PuTTY 运行程序仅提供 x64。

## AI companion artwork — whale maid

The optional AI companion is a noncommercial derivative of the Q-style whale-maid artwork from <https://github.com/fornarwhal/deepseek-whale-girl-icon> (improved-1.png). Original character OC “溟月”: 上善无形; DeepSeek derivative: ZipZipPipe; repaired artwork: QYQCAMIAO. The SerialCtl companion's new poses and animation atlas were created from that reference with AI assistance. They are distributed under **Creative Commons Attribution–NonCommercial–ShareAlike 4.0 International**: <https://creativecommons.org/licenses/by-nc-sa/4.0/>. This artwork license is separate from the application code license. No official DeepSeek affiliation is implied. Source/provenance and atlas geometry are recorded in src/app/assets/ai-pet.json. The first 15 cells of ai-pet-actions.png are additional whale-girl derivatives subject to the same artwork terms. The next 12 cells depict Capylulu based on a user-supplied visual reference. Capylulu is a character of 铁罐（北京）文化传媒有限公司. The final 12 cells are based on user-supplied photographs of their cat.

## Whisper offline voice input

The embedded CPU engine is whisper.cpp 1.7.6 and the embedded multilingual tiny weights derive from OpenAI Whisper. Source and model provenance are recorded in the repository third_party/whisper directory.

### whisper.cpp engine

MIT License

Copyright (c) 2023-2024 The ggml authors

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

### OpenAI Whisper model

MIT License

Copyright (c) 2022 OpenAI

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
