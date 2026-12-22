# Third-party components

The Linux app (`linux/`) builds libopus, RNNoise and DeepFilterNet from here too, into one program. Its package has
their licenses in `/usr/share/doc/phomic/`. The libraries it links to (GTK, libadwaita, GLib, json-glib, PipeWire)
come with the system and aren't shipped.

## libopus (`opus/`)

- **What:** the Opus audio codec, libopus 1.6.1. Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
  Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo,
  Mozilla and Amazon.
- **Origin:** https://opus-codec.org, downloaded from
  `https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz`.
- **License:** 3-clause BSD; see `opus/COPYING`. Opus is also covered by royalty-free patent licenses
  (listed in `COPYING`).
- **How Phomic uses it:** only the core library sources (`celt/`, `silk/`, `silk/float/`, `src/`, `include/`) are
  kept, unmodified. `opus.vcxproj` compiles them into a static library that is linked into `Phomic.exe`, so users
  install nothing extra. The PC app decodes Bluetooth audio with it. The iOS app builds the same sources as a
  SwiftPM target (`Sources/COpus`) and encodes with it. The license notice ships with both: the build copies
  `COPYING` to `licenses/opus/` next to `Phomic.exe`, and the iOS app shows it under *Settings › Acknowledgements*.

## RNNoise (`rnnoise/`)

- **What:** RNNoise 0.2, noise suppression for speech with a recurrent neural network, and its trained model.
  Copyright 2007-2017, 2024 Jean-Marc Valin, 2023 Amazon, 2017 Mozilla, 2005-2017 Xiph.Org Foundation, 2003-2004
  Mark Borgerding.
- **Origin:** https://github.com/xiph/rnnoise, downloaded from
  `https://github.com/xiph/rnnoise/releases/download/v0.2/rnnoise-0.2.tar.gz` (SHA-256
  `90fce4b00b9ff24c08dbfe31b82ffd43bae383d85c5535676d28b0a2b11c0d37`).
- **License:** 3-clause BSD; see `rnnoise/COPYING`.
- **How Phomic uses it:** only the library's sources and headers (`src/`, `include/`) are kept, unmodified, without
  the tools, the examples and the run-time CPU detection. `rnnoise.vcxproj` compiles them into a static library that
  is linked into `Phomic.exe`. The PC app's *Noise suppression* set to *Light* runs the iPhone's audio through it.
  The build copies `COPYING` to `licenses/rnnoise/` next to `Phomic.exe`.

## DeepFilterNet (`deepfilternet/`)

- **What:** DeepFilterNet 0.5.6 (libDF, the Rust library) and its DeepFilterNet3 model, noise suppression for
  48 kHz speech. Copyright Hendrik Schröter.
- **Origin:** https://github.com/Rikorose/DeepFilterNet, tag `v0.5.6`: `libDF/`, the license files, `README.md` and
  `models/DeepFilterNet3_onnx.tar.gz` (SHA-256 `c94d91f70911001c946e0fabb4aa9adc37045f45a03b56008cb0c8244cb63616`),
  downloaded from `https://raw.githubusercontent.com/Rikorose/DeepFilterNet/v0.5.6/…`. Its `Cargo.lock` is the
  starting point of `windows/DeepFilter/Cargo.lock`, with `time` moved up to 0.3.44 (0.3.28 doesn't build with
  Rust 1.80 or later).
- **License:** MIT or Apache 2.0, at your choice, for the code and the model; see `deepfilternet/LICENSE*`.
- **How Phomic uses it:** unmodified. `windows/DeepFilter` (Phomic's own code, MIT) builds it with the model inside
  into a static library that is linked into `Phomic.exe`. The PC app's *Noise suppression* set to *Strong* runs the
  iPhone's audio through it. Cargo downloads the Rust crates it needs (79, MIT, Apache 2.0 or similar, all permissive) from
  crates.io at the versions in `Cargo.lock`. The build copies DeepFilterNet's license files and
  `windows/DeepFilter/THIRD-PARTY.txt`, every compiled-in crate's license, to `licenses/deepfilternet/` next to
  `Phomic.exe`.

## Microsoft components

- **Windows App SDK runtime** (WinUI 3 and the rest of the runtime, version in `windows/Phomic/packages.config`):
  Phomic is self-contained, so the runtime's files ship next to `Phomic.exe`. Microsoft's license terms allow that
  ("distributable code") as long as Phomic adds real functionality, the people who install it agree to terms that
  protect the runtime as much as Microsoft's do, and Microsoft's trademarks don't suggest Microsoft made or endorses
  Phomic. The installer's license page (`windows/installer/License.txt`) covers the second point. The license and
  Microsoft's third-party notices ship in `licenses/microsoft/windows-app-sdk/`.
- **Visual C++ runtime** (`vcruntime140.dll`, `vcruntime140_1.dll`, `msvcp140.dll`, from Visual Studio's
  redistributable files): `Phomic.exe` needs them, and a PC without Microsoft's Visual C++ Redistributable doesn't
  have them, so the build copies them next to `Phomic.exe`. They're distributable code under Visual Studio's license
  terms, on the same conditions as the Windows App SDK runtime above, which the installer's license page covers.
- **WebView2** (comes with the Windows App SDK): BSD-style license, in `licenses/microsoft/webview2/`.
- **C++/WinRT** and **WIL** (Windows Implementation Libraries), compiled into `Phomic.exe`: MIT, in
  `licenses/microsoft/cppwinrt/` and `licenses/microsoft/wil/`.
- **WinUI's CheckBox template**: `App.xaml` uses WinUI's own CheckBox template with a plain check mark instead of
  the animated one. It's from microsoft-ui-xaml (https://github.com/microsoft/microsoft-ui-xaml), MIT, in
  `licenses/microsoft/microsoft-ui-xaml/`.

## VB-CABLE (not included)

- **What:** VB-CABLE Virtual Audio Device by Vincent Burel / VB-Audio (www.vb-cable.com), donationware.
- **Not shipped with Phomic:** the repo, the installer and the zip don't contain it. When VB-CABLE isn't installed,
  Phomic's banner links to VB-Audio's own page (`https://vb-audio.com/Cable/`), and people download and install it
  from there, under VB-Audio's terms. (The `readme.txt` in VB-Audio's package says it must not be integrated into
  another software's installation without the author's agreement, so Phomic doesn't bundle, download or run it.)
- **How Phomic uses it once installed:** Phomic finds the endpoints by their driver name and uses Windows' per-device
  settings (the same ones as *Settings › Sound › Rename / Don't allow*) to name them "Phomic" / "Phomic (internal)" and
  disable the unused "CABLE In 16ch" input. It plays into the driver directly (kernel streaming), so other apps only
  see "Phomic". `Phomic.exe --restore-microphone` (also run when Phomic is uninstalled) undoes the renaming.
- **Credit:** not required, since Phomic doesn't distribute VB-CABLE (the readme asks for it "in case of
  distribution"), but given anyway: *Show details › This PC › Mic driver* says the microphone runs on VB-CABLE by
  VB-Audio (www.vb-cable.com), donationware, and so does the main README.
