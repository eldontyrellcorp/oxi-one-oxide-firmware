# Third-party notices

OXIDE's own code is licensed under the GNU General Public License, version 3 or (at your option) any later version (see `LICENSE`).
A firmware build links the code below, which is **not** part of this repository: the OXI ONE MK1 SDK is expected next to it as `sdk/`, with its
own submodules. Their licences are permissive and compatible with the GPL version 3, and stay with that code.

| Component | Licence | Where |
|---|---|---|
| OXI ONE MK1 SDK (board support, bootloader protocol, build files), by OXI Instruments | MIT | `sdk/LICENSE` |
| TinyUSB (USB stack), by hathach | MIT | `sdk/external/tinyusb/LICENSE` |
| STM32F4 HAL driver, by STMicroelectronics | BSD 3-Clause | `sdk/external/stm32f4xx_hal_driver/LICENSE.md` |
| CMSIS core and STM32F4 device files, by Arm and STMicroelectronics | Apache 2.0 | `sdk/external/cmsis_core/LICENSE.md`, `sdk/external/cmsis_device_f4/LICENSE.md` |

`installer/oxide_core.py` and `tools/oxi_flash_raw.py` follow the update protocol of the SDK's `tools/oxi_one_upload.py`. The installer binaries are built with
PyInstaller and python-rtmidi (both bundled in the downloads), under their own licences.

## OXI ONE MK1 SDK

MIT License

Copyright (c) 2026 OXI Instruments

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
