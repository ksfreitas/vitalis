# Third-party notices

This file gives the copyright notices and the license texts of the shipped crates and binaries: the third-party Rust crates linked into the Vitalis app, with their full texts below, and the PawnIO binaries of the Windows zip, with pointers to their license files. `README.md` in this folder lists the crates and their licenses. The release zip carries this folder under `licenses\`, so this file ships with the Windows build.

Checked against `cargo metadata --format-version 1 --locked` on 2026-12-07. The license texts are copied unchanged from the license files of the crates in the local cargo registry (`%USERPROFILE%\.cargo\registry\src`), which hold the crates.io packages named in `Cargo.lock`.

## Scope

- Covered: the ten crates marked `Ships in app: Yes` in `README.md`, at the versions in `Cargo.lock`. libc and mach2 are linked only in the macOS build, windows-link and windows-sys only in the Windows build, and the other six in both.
- Not covered here: `vitalis-core` and `vitalis-sensors` (the project's own crates, MIT, see `../LICENSE`); the build-time tools and the procedural macros, which are not shipped; the Windows App SDK (see `WINDOWSAPPSDK-LICENSE.txt`, `WINDOWSAPPSDK-NOTICE.txt` and `WINUI-NOTICE.txt` in this folder, and `README.md`).
- A crate licensed `A OR B` may be used under either license it names. Each license text appears once, below.

## Crates and copyright notices

| Crate | Version | License (Cargo.toml) | Copyright notice (from the crate's license files) | Source |
|---|---|---|---|---|
| itoa | 1.0.19 | MIT OR Apache-2.0 | None in the license files. Author in Cargo.toml: David Tolnay | https://github.com/dtolnay/itoa |
| libc | 0.2.191 | MIT OR Apache-2.0 | Copyright (c) The Rust Project Developers (LICENSE-MIT) | https://github.com/rust-lang/libc |
| mach2 | 0.4.3 | BSD-2-Clause OR MIT OR Apache-2.0 | Copyright (c) 2019 Nick Fitzgerald, 2021 Yuki Okushi (LICENSE-BSD and LICENSE-MIT) | https://github.com/JohnTitor/mach2 |
| memchr | 2.8.3 | Unlicense OR MIT | Copyright (c) 2015 Andrew Gallant (LICENSE-MIT). The Unlicense needs no notice | https://github.com/BurntSushi/memchr |
| serde | 1.0.229 | MIT OR Apache-2.0 | None in the license files. Authors in Cargo.toml: Erick Tryzelaar, David Tolnay | https://github.com/serde-rs/serde |
| serde_core | 1.0.229 | MIT OR Apache-2.0 | None in the license files. Authors in Cargo.toml: Erick Tryzelaar, David Tolnay | https://github.com/serde-rs/serde |
| serde_json | 1.0.154 | MIT OR Apache-2.0 | None in the license files. No author in Cargo.toml. Copyright Alexander Huszagh for the float parser in `src/lexical/mod.rs`, which is derived from the `lexical` crate by @Alexhuszagh. That file is dual licensed MIT and Apache 2.0, like the rest of serde_json | https://github.com/serde-rs/json |
| windows-link | 0.2.1 | MIT OR Apache-2.0 | Copyright (c) Microsoft Corporation. (LICENSE-MIT file) | https://github.com/microsoft/windows-rs |
| windows-sys | 0.61.2 | MIT OR Apache-2.0 | Copyright (c) Microsoft Corporation. (LICENSE-MIT file) | https://github.com/microsoft/windows-rs |
| zmij | 1.0.23 | MIT | None in the license file. Author in Cargo.toml: David Tolnay | https://github.com/dtolnay/zmij |

## Which crate uses which license

- MIT License: itoa, libc, mach2, memchr, serde, serde_core, serde_json, windows-link, windows-sys, zmij.
- Apache License 2.0: itoa, libc, mach2, serde, serde_core, serde_json, windows-link, windows-sys.
- BSD 2-Clause License: mach2.
- The Unlicense: memchr.

## C++/WinRT

- **Use**: the headers that the C++/WinRT tool generates under `Generated Files\winrt\` are compiled into the Windows apps, `Vitalis.exe` and `VitalisSettings.exe`.
- **License**: MIT (text below, under "MIT License").
- **Copyright notice**: Copyright (c) Microsoft Corporation.
- **Source**: https://github.com/Microsoft/cppwinrt.

## PawnIO binaries

The PawnIO driver installer and the PawnIO modules are third-party binaries that the Windows zip carries under `pawnio\`. Their license texts are GPL-2.0 and LGPL-2.1. They are not copied into this file: each block points to the license file in the repository, and `licenses/README.md` records the provenance and hashes.

### PawnIO driver and installer

- **Copyright notice**: copyright namazso. The copied file holds only the GPL-2.0 text, which carries no PawnIO copyright line, so the notice comes from the PawnIO project.
- **License**: GPL-2.0-or-later, with an exception for programs that use only the driver's IOCTL interface. The license file, `native/windows/third_party/pawnio/licenses/PawnIO-COPYING.txt`, holds the GPL-2.0 text and does not contain the exception. The exception text is in `native/windows/third_party/pawnio/licenses/PawnIO-README-license-notice.txt`, copied unchanged from the PawnIO README at https://github.com/namazso/PawnIO (see `licenses/README.md`).
- **Source**: https://github.com/namazso/PawnIO (driver) and https://github.com/namazso/PawnIO.Setup, release 2.2.0 (installer).
- **Status**: shipped under `pawnio\` in the Windows app folder. `packaging/windows/build-app.ps1` copies it (its PawnIO step, checked 2026-12-08), and the Windows zip carries it.

### PawnIO modules

- **Copyright notice**: the copyright line in the header of each module's source file at release 0.2.12 of https://github.com/namazso/PawnIO.Modules:
  - `AMDFamily17` (`AMDFamily17.p`): Copyright (C) 2025  namazso <admin@namazso.eu>
  - `IntelMSR` (`IntelMSR.p`): Copyright (C) 2025  namazso <admin@namazso.eu>
  - `LpcIO` (`LpcIO.p`): Copyright (C) 2023  namazso <admin@namazso.eu>
  - `SmbusPIIX4` (`SmbusPIIX4.p`): Copyright (C) 2025  Steve-Tech <me@stevetech.au>
  - `SmbusI801` (`SmbusI801.p`): Copyright (C) 2025  Steve-Tech <me@stevetech.au>
- **License**: LGPL-2.1-or-later. The license file, `native/windows/third_party/pawnio/licenses/PawnIO.Modules-COPYING.txt`, holds the LGPL-2.1 text.
- **Source**: https://github.com/namazso/PawnIO.Modules, release 0.2.12 (asset `release_0_2_12.zip`). The five module files and their SHA-256 values are in `README.md` of this folder.
- **Redistribution**: the route is to ship the license text with the binaries and to point to the source release above. The binaries are unchanged. `packaging/windows/build-app.ps1` copies the license texts to `pawnio\licenses\` in the app folder (checked 2026-12-08).
- **Status**: shipped under `pawnio\modules\` in the Windows app folder; the Windows zip carries it (see Redistribution).

## License texts

### MIT License

Used by the crates listed above. The copyright notice of each crate is in the table. The text below is the permission notice of the MIT license, copied from the itoa crate. The other crates carry the same permission notice.

```text
Permission is hereby granted, free of charge, to any
person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the
Software without restriction, including without
limitation the rights to use, copy, modify, merge,
publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software
is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice
shall be included in all copies or substantial portions
of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF
ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED
TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT
SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
DEALINGS IN THE SOFTWARE.
```

### Apache License, Version 2.0

Used by the crates listed above that name Apache-2.0. Copied from the itoa crate (`LICENSE-APACHE`). The windows-link and windows-sys crates carry the same license with different indentation.

```text
                              Apache License
                        Version 2.0, January 2004
                     http://www.apache.org/licenses/

TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

1. Definitions.

   "License" shall mean the terms and conditions for use, reproduction,
   and distribution as defined by Sections 1 through 9 of this document.

   "Licensor" shall mean the copyright owner or entity authorized by
   the copyright owner that is granting the License.

   "Legal Entity" shall mean the union of the acting entity and all
   other entities that control, are controlled by, or are under common
   control with that entity. For the purposes of this definition,
   "control" means (i) the power, direct or indirect, to cause the
   direction or management of such entity, whether by contract or
   otherwise, or (ii) ownership of fifty percent (50%) or more of the
   outstanding shares, or (iii) beneficial ownership of such entity.

   "You" (or "Your") shall mean an individual or Legal Entity
   exercising permissions granted by this License.

   "Source" form shall mean the preferred form for making modifications,
   including but not limited to software source code, documentation
   source, and configuration files.

   "Object" form shall mean any form resulting from mechanical
   transformation or translation of a Source form, including but
   not limited to compiled object code, generated documentation,
   and conversions to other media types.

   "Work" shall mean the work of authorship, whether in Source or
   Object form, made available under the License, as indicated by a
   copyright notice that is included in or attached to the work
   (an example is provided in the Appendix below).

   "Derivative Works" shall mean any work, whether in Source or Object
   form, that is based on (or derived from) the Work and for which the
   editorial revisions, annotations, elaborations, or other modifications
   represent, as a whole, an original work of authorship. For the purposes
   of this License, Derivative Works shall not include works that remain
   separable from, or merely link (or bind by name) to the interfaces of,
   the Work and Derivative Works thereof.

   "Contribution" shall mean any work of authorship, including
   the original version of the Work and any modifications or additions
   to that Work or Derivative Works thereof, that is intentionally
   submitted to Licensor for inclusion in the Work by the copyright owner
   or by an individual or Legal Entity authorized to submit on behalf of
   the copyright owner. For the purposes of this definition, "submitted"
   means any form of electronic, verbal, or written communication sent
   to the Licensor or its representatives, including but not limited to
   communication on electronic mailing lists, source code control systems,
   and issue tracking systems that are managed by, or on behalf of, the
   Licensor for the purpose of discussing and improving the Work, but
   excluding communication that is conspicuously marked or otherwise
   designated in writing by the copyright owner as "Not a Contribution."

   "Contributor" shall mean Licensor and any individual or Legal Entity
   on behalf of whom a Contribution has been received by Licensor and
   subsequently incorporated within the Work.

