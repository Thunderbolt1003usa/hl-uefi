# Third-party notices

The root [LICENSE](../LICENSE) covers SomanoX's original port code. Each patch below is applied to a particular upstream revision. The license and copyright notices in the affected upstream files continue to apply.

| Patch | Upstream source | Terms |
| --- | --- | --- |
| `fwgs.patch` | [Xash3D FWGS](https://github.com/FWGS/xash3d-fwgs/tree/364b08f1f654587df9f17bbc371607242894e2de) | The new UEFI backend files specify GPL-3.0-or-later. Existing files carry their own notices, including [GPL-2.0-or-later in id Software renderer code](https://github.com/FWGS/xash3d-fwgs/blob/364b08f1f654587df9f17bbc371607242894e2de/ref/soft/r_polyse.c). |
| `library-suffix.patch` | [library-suffix](https://github.com/FWGS/library-suffix/tree/15862369e10e5cd8621c261c86bb3b132f49f94e) | [Public-domain dedication and warranty disclaimer](../source/licenses/library-suffix.txt) |
| `miniutl.patch` | [miniutl](https://github.com/FWGS/miniutl/tree/261460a7889a576c2b98fbc4c240a4e1d21b431d) | [BSD-3-Clause](../source/licenses/miniutl.txt) |
| `hlsdk.patch` | [HLSDK Portable](https://github.com/FWGS/hlsdk-portable/tree/b562490665c48d273f352d62228577cd003c4d92) | [Valve Half-Life 1 SDK license](../source/licenses/hlsdk.txt) |
| `freevgui.patch` | [FreeVGUI](https://github.com/FWGS/freevgui/tree/73bfb4659f3d9eb28b79e5b26baea8c6b888d5eb) | [BSD-3-Clause](../source/licenses/freevgui.txt) |
| `edk2-libc.patch` | [EDK II libc](https://github.com/tianocore/edk2-libc/tree/a0b0542bc280a10e123e0215aeef7182e7d7f2f3) | [Project license](../source/licenses/edk2-libc.txt). The patched C files also carry BSD notices in their headers. |

The build downloads [EDK II](https://github.com/tianocore/edk2/tree/06376ff96a49c1a1779ea40bc84bd4318a2f18ff) and its [Windows BaseTools](https://github.com/tianocore/edk2-BaseTools-win32/tree/dc6be144884230c92390f529efdacf36aabbb8a5). See the [EDK II notice](../source/licenses/edk2.txt) and the notices in each checkout. The retail game files come from the player's own installation. Valve retains its rights in the game and the game imagery shown in the documentation.
