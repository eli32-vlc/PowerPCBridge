# PowerPCBridge

PowerPCBridge runs Leopard-era Mac software on modern Apple silicon Macs. It translates PowerPC and 32-bit Intel instructions to ARM64, runs Apple's Mac OS X 10.5 userland inside ordinary macOS processes, and implements the legacy kernel interfaces used by that software.

Guest applications open as individual macOS windows, and their menus appear in the macOS menu bar. A desktop viewer remains available for diagnostics.

## Using PowerPCBridge

PowerPCBridge.app organizes Leopard software in bottles. A bottle has its own Leopard system root, applications, architecture setting and Bonjour setting.

The launcher can:

- import a Leopard system root from your own Mac OS X 10.5 install DVD image;
- install applications, simple installer packages and application disk images into a bottle;
- create clickable application shortcuts under `/Applications/PowerPCBridge`;
- inspect PowerPC, 32-bit Intel, universal and PEF/CFM binaries;
- report linked libraries missing from the Leopard system root;
- run programs as PowerPC, 32-bit Intel or automatic;
- bridge Leopard Bonjour clients to the Mac's current mDNSResponder;
- stop one run or end every engine process.

## Leopard DVD image

PowerPCBridge uses Apple's original Mac OS X 10.5 userland. These files are copyrighted and are not distributed with PowerPCBridge. Import them locally from your own retail Mac OS X 10.5 install DVD image.

The importer extracts userland libraries, frameworks, programs and fonts. The DVD kernel and installer never run.

The validated retail image is Mac OS X 10.5.4, build 9E25:

| Property | Value |
| --- | --- |
| Format | Universal PowerPC/Intel install DVD ISO |
| Size | 8,413,577,216 bytes |
| SHA-256 | `5ef6ea01b7d3fafe7dd0d7afc37ae577e334acc7b871b178c6b6197a31d269d5` |
| MD5 | `49b3720308d6eb5bf6a0a136c0d141cd` |

## Requirements

Runtime:

- An Apple silicon Mac.
- macOS 14 or later.
- Your own retail Mac OS X 10.5 Leopard install DVD image. The retail image is universal and contains both PowerPC and Intel system files.
- Leopard-era programs to run. Apple software is not included in this repository.

Building from source also requires Xcode command line tools, CMake and Ninja.

## Build from source

```bash
cmake -S . -B build -G Ninja
cmake --build build
sh gui/build.sh
sh gui/package-dmg.sh
```

The launcher is written to `gui/build/PowerPCBridge.app`. The distributable disk image is written to `gui/build/PowerPCBridge.dmg` and uses a drag-to-Applications layout.

## Import Leopard and run a program

Open `PowerPCBridge.app`, choose **Import Leopard DVD…**, and select your install DVD image. Then choose an application and choose **Run**.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

The repository includes freestanding PowerPC and 32-bit Intel guest binaries, so the CPU translators and kernel layer have test coverage without Apple system files. Tests that need a Leopard system root or host networking skip themselves when those inputs are unavailable.

## Compatibility

PowerPCBridge runs Leopard command-line tools, Cocoa and Carbon applications, games, sound, OpenGL, OpenAL, file sharing through mounted volumes and the guest window server.

Known limits include incomplete QuickTime support, no Finder or Dock, limited routing socket support and installer packages that depend on custom installer scripts. Simple package payloads, application bundles and application disk images install through the launcher.

## License and provenance

PowerPCBridge is derived from [cocaine](https://github.com/sawyerthemiller/cocaine), which is licensed under GPL 3.0 or later. PowerPCBridge keeps the same license. See [LICENSE](LICENSE).

Apple's Mac OS X files and the programs run inside PowerPCBridge are not part of this repository. You bring your own licensed copies.