2. Grant of Copyright License. Subject to the terms and conditions of
   this License, each Contributor hereby grants to You a perpetual,
   worldwide, non-exclusive, no-charge, royalty-free, irrevocable
   copyright license to reproduce, prepare Derivative Works of,
   publicly display, publicly perform, sublicense, and distribute the
   Work and such Derivative Works in Source or Object form.

3. Grant of Patent License. Subject to the terms and conditions of
   this License, each Contributor hereby grants to You a perpetual,
   worldwide, non-exclusive, no-charge, royalty-free, irrevocable
   (except as stated in this section) patent license to make, have made,
   use, offer to sell, sell, import, and otherwise transfer the Work,
   where such license applies only to those patent claims licensable
   by such Contributor that are necessarily infringed by their
   Contribution(s) alone or by combination of their Contribution(s)
   with the Work to which such Contribution(s) was submitted. If You
   institute patent litigation against any entity (including a
   cross-claim or counterclaim in a lawsuit) alleging that the Work
   or a Contribution incorporated within the Work constitutes direct
   or contributory patent infringement, then any patent licenses
   granted to You under this License for that Work shall terminate
   as of the date such litigation is filed.

4. Redistribution. You may reproduce and distribute copies of the
   Work or Derivative Works thereof in any medium, with or without
   modifications, and in Source or Object form, provided that You
   meet the following conditions:

   (a) You must give any other recipients of the Work or
       Derivative Works a copy of this License; and

   (b) You must cause any modified files to carry prominent notices
       stating that You changed the files; and

   (c) You must retain, in the Source form of any Derivative Works
       that You distribute, all copyright, patent, trademark, and
       attribution notices from the Source form of the Work,
       excluding those notices that do not pertain to any part of
       the Derivative Works; and

   (d) If the Work includes a "NOTICE" text file as part of its
       distribution, then any Derivative Works that You distribute must
       include a readable copy of the attribution notices contained
       within such NOTICE file, excluding those notices that do not
       pertain to any part of the Derivative Works, in at least one
       of the following places: within a NOTICE text file distributed
       as part of the Derivative Works; within the Source form or
       documentation, if provided along with the Derivative Works; or,
       within a display generated by the Derivative Works, if and
       wherever such third-party notices normally appear. The contents
       of the NOTICE file are for informational purposes only and
       do not modify the License. You may add Your own attribution
       notices within Derivative Works that You distribute, alongside
       or as an addendum to the NOTICE text from the Work, provided
       that such additional attribution notices cannot be construed
       as modifying the License.

   You may add Your own copyright statement to Your modifications and
   may provide additional or different license terms and conditions
   for use, reproduction, or distribution of Your modifications, or
   for any such Derivative Works as a whole, provided Your use,
   reproduction, and distribution of the Work otherwise complies with
   the conditions stated in this License.

5. Submission of Contributions. Unless You explicitly state otherwise,
   any Contribution intentionally submitted for inclusion in the Work
   by You to the Licensor shall be under the terms and conditions of
   this License, without any additional terms or conditions.
   Notwithstanding the above, nothing herein shall supersede or modify
   the terms of any separate license agreement you may have executed
   with Licensor regarding such Contributions.

6. Trademarks. This License does not grant permission to use the trade
   names, trademarks, service marks, or product names of the Licensor,
   except as required for reasonable and customary use in describing the
   origin of the Work and reproducing the content of the NOTICE file.

7. Disclaimer of Warranty. Unless required by applicable law or
   agreed to in writing, Licensor provides the Work (and each
   Contributor provides its Contributions) on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
   implied, including, without limitation, any warranties or conditions
   of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
   PARTICULAR PURPOSE. You are solely responsible for determining the
   appropriateness of using or redistributing the Work and assume any
   risks associated with Your exercise of permissions under this License.

8. Limitation of Liability. In no event and under no legal theory,
   whether in tort (including negligence), contract, or otherwise,
   unless required by applicable law (such as deliberate and grossly
   negligent acts) or agreed to in writing, shall any Contributor be
   liable to You for damages, including any direct, indirect, special,
   incidental, or consequential damages of any character arising as a
   result of this License or out of the use or inability to use the
   Work (including but not limited to damages for loss of goodwill,
   work stoppage, computer failure or malfunction, or any and all
   other commercial damages or losses), even if such Contributor
   has been advised of the possibility of such damages.

9. Accepting Warranty or Additional Liability. While redistributing
   the Work or Derivative Works thereof, You may choose to offer,
   and charge a fee for, acceptance of support, warranty, indemnity,
   or other liability obligations and/or rights consistent with this
   License. However, in accepting such obligations, You may act only
   on Your own behalf and on Your sole responsibility, not on behalf
   of any other Contributor, and only if You agree to indemnify,
   defend, and hold each Contributor harmless for any liability
   incurred by, or claims asserted against, such Contributor by reason
   of your accepting any such warranty or additional liability.

END OF TERMS AND CONDITIONS
```

### BSD 2-Clause License

Used by mach2. Copied from the mach2 crate (`LICENSE-BSD`).

```text
Copyright (c) 2019 Nick Fitzgerald, 2021 Yuki Okushi
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### The Unlicense

Used by memchr. Copied from the memchr crate (`UNLICENSE`).

```text
This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or
distribute this software, either in source code form or as a compiled
binary, for any purpose, commercial or non-commercial, and by any
means.

In jurisdictions that recognize copyright laws, the author or authors
of this software dedicate any and all copyright interest in the
software to the public domain. We make this dedication for the benefit
of the public at large and to the detriment of our heirs and
successors. We intend this dedication to be an overt act of
relinquishment in perpetuity of all present and future rights to this
software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>
```
